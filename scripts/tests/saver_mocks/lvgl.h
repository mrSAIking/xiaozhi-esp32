#pragma once
#include <cstdint>

struct lv_obj_t { lv_obj_t* child = nullptr; };
struct lv_image_dsc_t {
    struct { unsigned magic, cf, w, h, stride; } header;
    unsigned data_size;
    const uint8_t* data;
};
constexpr int LV_IMAGE_HEADER_MAGIC = 0x19, LV_COLOR_FORMAT_RGB565 = 16, LV_OBJ_FLAG_SCROLLABLE = 1;
inline lv_obj_t* saver_active_screen = nullptr;
inline lv_obj_t* lv_obj_create(lv_obj_t*) { return new lv_obj_t; }
inline lv_obj_t* lv_image_create(lv_obj_t* parent) { return parent->child = new lv_obj_t; }
inline void lv_obj_remove_style_all(lv_obj_t*) {}
inline void lv_obj_remove_flag(lv_obj_t*, int) {}
inline void lv_image_set_src(lv_obj_t*, const lv_image_dsc_t*) {}
inline void lv_obj_set_pos(lv_obj_t*, int, int) {}
inline void lv_screen_load(lv_obj_t* screen) { saver_active_screen = screen; }
inline lv_obj_t* lv_screen_active() { return saver_active_screen; }
inline void lv_obj_delete(lv_obj_t* screen) { delete screen->child; delete screen; }
