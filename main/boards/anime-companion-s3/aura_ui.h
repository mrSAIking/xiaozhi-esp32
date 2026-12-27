#pragma once
#include "dialogue.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <deque>
#include <cstring>

namespace aura {
constexpr unsigned HomeDot(bool listening, bool monitoring) {
    return listening ? 0x22ff66u : monitoring ? 0x8b5cf6u : 0u;
}
inline bool Listening(bool listening, bool processor, bool awaiting_drain) {
    return listening && processor && !awaiting_drain;
}
inline int ScrollX(int width, int64_t elapsed) {
    constexpr int viewport = 300;
    if (width <= viewport)
        return (viewport - width) / 2;
    const int64_t travel = (width - viewport) * 1000LL / 35;
    const int64_t t = elapsed % (2 * travel + 1400);
    return -int(
        std::clamp<int64_t>(t <= travel + 700 ? t - 700 : 2 * travel + 1400 - t, 0, travel) * 35 /
        1000);
}
class BodyBudget {
public:
    BodyBudget(int mhz, bool speaking) : rate_(mhz), remaining_(speaking ? 9000 : 18000) {}
    bool Available() const { return remaining_ > 0; }
    void Charge(int pixels, int cpu_us) { remaining_ -= 24 * pixels / rate_ + std::max(cpu_us, 1); }

private:
    int rate_, remaining_;
};

// Conversation audio has sentence events, but no word timestamps. A closed
// sentence uses its packet span. While still streaming use a speaking-rate
// estimate, advancing only on the speaker clock, never on wall time.
class Captions {
    struct Cue {
        uint32_t start, end;
        std::string words;
        unsigned units;
    };
    std::deque<Cue> cues_;
    size_t bytes_ = 0, offset_ = 0;
    unsigned consumed_ = 0;
    uint32_t until_ = 0;
    bool enabled_ = false, ended_ = false, local_ = false;
    int64_t shown_ = 0;
    int x_ = 10, width_ = 0, remaining_ = 1000;
    unsigned measured_ = ~0u;

