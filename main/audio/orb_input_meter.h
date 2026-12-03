#pragma once
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

// The reader gets a coherent amplitude and timestamp from one lock-free word.
class OrbInputMeter {
public:
    void Enable(bool enabled) {
        enabled_ = enabled;
        if (!enabled) latest_ = 0;
    }
    bool Enabled() const { return enabled_.load(); }
    void Publish(const int16_t* pcm, size_t size, int channels, uint32_t ms) {
        if (!enabled_ || !size || channels <= 0) return;
        uint64_t sum=0;
        unsigned count=0;
        for(size_t i=0;i<size;i+=4*channels){
            int32_t v=pcm[i];
            sum+=v*v;
            ++count;
        }
        const float rms=std::sqrt(float(sum)/count)/32768;
        const auto level=static_cast<uint32_t>(rms*255+.5f);
        latest_ = ((ms & 0xffffffu)<<8) | level;
    }
    float Read(uint32_t ms) const {
        if (!enabled_) return 0;
        const auto word=latest_.load();
        if (((ms-(word>>8))&0xffffffu)>150) return 0;
        return (word&255)/255.f;
    }
private:
    std::atomic<bool> enabled_{false};
    std::atomic<uint32_t> latest_{0};
};
