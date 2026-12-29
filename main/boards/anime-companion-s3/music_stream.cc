#include "music_stream.h"
#include <strings.h>
#include <cstring>
#include <memory>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mp3_dec.h"
#include "esp_timer.h"
#include "music_catalog.h"
#include "mp3_clock.h"
#include <ctime>
#include <cstdlib>
namespace music {
namespace {
void memory(const char* phase) {
#ifdef ESP_PLATFORM
    constexpr auto caps=MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI("Music", "%s: internal=%u largest=%u psram=%u",phase,
        unsigned(heap_caps_get_free_size(caps)),unsigned(heap_caps_get_largest_free_block(caps)),
        unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
#else
    (void)phase;
#endif
}
void pause() { vTaskDelay(pdMS_TO_TICKS(10)); }
struct Headers {
    std::string mime, tag, range;
    bool exhausted = false;
    unsigned retry = 0;
    int64_t reset = 0;
};
struct Resume {
    uint32_t offset=0, length=0;
    std::string tag;
    bool transient=false;
    bool safe() const {
        return !offset || (offset<length && tag.size()>2 && tag.front()=='"' && tag.back()=='"');
    }
};
template <class Sink>
const char* download(const std::string& url, bool song, const std::atomic<bool>& cancel,
                     Sink sink, Listing* reply = nullptr, std::atomic<uint32_t>* size = nullptr,
                     Resume* resume = nullptr) {
    auto transient=[&](const char* message) {
        if (resume) resume->transient=true;
        return message;
    };
    Headers headers;
    auto& mime = headers.mime;
    esp_http_client_config_t c{};
    c.url = url.c_str();
    c.crt_bundle_attach = esp_crt_bundle_attach;
    c.disable_auto_redirect = true;
    c.timeout_ms = song ? 4000 : 6000;
    c.buffer_size = 2048;
    c.user_data = &headers;
    c.buffer_size_tx = url.size()>400 ? 2048 : 1024;
    c.event_handler = [](esp_http_client_event_t* e) -> esp_err_t {
        auto& h = *static_cast<Headers*>(e->user_data);
        if (e->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
        const char* k = e->header_key;
        const char* v = e->header_value;
        if (!k || !v) return ESP_OK;
        if (!strcasecmp(k,"Content-Type")) h.mime = fold(std::string(v,strnlen(v,100)));
        if (!strcasecmp(k,"ETag") && strnlen(v,129)<=128 && !strpbrk(v,"\r\n")) h.tag=v;
        if (!strcasecmp(k,"Content-Range")) h.range.assign(v,strnlen(v,80));
        if (!strcasecmp(k,"Retry-After")) h.retry=std::strtoul(v,nullptr,10);
        if (!strcasecmp(k,"X-RateLimit-Remaining")) h.exhausted=!strcmp(v,"0");
        if (!strcasecmp(k,"X-RateLimit-Reset")) h.reset=std::strtoll(v,nullptr,10);
        return ESP_OK;
    };
    auto h = esp_http_client_init(&c);
    if (!h)
        return "HTTPS allocation failed";
    struct Cleanup {
        esp_http_client_handle_t h;
        ~Cleanup() { esp_http_client_cleanup(h); }
    } cleanup{h};
    if (cancel)
        return "Cancelled";
    auto header=[&](const char* key,const char* value) {
        return esp_http_client_set_header(h,key,value)==ESP_OK;
    };
    if (!header("User-Agent","Project-AURA") || !header("Accept-Encoding","identity") ||
        (reply && (!header("Accept","application/vnd.github+json") ||
         (!reply->etag.empty() && !header("If-None-Match",reply->etag.c_str())))))
        return "HTTPS header allocation failed";
    const bool partial=resume && resume->offset;
    if (partial && (!header("Range",("bytes="+std::to_string(resume->offset)+"-").c_str()) ||
                    !header("If-Range",resume->tag.c_str()))) return "Cannot request stream resume";
    auto err = esp_http_client_open(h, 0);
    if (err != ESP_OK) {
        ESP_LOGW("Music", "GitHub HTTPS open failed: %s", esp_err_to_name(err));
        return transient("GitHub HTTPS connection failed");
    }
    auto length = esp_http_client_fetch_headers(h);
    if (length<0) return transient("GitHub response headers incomplete");
    const int status = esp_http_client_get_status_code(h);
    memory(song ? "Stream TLS" : "Tree TLS");
    if (reply) {
        auto now = std::time(nullptr);
        if (headers.exhausted) {
            unsigned reset = now > 1700000000 && headers.reset > now && headers.reset-now <= 3600
                             ? unsigned(headers.reset-now+1) : 3600;
            reply->wait_seconds = std::max(reset,headers.retry);
        } else reply->wait_seconds = headers.retry;
        reply->wait_seconds=std::min(reply->wait_seconds,3600u);
        if (status==304 && !reply->etag.empty()) {
            reply->unchanged=true;
            return nullptr;
        }
        if (status==429 || status==403) {
            if (!reply->wait_seconds) reply->wait_seconds=900;
            return "GitHub rate limit reached";
        }
        if (status==404) return "Invalid repository URL or missing branch";
        if (status==409) return "Repository empty or unavailable. Add a commit and retry";
        reply->etag=headers.tag;
    }
    if (status>=500 && status<=599) return transient("GitHub temporarily unavailable");
    if (status>=300 && status<400) return "Redirect refused. Save the canonical repository URL";
    if (partial) {
        const auto expected="bytes "+std::to_string(resume->offset)+"-"+
            std::to_string(resume->length-1)+"/"+std::to_string(resume->length);
        if (status!=206 || headers.range!=expected || resume->tag!=headers.tag ||
            length!=int64_t(resume->length-resume->offset)) return "Stream changed or cannot resume";
    } else if (status!=200) {
        return "GitHub file unavailable";
    } else if (resume) {
        if (length>UINT32_MAX) return "Audio file exceeds size limit";
        resume->tag=headers.tag;
        resume->length=length;
        if (size) *size=resume->length;
    }
    mime = mime.substr(0, mime.find(';'));
    if (song ? mime != "audio/mpeg" && mime != "audio/mp3" && mime != "application/octet-stream"
             : mime != "application/json" && mime != "text/plain" &&
                   mime != "application/octet-stream")
        return "Unexpected file type";
    if (!song && length > 65536)
        return "Catalog exceeds 64 KiB";
    std::unique_ptr<char[]> chunk(new(std::nothrow) char[2048]);
    if (!chunk) return "HTTPS buffer unavailable";
    uint64_t total = 0;
    const int64_t started = song ? 0 : esp_timer_get_time();
    while (!cancel) {
        if (!song && esp_timer_get_time() - started > 15000000)
            return "Catalog download timed out";
        int n = esp_http_client_read(h, chunk.get(), 2048);
        if (n < 0)
            return transient("Stream interrupted");
        if (!n)
            return total && esp_http_client_is_complete_data_received(h) &&
                           (length <= 0 || total == uint64_t(length))
                       ? nullptr
                       : transient("Incomplete file");
        total += n;
        if (!song && total > 65536) return "Catalog exceeds 64 KiB";
        if ((length>0 && total>uint64_t(length)) ||
            (resume && total>UINT32_MAX-resume->offset)) return "Invalid response length";
        if (!sink(chunk.get(), size_t(n)))
            return "Transfer cancelled or limit exceeded";
    }
    return "Cancelled";
}
constexpr unsigned capacity = 128 * 1024;
constexpr size_t frame_capacity = 2048;
struct Pipe {
    const std::string& url;
    uint8_t* data;
    std::atomic<bool> stop{false}, done{false};
    std::atomic<uint32_t> read{0}, written{0};
    std::atomic<uint32_t> size{0};
    const char* error = nullptr;
    unsigned available() { return written.load() - read.load(); }
    static void transfer(Pipe& p) {
        Resume resume;
        auto feed = [&](const char* src, size_t n) {
            while (n && !p.stop) {
                auto w = p.written.load();
                auto free = capacity - (w - p.read.load());
                size_t copy = std::min<size_t>({free, n, capacity - w % capacity});
                if (!copy) {
                    pause();
                    continue;
                }
                memcpy(p.data + w % capacity, src, copy);
                p.written = w + copy;
                src += copy;
                n -= copy;
            }
            return n == 0;
        };
        // Never replay byte zero into a live decoder. Retain the ring,
        // decoder history and clock only for the identical HTTP entity.
        for (int attempt=0;attempt<3 && !p.stop;++attempt) {
            resume.offset=p.written.load();
            resume.transient=false;
            p.error=download(p.url,true,p.stop,feed,nullptr,&p.size,&resume);
            if (!p.error || !resume.transient || !resume.safe() || attempt==2) break;
            for (int i=0;i<20*(attempt+1) && !p.stop;++i) pause();
        }
    }
    static void produce(void* ctx) {
        auto& p=*static_cast<Pipe*>(ctx);
        transfer(p); // destroy resume state before FreeRTOS deletes the producer
        p.done.store(true);
        vTaskDelete(nullptr);
    }
};
struct Decoder {
    void* mp3 = nullptr;
    esp_ae_rate_cvt_handle_t cvt = nullptr;
    int rate = 0;
    std::unique_ptr<int16_t[]> pcm{new(std::nothrow) int16_t[2304]};
    ~Decoder() {
        if (cvt)
            esp_ae_rate_cvt_close(cvt);
        if (mp3)
            esp_mp3_dec_close(mp3);
    }
    bool decode(uint8_t* frame, int size, AudioService& audio, bool& produced) {
        esp_audio_dec_in_raw_t raw{};
        raw.buffer = frame;
        raw.len = size;
        esp_audio_dec_out_frame_t out{};
        out.buffer = (uint8_t*)pcm.get();
        out.len = 2304 * 2;
        esp_audio_dec_info_t info{};
        if (esp_mp3_dec_decode(mp3, &raw, &out, &info) != ESP_AUDIO_ERR_OK ||
            raw.consumed != size || out.decoded_size > out.len)
            return false;
        if (!out.decoded_size)
            return true;
        if (info.bits_per_sample != 16 || (info.channel != 1 && info.channel != 2) ||
            out.decoded_size % (2 * info.channel) || info.sample_rate < 8000 ||
            info.sample_rate > 48000)
            return false;
        auto count = out.decoded_size / (2 * info.channel);
        if (info.channel == 2)
            for (unsigned i = 0; i < count; i++)
                pcm[i] = (int(pcm[2 * i]) + pcm[2 * i + 1]) / 2;
        if (rate != int(info.sample_rate)) {
            if (cvt) {
                esp_ae_rate_cvt_close(cvt);
                cvt = nullptr;
            }
            rate = info.sample_rate;
            if (rate != 24000) {
                esp_ae_rate_cvt_cfg_t cfg{};
                cfg.src_rate = rate;
                cfg.dest_rate = 24000;
                cfg.channel = 1;
                cfg.bits_per_sample = 16;
                cfg.complexity = 2;
                cfg.perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED;
                if (esp_ae_rate_cvt_open(&cfg, &cvt) != ESP_AE_ERR_OK)
                    return false;
            }
        }
        std::vector<int16_t> samples;
        if (cvt) {
            uint32_t max = 0;
            if (esp_ae_rate_cvt_get_max_out_sample_num(cvt, count, &max) != ESP_AE_ERR_OK ||
                max > 8192)
                return false;
            samples.resize(max);
            auto n = max;
            if (esp_ae_rate_cvt_process(cvt, (esp_ae_sample_t)pcm.get(), count,
                                        (esp_ae_sample_t)samples.data(), &n) != ESP_AE_ERR_OK ||
                n > max)
                return false;
            samples.resize(n);
        } else
            samples.assign(pcm.get(), pcm.get() + count);
        if (samples.empty())
            return true;
        produced = true;
        return audio.QueueMusic(std::move(samples));
    }
};
}  // namespace
const char* Discover(const std::string& url, std::string& data, const std::atomic<bool>& cancel,
                     Listing& reply) {
    Source src;
    auto repo = repository(url,&src);
    if (repo.empty()) return "Invalid repository URL";
    auto api = "https://api.github.com/repos/" + src.repo + "/git/trees/"+encodePath(src.ref,false)+"?recursive=1";
    return download(api, false, cancel, [&](const char* bytes, size_t n) {
        if (data.size() + n > 65536) return false;
        data.append(bytes, n);
        return true;
    }, &reply);
}
const char* Stream(const std::string& url, AudioService& audio, const std::atomic<bool>& cancel,
                   Update update, Duration duration) {
    memory("Before stream");
    struct AfterStream { ~AfterStream() { memory("After stream"); } } after;
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> storage(
        (uint8_t*)heap_caps_malloc(capacity + frame_capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
    if (!storage)
        return "PSRAM buffer unavailable";
    Decoder d;
    if (!d.pcm) return "PCM buffer unavailable";
    auto before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    if (esp_mp3_dec_open(nullptr, 0, &d.mp3) != ESP_AUDIO_ERR_OK)
        return "MP3 decoder unavailable";
    ESP_LOGI("Music", "128 KiB PSRAM ring; MP3 open heap delta %ld bytes",
             (long)before - (long)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    // Producer wraps at capacity. Only the decoder uses the aligned tail
    // to assemble a contiguous frame, including across a ring wrap.
    auto* const frame = storage.get() + capacity;
    Pipe p{url, storage.get()};
    if (xTaskCreate(Pipe::produce, "aura-mp3-net", 8192, &p, 3, nullptr) != pdPASS)
        return "Stream task unavailable";
    bool priming = true, first = true, played = false;
    Mp3Clock clock;
    uint32_t skip = 0, metadata = 0;
    int reported = 0;
    auto audioBytes = [&]() -> uint64_t {
        auto size=p.size.load();
        return size > metadata ? size-metadata : 0;
    };
    const char* error = nullptr;
    while (!cancel) {
        bool done = p.done.load();
        if (done && p.error) {
            error = p.error;
            break;
        }
        auto n = p.available();
        if (!n && done) {
            error = p.error ? p.error : skip || !played ? "Incomplete MP3" : nullptr;
            break;
        }
        if (priming && n < 16384 && !done) {
            update("Buffering");
            pause();
            continue;
        }
        priming = false;
        if (skip) {
            auto part = std::min<uint32_t>(skip, n);
            p.read += part;
            skip -= part;
            if (!part)
                pause();
            continue;
        }
        auto offset = p.read.load();
        auto copy = [&](size_t count) {
            auto a = std::min<size_t>(capacity - offset % capacity, count);
            memcpy(frame, p.data + offset % capacity, a);
            memcpy(frame + a, p.data, count - a);
        };
        if (n < 10) {
            if (done) {
                error = "Truncated MP3";
                break;
            }
            priming = true;
            continue;
        }
        copy(10);
        if (first && !memcmp(frame, "ID3", 3)) {
            if (frame[3] < 2 || frame[3] > 4 ||
                ((frame[6] | frame[7] | frame[8] | frame[9]) & 128)) {
                error = "Invalid ID3 header";
                break;
            }
            skip = 10 + ((frame[6] << 21) | (frame[7] << 14) | (frame[8] << 7) | frame[9]) +
                   ((frame[3] == 4 && (frame[5] & 16)) ? 10 : 0);
            metadata = skip;
            if (skip > 4 * 1024 * 1024) {
                error = "ID3 tag exceeds limit";
                break;
            }
            first = false;
            continue;
        }
        first = false;
        if (!memcmp(frame, "TAG", 3) && n <= 128) {
            if (!done) {
                pause();
                continue;
            }
            error = n == 128 && played ? p.error : "Invalid MP3 trailer";
            break;
        }
        Frame info(frame);
        int bytes = info.bytes;
        if (bytes < 4 || bytes > int(frame_capacity)) {
            error = "Invalid MPEG Layer III frame";
            break;
        }
        if (n < unsigned(bytes)) {
            if (done) {
                error = "Truncated MP3 frame";
                break;
            }
            priming = true;
            continue;
        }
        copy(bytes);
        clock.add(frame,info,audioBytes());
        if (duration && (clock.frames==1 || clock.frames==16 || clock.frames%128==0)) {
            int ms=clock.duration(audioBytes());
            if (ms!=reported) {
                duration(ms,!clock.declared);
                reported=ms;
            }
        }
        p.read += bytes;
        if (!d.decode(frame, bytes, audio, played)) {
            error = "MP3 decode or output failed";
            break;
        }
        if (played)
            update("Playing");
    }
    if (!cancel && !error && duration)
        duration(clock.duration(0,true),false);
    p.stop = true;
    while (!p.done)
        pause();
    return error;
}
}  // namespace music