    static size_t Next(const std::string& s, size_t i) {
        do { ++i; } while (i < s.size() && (uint8_t(s[i]) & 0xc0) == 0x80);
        return i;
    }
    static bool Space(char c) { return uint8_t(c) <= 32; }
    static size_t Word(const std::string& s, size_t i) {
        // CJK can wrap between ideographs. Keep other multibyte words intact.
        const size_t limit = i + 96; // Bound work on long URLs and unspaced input.
        while (i < s.size() && i < limit && !Space(s[i])) {
            auto lead = uint8_t(s[i]);
            if (lead >= 0xe3 && lead <= 0xed) return Next(s,i);
            i = Next(s,i);
        }
        return i;
    }
    static unsigned Units(const std::string& s) {
        unsigned n = 0;
        for (size_t i = 0; i < s.size();) {
            if (Space(s[i])) ++i;
            else { i = Word(s,i); ++n; }
        }
        return n;
    }
    void ResetChunk() {
        offset_ = consumed_ = until_ = 0;
        remaining_ = 1000;
    }
    template<class Measure>
    void Chunk(Cue& cue, Measure width, bool two_lines) {
        auto& s = cue.words;
        std::string chunk;
        size_t line = 0;
        unsigned left = cue.units - consumed_;
        unsigned count = left <= 7 ? left : 5;
        for (unsigned n = 0; n < count; ++n) {
            while (offset_ < s.size() && Space(s[offset_])) ++offset_;
            size_t end = Word(s, offset_);
            size_t old = chunk.size();
            if (old && offset_ && Space(s[offset_-1])) chunk += ' ';
            chunk.append(s, offset_, end-offset_);
            if (width(chunk.c_str()+line,chunk.size()-line) > 300) {
                chunk.resize(old);
                if (old && (!two_lines || line)) break;
                if (old) { chunk += '\n'; line = chunk.size(); }
                chunk.append(s, offset_, end-offset_);
                if (width(chunk.c_str()+line,chunk.size()-line) > 300) {
                    // Only an individual oversized word may be split.
                    while (chunk.size()>line && width(chunk.c_str()+line,chunk.size()-line)>300) {
                        do { --end; } while (end>offset_ && (uint8_t(s[end])&0xc0)==0x80);
                        chunk.resize(line+end-offset_);
                    }
                    if (end==offset_) end=Next(s,offset_);
                    offset_=end;
                    break;
                }
            }
            offset_ = end;
            ++consumed_;
            if (n >= 2 && std::strchr(",;.!?",chunk.back())) break;
        }
        text = std::move(chunk);
        width_ = width(text.c_str(),text.size());
        x_ = 10 + std::max(0,(300-width_)/2);
        ++revision;
    }
public:
    std::string text;
    unsigned revision = 0;
    bool assistant = false;
    void Enable(bool value) {
        if (enabled_ != value) { enabled_ = value; ++revision; }
    }
    bool Visible() const { return enabled_ && !text.empty(); }
    size_t Buffered() const { return bytes_; }
    void Clear() {
        text.clear();
        cues_.clear();
        bytes_ = 0;
        assistant = ended_ = local_ = false;
        ResetChunk();
        ++revision;
    }
    void Finish() { ended_ = true; }
    void Seal(uint32_t end) {
        if (!cues_.empty() && !cues_.back().end) cues_.back().end = end;
    }
    void Sentence(uint32_t start, const char* value) {
        if (ended_ || local_) Clear();
        if (!value) return;
        Seal(start);
        if (cues_.size() >= 32 || bytes_ >= 8192) return;
        size_t n = std::min(strlen(value), 8192 - bytes_);
        while (n && (uint8_t(value[n]) & 0xc0) == 0x80) --n;
        auto s = Dialogue({value,n});
        if (s.size() > 8192 - bytes_) return;
        unsigned units = Units(s);
        if (!units) return;
        bytes_ += s.size();
        cues_.push_back({start,0,std::move(s),units});
    }
    void Submit(bool answer, const char* value, int64_t now) {
        Clear();
        if (!value || !*value) return;
        size_t n = std::min<size_t>(strlen(value),1024);
        while (n && (uint8_t(value[n]) & 0xc0)==0x80) --n;
        text = Dialogue({value,n});
        shown_ = now;
        local_ = assistant = answer;
    }
    template<class Measure>
    void Tick(int64_t now, bool playing, Measure width, uint32_t pos, bool two_lines=true) {
        if ((ended_ || local_) && !playing) { Clear(); return; }
        while (!cues_.empty() && cues_.front().end && pos >= cues_.front().end) {
            bytes_ -= cues_.front().words.size();
            cues_.pop_front();
            ResetChunk();
            if (assistant) { text.clear(); ++revision; }
        }
        if (cues_.empty() || pos < cues_.front().start) {
            if (!text.empty()) {
                if (measured_ != revision) {
                    measured_ = revision;
                    width_ = width(text.c_str(),text.size());
                }
                x_ = 10 + ScrollX(width_,now-shown_);
            }
            return;
        }
        auto& cue = cues_.front();
        const unsigned span = cue.end ? cue.end - cue.start : cue.units * 370;
        const unsigned elapsed = pos - cue.start;
        // Recompute when a later sentence event closes the current span.
        unsigned budget = 4;
        do {
            until_ = uint64_t(span) * consumed_ / cue.units;
            if (consumed_ && (elapsed < until_ || consumed_ == cue.units)) break;
            assistant = true;
            Chunk(cue,width,two_lines);
            shown_ = now;
        } while (--budget && consumed_ < cue.units);
        until_ = uint64_t(span) * consumed_ / cue.units;
        remaining_ = cue.end || consumed_ < cue.units ? int(until_) - int(elapsed) : 1000;
    }
    int X() const { return x_; }
    void FontChanged() { ++revision; }
    int StripOpacity(int64_t) const { return Visible() ? 255 : 0; }
    int Opacity(int64_t now) const {
        if (!Visible()) return 0;
        return int(std::clamp<int64_t>(std::min<int64_t>(remaining_,now-shown_),0,120)*255/120);
    }
};
}  // namespace aura
