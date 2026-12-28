#pragma once
#include "media_stream.h"
#include <cstring>
#include <initializer_list>

namespace aura::strip_flash {
enum class Action { Inspect, Upload, Delete };

inline void Put(uint8_t* dst, uint64_t value, unsigned bytes) {
    for (unsigned i=0; i<bytes; ++i) dst[i]=uint8_t(value>>(8*i));
}

// Caller holds StorageLease and supplies one internal sector. IO rechecks
// station, voice, timer and music priority at every operation boundary.
template<typename Device>
const char* Execute(Device& dev, uint8_t* buf, Action action, uint32_t size,
                    uint32_t crc, uint64_t expected, uint64_t& generation, uint32_t* stored=nullptr) {
    constexpr auto failure = "Storage operation interrupted. Check stored image again.";
    if (action==Action::Upload && size!=Payload && !AnimatedSize(size)) return "Unsupported media size";
    Reader reader;
    Result result;
    do {
        result=reader.Verify(buf,[&](uint32_t off,uint32_t n){ return dev.Read(off,n,buf); });
    } while(result==Result::Checking);
    if (result==Result::Io) return failure;
    if (reader.slots[0].generation && reader.slots[0].generation==reader.slots[1].generation)
        return "Ambiguous image generations";
    const auto active=reader.verified ? reader.base : 0u;
    generation=active ? reader.slots[active==A?0:1].generation : 0;
    if (stored) *stored=active ? reader.Size() : 0;
    if (action==Action::Inspect) return nullptr;
    if (generation!=expected) return "Stored image changed. Check again.";
    const auto target=active==A ? B : A;
    if (action==Action::Delete) {
        // Remove the older copy first so an interrupted delete never revives it.
        // Metadata first in each slot. Retrying can finish clearing orphan pixels.
        for (auto addr : {target,target==A?B:A}) {
            for (uint32_t pos=0; pos<B-A; pos+=Sector) {
                if (!dev.Read(addr+pos,Sector,buf)) return failure;
                uint32_t i=0;
                while(i<Sector && buf[i]==255) ++i;
                if(i==Sector) continue;
                if(!dev.Erase(addr+pos) || !dev.Read(addr+pos,Sector,buf)) return failure;
                for(auto j=0u;j<Sector;++j) if(buf[j]!=255) return failure;
            }
        }
        generation=0;
        if (stored) *stored=0;
        return nullptr;
    }
    if (action!=Action::Upload || generation==UINT64_MAX) return "Invalid operation or generation";
    uint32_t incoming=0, body=0, expectedBody=0;
    for(uint32_t pos=0;pos<size;pos+=Sector) {
        const auto n=size-pos<Sector ? size-pos : Sector;
        if(!dev.Receive(buf,n)) return "Upload incomplete or cancelled";
        // A padded animation must not be published as a raw static image.
        if(!pos && size==Payload && MediaHeader(buf,u32(buf+12))) return "Padded animation";
        if(!pos && size!=Payload) {
            if(!MediaHeader(buf,size)) return "Invalid AUM1 header";
            expectedBody=u32(buf+16);
        }
        incoming=Crc(incoming,buf,n);
        if(!pos && !dev.Erase(target)) return failure;
        auto addr=target+Sector+pos;
        if(!dev.Erase(addr) || !dev.Write(addr,n,buf)) return failure;
    }
    if(incoming!=crc) return "Upload checksum mismatch";
    uint32_t readback=0;
    auto read=[&](uint32_t off,uint32_t n){
        return off<size && n<=size-off && dev.Read(target+Sector+off,n,buf);
    };
    for(uint32_t pos=0;pos<size;pos+=Sector) {
        const auto n=size-pos<Sector ? size-pos : Sector;
        if(!read(pos,n)) return failure;
        readback=Crc(readback,buf,n);
        const auto skip=pos ? 0u : 24u;
        if(size!=Payload) body=Crc(body,buf+skip,n-skip);
    }
    if(readback!=crc) return "Flash verification failed";
    if(size!=Payload) {
        Animation stream;
        if(body!=expectedBody || !stream.Open(size,buf,read,nullptr)) return "Invalid animation checksum";
        while(!stream.wrapped)
            if(!stream.Next(buf,read)) return "Invalid animation data or read failure";
    }
    uint8_t header[48]{};
    std::memcpy(header,"ARV3",4);
    Put(header+4,size==Payload?1:2,2);
    Put(header+6,32,2);
    Put(header+8,320,2);
    Put(header+10,480,2);
    Put(header+12,size,4);
    Put(header+16,generation+1,8);
    Put(header+24,crc,4);
    Put(header+28,Crc(0,header,28),4);
    std::memcpy(header+32,"DONE",4);
    std::memcpy(header+36,header+28,4);
    Put(header+40,generation+1,8);
    if(!dev.Write(target,32,header) || !dev.Read(target,Sector,buf) ||
       std::memcmp(buf,header,32)) return failure;
    for(uint32_t i=32;i<Sector;++i) if(buf[i]!=255) return failure;
    // Only this last write publishes the new generation. Never invalidate
    // the previous slot, even if a final read or HTTP response fails.
    if(!dev.Write(target+32,16,header+32) || !dev.Read(target,Sector,buf)) return failure;
    Record committed;
    committed.Parse(buf);
    if(committed.generation!=generation+1 || committed.checksum!=crc) return failure;
    if (stored) *stored=size;
    ++generation;
    return nullptr;
}
} // namespace aura::strip_flash
