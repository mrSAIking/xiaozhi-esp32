#pragma once

#include "aura_calendar.h"
#include <cassert>
#include <cstdlib>
#include <cstring>

inline bool fail_alloc = false, fail_art = false, fail_object = false, busy_clock = false;
inline int allocated = 0, copies = 0, invalidated = 0;
inline uint32_t committed = 0, pending = 0;
inline int writes = 0;
inline bool fail_commit = false;
inline aura::calendar::DateTime clock_value;

inline constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
inline constexpr int LV_IMAGE_HEADER_MAGIC = 1, LV_COLOR_FORMAT_RGB565 = 2, LV_OBJ_FLAG_SCROLLABLE = 4;
inline void* heap_caps_aligned_alloc(int alignment, size_t bytes, int caps) {
    assert(alignment == 64 && caps == 3);
    if (fail_alloc)
        return nullptr;
    auto* frame = std::malloc(bytes);
    assert(frame);
    ++allocated;
    return frame;
}
inline void heap_caps_free(void* frame) { assert(allocated > 0); --allocated; std::free(frame); }

struct lv_obj_t {};
struct lv_area_t { int x1, y1, x2, y2; };
struct lv_image_dsc_t {
    struct { int magic, cf, w, h, stride; } header;
    uint32_t data_size;
    const uint8_t* data;
};
inline lv_obj_t fallback, screen, image;
inline lv_obj_t* displayed = &fallback;
inline lv_area_t updated{};
inline lv_obj_t* lv_screen_active() { return displayed; }
inline void lv_screen_load(lv_obj_t* next) { displayed = next; }
inline lv_obj_t* lv_obj_create(lv_obj_t*) { return fail_object ? nullptr : &screen; }
inline lv_obj_t* lv_image_create(lv_obj_t* parent) { assert(parent == &screen); return &image; }
inline void lv_obj_remove_style_all(lv_obj_t*) {}
inline constexpr int LV_OBJ_FLAG_HIDDEN = 8;
inline int dot_changes = 0;
inline bool dot_hidden = false;
inline void lv_obj_add_flag(lv_obj_t*, int flag) {
    if (flag == LV_OBJ_FLAG_HIDDEN) { dot_hidden = true; ++dot_changes; }
}
inline void lv_obj_remove_flag(lv_obj_t*, int flag) {
    if (flag == LV_OBJ_FLAG_HIDDEN) { dot_hidden = false; ++dot_changes; }
}
inline void lv_obj_set_pos(lv_obj_t*, int, int) {}
inline void lv_image_set_src(lv_obj_t*, const lv_image_dsc_t* dsc) {
    assert(dsc->data && (dsc->data_size == 320 * 480 * 2 || dsc->data_size == 320 * 60 * 2 || dsc->data_size == 6 * 6 * 2));
}
inline void lv_obj_invalidate(lv_obj_t*) { invalidated = -1; }
inline void lv_obj_invalidate_area(lv_obj_t*, const lv_area_t* area) { ++invalidated; updated = *area; }
inline void lv_obj_delete(lv_obj_t* object) { assert(displayed != object); }
inline void lv_image_cache_drop(const lv_image_dsc_t*) { assert(allocated == 1); }
class Assets {
public:
    static Assets& GetInstance() { static Assets assets; return assets; }
    bool CopyAssetRange(const char* asset, size_t expected, size_t offset, void* frame, size_t size) {
        assert(offset == 0 && expected == size && size == 320 * 480 * 2);
        ++copies;
        if (fail_art)
            return false;
        std::memset(frame, 0, size);
        return std::strcmp(asset, "calendar-day") == 0 || std::strcmp(asset, "calendar-night") == 0;
    }
};
namespace aura {
inline bool ReadCalendarTime(calendar::DateTime& value) {
    if (busy_clock)
        return false;
    value = clock_value;
    return true;
}
}

#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
using esp_err_t = int;
using nvs_handle_t = int;
inline constexpr int ESP_OK = 0, NVS_READONLY = 0, NVS_READWRITE = 1;
inline int nvs_open(const char* name, int, nvs_handle_t* handle) {
    assert(std::strcmp(name, "aura_calendar") == 0);
    *handle = 1;
    return ESP_OK;
}
inline void nvs_close(nvs_handle_t) {}
inline int nvs_get_u32(nvs_handle_t, const char* key, uint32_t* value) {
    assert(std::strcmp(key, "settings_v1") == 0);
    *value = committed;
    return ESP_OK;
}
inline int nvs_set_u32(nvs_handle_t, const char* key, uint32_t value) {
    assert(std::strcmp(key, "settings_v1") == 0);
    pending = value;
    return ESP_OK;
}
inline int nvs_commit(nvs_handle_t) {
    if (fail_commit)
        return -1;
    committed = pending;
    ++writes;
    return ESP_OK;
}
struct cJSON {
    bool yes = false;
    const cJSON *enabled = nullptr, *sync = nullptr, *night = nullptr, *h24 = nullptr;
};
inline const cJSON* cJSON_GetObjectItemCaseSensitive(const cJSON* input, const char* key) {
    if (std::strcmp(key, "enabled") == 0) return input->enabled;
    if (std::strcmp(key, "sync") == 0) return input->sync;
    if (std::strcmp(key, "night") == 0) return input->night;
    return input->h24;
}
inline bool cJSON_IsBool(const cJSON* item) { return item != nullptr; }
inline bool cJSON_IsTrue(const cJSON* item) { return item && item->yes; }
inline cJSON* cJSON_AddObjectToObject(cJSON* item, const char*) { return item; }
inline void cJSON_AddBoolToObject(cJSON*, const char*, bool) {}
