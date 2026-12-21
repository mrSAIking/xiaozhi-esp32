#include "rgb_wallpaper.h"
#include <algorithm>
#include <cstring>
#include <vector>
#include <thread>
#include <cassert>
using namespace aura::saver;

int main() {
    RgbWallpaper w;
    std::vector<uint8_t> frame(w.bytes);
    // Top-left red, bottom-right blue in native ESP32-S3 byte order.
    frame[1]=0xf8; frame[w.bytes-2]=0x1f;
    assert(w.bytes==307200 && w.Crc(reinterpret_cast<const uint8_t*>("123456789"),9)==0xcbf43926);
    auto crc=w.Crc(frame.data(),w.bytes);
    size_t cursor=0, limit=w.bytes, allocations=0;
    auto alloc=[&](){++allocations; return new uint8_t[w.bytes];};
    auto release=[&](uint8_t* p){--allocations; delete[] p;};
    auto receive=[&](uint8_t* p,size_t n){
        assert(n<=1024 && !w.Acquire());
        size_t count=std::min({n,limit-cursor,size_t(509)});
        std::memcpy(p,frame.data()+cursor,count);
        cursor+=count;
        return int(count);
    };
    auto send=[&](uint32_t checksum){
        cursor=0;
        return w.Upload(320,480,w.bytes,checksum,receive,alloc,release);
    };
    assert(!w.Ready() && !w.Acquire());
    assert(w.Upload(480,320,w.bytes,crc,receive,alloc,release)==Result::Invalid);
    for(auto n:{w.bytes-1,w.bytes+1})
        assert(w.Upload(320,480,n,crc,receive,alloc,release)==Result::Invalid);
    assert(!allocations && !cursor);
    assert(w.Upload(320,480,w.bytes,crc,receive,[]{return (uint8_t*)nullptr;},release)==Result::Memory);
    assert(send(crc)==Result::Ok && allocations==1);
    for(int i=0;i<100;i++){
        auto* pixels=w.Acquire();
        assert(pixels && !std::memcmp(pixels,frame.data(),w.bytes));
        assert(send(crc)==Result::Busy && !w.Acquire());
        w.Release();
    }
    auto competing=[&](uint8_t* p,size_t n) {
        if (!cursor) assert(send(crc)==Result::Busy);
        return receive(p,n);
    };
    cursor=0;
    assert(w.Upload(320,480,w.bytes,crc,competing,alloc,release)==Result::Ok);
    assert(allocations==1);
    limit=2001;
    assert(send(crc)==Result::Interrupted && !w.Ready() && !allocations);
    limit=w.bytes;
    assert(send(crc+1)==Result::Checksum && !w.Ready() && !allocations);
    assert(send(crc)==Result::Ok && allocations==1);
    std::atomic<bool> started{false}, resume{false};
    auto pause=[&](uint8_t* p,size_t n){
        started=true;
        while (!resume) std::this_thread::yield();
        return receive(p,n);
    };
    cursor=0;
    std::thread writer([&]{assert(w.Upload(320,480,w.bytes,crc,pause,alloc,release)==Result::Ok);});
    while (!started) std::this_thread::yield();
    assert(!w.Ready() && !w.Acquire());
    assert(w.Upload(320,480,w.bytes,crc,receive,alloc,release)==Result::Busy);
    assert(w.Clear(release)==Result::Busy);
    resume=true;
    writer.join();
    assert(w.Ready() && allocations==1);
    assert(w.Clear(release)==Result::Ok && !allocations && !w.Acquire());
}
