#include "image_transaction.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace aura::strip_flash;
namespace p = aura::strip_probe;
struct Device {
    std::vector<uint8_t> data = std::vector<uint8_t>(Spare-A,255);
    int reads=0, failRead=0;
    int cut=0, ops=0, left=Payload;
    bool damaged=false, io=false;
    uint8_t color=1;
    bool Read(uint32_t addr,uint32_t n,uint8_t* buf){
        assert(Allowed(addr,n) && n<=Sector);
        memcpy(buf,data.data()+addr-A,n);
        return !io && ++reads!=failRead;
    }
    std::vector<uint8_t> clip;
    bool Receive(uint8_t* buf,uint32_t n){
        if(left<int(n))return false;
        left-=n;
        if(clip.empty()) memset(buf,color,n);
        else memcpy(buf,clip.data()+clip.size()-left-n,n);
        return true;
    }
    bool Erase(uint32_t addr){
        assert(addr%Sector==0 && Allowed(addr,Sector));
        bool ok=++ops!=cut;
        memset(data.data()+addr-A,255,ok?Sector:Sector/2);
        return ok;
    }
    bool Write(uint32_t addr,uint32_t n,const uint8_t* buf){
        assert(Allowed(addr,n) && n<=Sector);
        bool ok=++ops!=cut;
        for(uint32_t i=0;i<(ok?n:n/2);++i){
            auto& byte=data.at(addr+i-A);
            assert(byte==255);
            byte=buf[i];
        }
        if(damaged && n==Sector)data[addr-A]^=1;
        return ok;
    }
};
uint8_t scratch[Sector];
uint32_t sum(int c){
    std::vector<uint8_t> pixels(Payload,c);
    return Crc(0,pixels.data(),Payload);
}
uint64_t reboot(Device& d){
    Reader reader;
    Result status;
    do {
        status=reader.Verify(scratch,[&](auto off,auto n){return d.Read(off,n,scratch);});
    } while(status==Result::Checking);
    return status==Result::Ready ? reader.slots[reader.base==A?0:1].generation : 0;
}
int main(){
    Device d;
    uint64_t gen=0;
    auto run=[&](Action a,uint64_t expected,uint32_t crc=0,uint32_t n=Payload){
        d.ops=0;
        return Execute(d,scratch,a,n,crc,expected,gen);
    };
    assert(!run(Action::Inspect,0) && !gen && !d.ops);
    for(auto n:{0u,Payload-1,Payload+1,0xffffffffu})
        assert(run(Action::Upload,0,0,n) && !d.ops);
    const auto first=sum(1), second=sum(2);
    assert(!run(Action::Upload,0,first) && gen==1 && reboot(d)==1);
    assert(run(Action::Upload,0,first) && !d.ops);
    auto old=d.data;
    Device media;
    media.data=old;
    media.clip.resize(Payload);
    const auto size=fread(media.clip.data(),1,Payload,stdin);
    assert(AnimatedSize(size));
    media.clip.resize(size);
    const auto good=media.clip;
    auto upload=[&](){
        media.ops=0;
        media.left=int(size);
        return Execute(media,scratch,Action::Upload,size,Crc(0,media.clip.data(),size),1,gen);
    };
    for(int offset:{4,6,8,10,12,16,20,536,538,540,544,546,548,550,552}){
        media.clip=good;
        auto* b=media.clip.data();
        Put(b+offset,offset==552?0:0xffff,2);
        if(offset>20) Put(b+16,Crc(0,b+24,size-24),4);
        if(offset!=20) Put(b+20,Crc(0,b,20),4);
        assert(upload() && reboot(media)==1);
    }
    media.clip=good;
    for(int i=1;;++i){
        media.data=old;
        media.cut=i;
        if(!upload()) break;
        assert(i<50 && reboot(media)==1);
    }
    assert(reboot(media)==2);
    media.data[B-A+Sector+600]^=1;
    assert(reboot(media)==1);
    d.color=2;
    d.io=true;
    assert(run(Action::Upload,1,second) && !d.ops);
    d.io=false;
    for(int i=1;;++i){
        d.data=old; d.reads=0; d.failRead=i; d.left=Payload;
        if(!run(Action::Upload,1,second)) break;
        d.failRead=0;
        auto surviving=reboot(d);
        assert((surviving==1 || surviving==2) && i<250);
        assert(!memcmp(old.data(),d.data.data(),B-A));
    }
    d.failRead=0; d.data=old;
    d.left=Payload-1;
    assert(run(Action::Upload,1,second) && reboot(d)==1);
    d.left=Payload;
    assert(run(Action::Upload,1,first) && reboot(d)==1);
    d.damaged=true;d.left=Payload;
    assert(run(Action::Upload,1,second) && reboot(d)==1);
    d.damaged=false;
    for(int i=1;;++i){
        d.data=old; d.cut=i; d.left=Payload;
        if(!run(Action::Upload,1,second))break;
        assert(reboot(d)==1 && i<200);
        assert(!memcmp(old.data(),d.data.data(),B-A));
    }
    assert(reboot(d)==2 && gen==2);
    auto pair=d.data;
    d.data[B-A+Sector]^=1;
    assert(reboot(d)==1);
    for(int i=1;;++i){
        d.data=pair; d.cut=i;
        if(!run(Action::Delete,2))break;
        auto surviving=reboot(d);
        assert((surviving==2 || !surviving) && i<200);
    }
    assert(!reboot(d));
    for(auto v:d.data)assert(v==255);
    d.cut=0;
    for(int i=0;i<55;++i){
        d.left=Payload;
        assert(!run(Action::Upload,i,second) && reboot(d)==uint64_t(i+1));
    }
    {p::StorageLease lock; assert(lock.acquired && !p::Start(true));
     p::StorageLease other;assert(!other.acquired);}
    assert(p::Start(true));
    p::StorageLease busy;assert(!busy.acquired);
}
