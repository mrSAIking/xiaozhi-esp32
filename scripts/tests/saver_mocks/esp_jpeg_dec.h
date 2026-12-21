#pragma once
#include <cstdint>

using jpeg_dec_handle_t = void*;
struct jpeg_dec_config_t { int output_type, rotate; };
struct jpeg_dec_io_t { uint8_t* inbuf; int inbuf_len; uint8_t* outbuf; };
struct jpeg_dec_header_info_t { int width, height; };
#define DEFAULT_JPEG_DEC_CONFIG() {}
constexpr int JPEG_PIXEL_FORMAT_RGB565_LE = 0, JPEG_ROTATE_0D = 0, JPEG_ERR_OK = 0;
inline bool saver_decode_failure = false;
inline int jpeg_dec_open(jpeg_dec_config_t*, jpeg_dec_handle_t* decoder) {
    *decoder = &saver_decode_failure;
    return JPEG_ERR_OK;
}
inline int jpeg_dec_parse_header(jpeg_dec_handle_t, jpeg_dec_io_t*, jpeg_dec_header_info_t* header) {
    *header = {320,480};
    return JPEG_ERR_OK;
}
inline int jpeg_dec_process(jpeg_dec_handle_t, jpeg_dec_io_t*) { return saver_decode_failure ? -1 : JPEG_ERR_OK; }
inline void jpeg_dec_close(jpeg_dec_handle_t) {}
