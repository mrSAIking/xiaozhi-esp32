#include "strip_flash.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace aura::strip_probe;
using namespace aura::strip_flash;

int main() {
    static_assert(ValidLayout(0x920000,0x6e0000,false));
    static_assert(!ValidLayout(0x921000,0x6e0000,false));
    static_assert(!ValidLayout(0x920000,0x6e0000,true));
    static_assert(!ValidLayout(0x920000,0x6d0000,false));
    static_assert(!Allowed(A-1,1) && !Allowed(Spare-1,2) && !Allowed(A,0xffffffff));
    static_assert(Allowed(Spare-Bytes,Bytes) && !Allowed(Spare,1));
    std::vector<uint8_t> slot(B-A), data(Spare-A,255);
    assert(fread(slot.data(),1,slot.size(),stdin)==slot.size());
    uint8_t scratch[4096];
    int reads=0, fail=0;
    auto fetch = [&](uint32_t off, uint32_t n) {
        assert(Allowed(off,n) && n<=sizeof scratch);
        if (++reads==fail) return false;
        memcpy(scratch,&data[off-A],n);
        return true;
    };
    auto check = [&](Result expected, uint32_t slot_start=0) {
        Reader r;
        reads=0;
        Result result=Result::Checking;
        for (int n=0; n<200 && result==Result::Checking; ++n)
            result=r.Verify(scratch,fetch);
        assert(result==expected);
        if (expected!=Result::Ready) return;
        assert(r.base==slot_start);
        for (int row=0; row<480; row+=Rows) {
            assert(r.Load(row,fetch));
            for(int i=0;i<1600;++i)
                assert(u16(scratch+2*i)==Pixel(i%320,row+i/320));
        }
        assert(!r.Load(480,fetch) && !r.Load(-5,fetch) && !r.Load(1,fetch));
        fail=reads+1;
        assert(!r.Load(0,fetch));
        fail=0;
    };
    check(Result::Invalid);
    for (int i : {0,4,6,8,10,12,16,24,28,32,36,40,48,4095,4096,311295}) {
        memcpy(data.data(),slot.data(),slot.size());
        data[i]^=1;
        check(Result::Invalid);
    }
    memcpy(data.data(),slot.data(),slot.size());
    for(int i : {1,2,3,98}) { fail=i; check(Result::Io); }
    fail=0;
    for(int i=0;i<10;++i) check(Result::Ready,A);
    memcpy(data.data()+B-A,slot.data(),slot.size());
    check(Result::Invalid); // ambiguous generation
    data[16]=data[40]=2;
    uint32_t crc=Crc(0,data.data(),28);
    memcpy(&data[28], &crc, 4);
    memcpy(&data[36], &crc, 4);
    check(Result::Ready,A);
    data[4096]^=1;
    check(Result::Ready,B);
    data[0]=0;
    check(Result::Ready,B);
}
