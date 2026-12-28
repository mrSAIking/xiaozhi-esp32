// Host-only display GRAM simulation. Time only the production patch decoder.
#include "media_stream.h"
#include <cassert>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <vector>
using namespace aura::strip_flash;
int main() {
    std::vector<uint8_t> data(Payload);
    const auto size=fread(data.data(),1,Payload,stdin);
    uint8_t scratch[Sector];
    uint16_t strip[1280], palette[256];
    std::vector<uint16_t> gram(Payload/2);
    auto read=[&](uint32_t off,uint32_t n) {
        assert(n<=Sector && off<size && n<=size-off);
        memcpy(scratch,data.data()+off,n);
        return true;
    };
    Animation s;
    assert(s.Open(size,scratch,read,palette));
    using Clock=std::chrono::steady_clock;
    long long ns=0;
    unsigned pixels=0;
    for(int wraps=0; wraps<3;) {
        auto before=Clock::now();
        assert(s.Next(scratch,read,palette,strip));
        ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-before).count();
        for(int r=0;r<4;++r)
            memcpy(gram.data()+(s.y+r)*320+s.x,strip+r*s.width,s.width*2);
        pixels+=s.width*4;
        if(!s.left) {
            fprintf(stderr,"%u %d %u %lld\n",Crc(0,reinterpret_cast<uint8_t*>(gram.data()),Payload),
                    s.delay,pixels,ns);
            if(!wraps && !s.wrapped) assert(fwrite(gram.data(),1,Payload,stdout)==Payload);
            if(s.wrapped) ++wraps;
            ns=0;
            pixels=0;
        }
    }
}
