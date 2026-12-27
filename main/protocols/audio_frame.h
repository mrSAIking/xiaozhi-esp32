#pragma once
#include <cstddef>
#include <cstdint>

// The transport owns these bytes for the duration of its callback.
struct AudioView {
    const uint8_t* data;
    size_t length;
    uint32_t stamp;
};
inline AudioView AudioFrame(int version,const char* bytes,size_t size) {
    auto p=reinterpret_cast<const uint8_t*>(bytes);
    const size_t header=version==2 ? 16 : version==3 ? 4 : 0;
    if (!p || size<=header) return {};
    auto word=[p](int i) { return (uint32_t(p[i])<<24) | (uint32_t(p[i+1])<<16) |
                                  (uint32_t(p[i+2])<<8) | p[i+3]; };
    const size_t length=size-header;
    if (version==2 && (p[2] || p[3] || word(12)!=length)) return {};
    if (version==3 && (p[0] || (size_t(p[2])*256+p[3])!=length)) return {};
    return {p+header,length,version==2 ? word(8) : 0u};
}
