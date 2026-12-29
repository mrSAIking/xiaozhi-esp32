// Run the production ring, framing, downmix and lifetime logic with deterministic device adapters.
#include <cassert>
#include <fstream>
#include "music_stream.cc"
std::atomic<bool> cancelled{false};
unsigned buffers = 0;
void updateState(const char* state) {
    if (!strcmp(state, "Buffering"))
        ++buffers;
}
std::string readFixture(const std::string& name) {
    std::ifstream f(name, std::ios::binary);
    assert(f);
    return {std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char** argv) {
    assert(argc == 2);
    AudioService audio;
    // The ring and contiguous MPEG scratch share a single playback-only PSRAM lease.
    rejectRing=true;
    assert(!strcmp(music::Stream("test",audio,cancelled,updateState),"PSRAM buffer unavailable"));
    assert(requestedRing==128*1024+2048 && !allocations && !opens && !audio.frames);
    rejectRing=false;
    for (const char* file : {"studio.mp3", "evening.mp3"}) {
        auto source = readFixture(std::string(argv[1]) + "/" + file);
        for (int repeat = 0; repeat < 3; repeat++) {
            content = source;
            code = 200;
            mime = repeat == 0 ? "application/octet-stream" : "audio/mpeg";
            cut = false;
            audio.frames = 0;
            assert(!music::Stream("https://raw.githubusercontent.com/a/b/main/a.mp3", audio,
                                  cancelled, updateState));
            assert(audio.frames > 120 && allocations == 0);
        }
    }
    content = R"({"truncated":false,"tree":[{"type":"blob","mode":"100644","path":"zoro.mp3"}]})";
    mime = "application/json; charset=utf-8";
    std::string body;
    const std::string url = "https://github.com/example/album";
    music::Listing reply;
    assert(!music::Discover(url,body,cancelled,reply) && body==content && reply.etag=="tag");
    assert(requestedUrl=="https://api.github.com/repos/example/album/git/trees/HEAD?recursive=1");
    music::Listing branch;
    std::string alternate;
    assert(!music::Discover(url+"/tree/release%2Flive/a",alternate,cancelled,branch));
    assert(requestedUrl.ends_with("/git/trees/release%2Flive?recursive=1"));
    code=304;
    assert(!music::Discover(url,body,cancelled,reply) && reply.unchanged && validator=="tag");
    code=429;
    reply={};
    assert(music::Discover(url,body,cancelled,reply) && reply.wait_seconds==360);
    code=200;
    auto json = cJSON_Parse(body.c_str());
    std::vector<music::Song> found;
    assert(music::catalog(url,json,found) && found.size()==1 && found[0].url.ends_with("/HEAD/zoro.mp3"));
    cJSON_Delete(json);
    uint8_t data[1441]={255,251,228,0};
    const music::Frame stereo(data);
    assert(stereo.bytes==960 && stereo.rate==48000 && stereo.samples==1152);
    for (auto mark:{"Xing","Info","VBRI"}) {
        memset(data+4,0,sizeof(data)-4);
        memcpy(data+36,mark,4);
        data[43]=1;
        data[!strcmp(mark,"VBRI")?53:47]=100;
        music::Mp3Clock clock;
        clock.add(data,stereo,96000);
        assert(clock.duration(96000)==2400);
    }
    memset(data+4,0,sizeof(data)-4);
    // Info header layout/padding from the local zoro.mp3 file.
    memcpy(data+36,"Info",4);
    data[43]=15; data[46]=0x2d; data[47]=0xe4;
    memcpy(data+156,"Lavc",4);
    data[177]=0x24; data[178]=0x02; data[179]=0xcc;
    music::Mp3Clock gapless;
    gapless.add(data,stereo,11279040);
    assert(gapless.duration(11279040)==281925);
    memset(data+4,0,sizeof(data)-4);
    music::Mp3Clock clock;
    for(int i=0;i<16;++i) clock.add(data,stereo,96000);
    assert(clock.duration(96000)==2400 && clock.duration(0)==0);
    data[2]=0x94;
    for(int i=0;i<16;++i) clock.add(data,music::Frame(data),96000);
    assert(clock.variable && clock.duration(96000)==3408 && clock.duration(0,true)==768);
    data[1]=0xf3;
    assert(music::Frame(data).rate==24000 && music::Frame(data).samples==576);
    data[1]=0xe3;
    assert(music::Frame(data).rate==12000 && music::Frame(data).samples==576);
    data[1]=0xeb;
    assert(!music::Frame(data).bytes);
    // A 256 KiB ID3v2.4 tag is skipped in a ring half its size.
    content.assign(262154,0);
    memcpy(content.data(),"ID3",3);
    content[3]=4;
    content[7]=16;
    for(int i=0;i<100;++i) {
        content.append("\xff\xfb\xe4",3);
        content.append(957,0);
    }
    content.append("TAG").append(125,0);
    mime="audio/mpeg";
    static int final_ms=0;
    assert(!music::Stream("test",audio,cancelled,updateState,
        [](int ms,bool estimated){ if(!estimated) final_ms=ms; }));
    assert(final_ms==2400 && allocations==0);
    // Put the first MPEG sync three bytes before wrap. Its header and body
    // both need the contiguous scratch tail while the producer refills.
    content.erase(10,262154-(128*1024-3));
    const unsigned tagSize=128*1024-3-10;
    for (int i=0;i<4;++i) content[9-i]=(tagSize>>(7*i))&127;
    audio.frames=0;
    assert(!music::Stream("test",audio,cancelled,updateState));
    assert(audio.frames==100 && allocations==0);
    content = readFixture(std::string(argv[1]) + "/evening.mp3");
    mime = "audio/mpeg";
    opens=audio.frames=0;
    assert(!music::Stream("test",audio,cancelled,updateState));
    const auto expected=audio.frames;
    opens=0;openFailures=2;
    assert(!music::Stream("test",audio,cancelled,updateState) && opens==3);
    opens=0;openFailures=4;
    assert(music::Stream("test",audio,cancelled,updateState) && opens==3);
    openFailures=0;
    resumeTest=true;
    for(int i=0;i<4;i++){
        code=200;opens=0;audio.frames=0;
        wrongTag=i==1;wrongRange=i==2;ignoreRange=i==3;
        auto err=music::Stream("test",audio,cancelled,updateState);
        assert(opens==2 && allocations==0);
        if(i==0)assert(!err && audio.frames==expected);
        else assert(err && audio.frames==0);
    }
    resumeTest=false;code=200;
    cut = true;
    assert(music::Stream("test", audio, cancelled, updateState));
    cut = false;
    code = 404;
    assert(music::Stream("test", audio, cancelled, updateState));
    code = 200;
    mime = "text/html";
    assert(music::Stream("test", audio, cancelled, updateState));
    mime = "audio/mpeg";
    content = "ID3xxxxxxxxxxxx";
    assert(music::Stream("test", audio, cancelled, updateState));
    content = readFixture(std::string(argv[1]) + "/evening.mp3");
    auto start = content.find_first_of(char(0xff), 10);
    assert(start != content.npos);
    auto payload = content.substr(start);
    for (int i = 0; i < 8; i++)
        content += payload;
    audio.frames = 0;
    audio.on_frame = []() { cancelled = true; };
    music::Stream("test", audio, cancelled, updateState);
    assert(audio.frames == 1 && allocations == 0);
}
