// test_avatar_startup.py embeds the production SetupUI selection and framebuffer methods.
#include "avatar_startup.h"
#include <cassert>
#include <cstring>

constexpr size_t kFrameBytes = 320 * 480 * sizeof(uint16_t);
constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2, ESP_ERR_NO_MEM = 3;
constexpr int LV_OBJ_FLAG_SCROLLABLE = 1;
struct Object {};
Object screen, image;
uint16_t framebuffer[kFrameBytes / 2];
bool allocation_fails = true;
bool overlays_fail = false;
int allocation_calls = 0, screen_calls = 0, overlays = 0, logged_mode = -99;
int frees = 0, deleted = 0;
const char* logged_background = nullptr;
void ESP_LOGI(const char*, const char*, const char*, const char*, const char* color, int mode) {
    logged_mode = mode;
    logged_background = color;
}
void ESP_LOGI(const char*, const char*, size_t) {}
#define ESP_LOGE(...) ((void)0)
void* heap_caps_aligned_alloc(int alignment, size_t bytes, int caps) {
    assert(alignment == 64 && bytes == kFrameBytes && caps == 3);
    ++allocation_calls;
    return allocation_fails ? nullptr : framebuffer;
}
void heap_caps_free(void*) { ++frees; }
Object* lv_obj_create(Object*) { ++screen_calls; return &screen; }
void lv_obj_delete(Object*) { ++deleted; }
void lv_obj_remove_style_all(Object*) {}
void lv_obj_remove_flag(Object*, int) {}
Object* lv_image_create(Object*) { return &image; }
void lv_image_set_src(Object*, const void*) {}
void lv_obj_set_pos(Object*, int, int) {}

class AvatarDisplay {
public:
    // Match the load() interface of the production atomics.
    template<class T> struct Preference {
        T value;
        T load() const { return value; }
    };
    Preference<orb::Visual> visual_{orb::Visual::Aura};
    Preference<bool> requested_half_{false}, requested_white_{false};
    uint16_t* frame_ = nullptr;
    Object *avatar_screen_ = nullptr, *image_ = nullptr;
    Object *dot_ = nullptr, *caption_bar_ = nullptr, *caption_label_ = nullptr;
    struct { const uint8_t* data = nullptr; } descriptor_;
    bool CreateOverlays() { ++overlays; return !overlays_fail; }
    avatar::CharacterRequest RequestedCharacter() const;
    bool EnsureFramebuffer();
    void SetupUI() {
        // STARTUP_SELECTION
    }
};

// DISPLAY_METHODS

int main() {
    using namespace avatar;
    AvatarDisplay display;
    const int visual_ids[] = {-1, 0, 1, 2, 3, 127};
    const int expected[] = {2, 2, 2, -1, 4, 2};
    for (size_t i = 0; i < std::size(visual_ids); ++i) {
        for (bool half : {false, true}) {
            for (bool white : {false, true}) {
                display.visual_.value = orb::RestoreVisual(visual_ids[i]);
                display.requested_half_.value = half;
                display.requested_white_.value = white;
                display.SetupUI();
                assert(logged_mode == (expected[i] < 0 ? -1 : expected[i] + half));
                assert(std::strcmp(logged_background, white ? "white" : "black") == 0);
                assert(allocation_calls == 0 && screen_calls == 0);
                int attempts = 0;
                assert(TryCharacter(display.RequestedCharacter(), [&](int mode, bool bg) {
                    ++attempts;
                    const auto slice = CharacterPixels(mode, bg);
                    assert(slice.bank && slice.bytes >= kFrameBytes);
                    assert(slice.offset % 2 == 0 && slice.bytes % 2 == 0);
                    assert(slice.offset + slice.bytes <= 2 * size_t(slice.bank->stride));
                    assert(bg == white);
                    if (mode >= kAuronFull)
                        return false;  // Missing/mismatched Auron must try the matching Aura view.
                    assert(mode == kAuraFull + half);
                    return true;
                }) == (expected[i] != -1));
                assert(attempts == (expected[i] == -1 ? 0 : expected[i] == 4 ? 2 : 1));
            }
        }
    }
    for (int id : {-2147483647, -1, 0, 1, 6, 127, 2147483647})
        assert(!CharacterPixels(id, false).bank);
    assert(ResolveCharacterMode({static_cast<orb::Visual>(255), true, false}) == 3);
    assert(!TryCharacter({orb::Visual::Auron, false, false}, [](int, bool) { return false; }));
    assert(!display.EnsureFramebuffer() && display.frame_ == nullptr && !screen_calls);
    allocation_fails = false;
    overlays_fail = true;
    assert(!display.EnsureFramebuffer() && !display.frame_ && !display.avatar_screen_ && !display.image_);
    assert(frees == 1 && deleted == 1);
    overlays_fail = false;
    assert(display.EnsureFramebuffer() && display.frame_ == framebuffer);
    assert(display.EnsureFramebuffer() && allocation_calls == 3 && screen_calls == 2 && overlays == 2);

    assert(StartupScreen(kDeviceStateStarting, false, false, false) == Screen::Boot);
    assert(StartupScreen(kDeviceStateWifiConfiguring, false, false, false) == Screen::System);
    assert(StartupScreen(kDeviceStateWifiConfiguring, true, false, false) == Screen::Visual);
    assert(StartupScreen(kDeviceStateActivating, false, false, false) == Screen::Boot);
    assert(StartupScreen(kDeviceStateActivating, false, false, true) == Screen::System);
    assert(StartupScreen(kDeviceStateActivating, true, true, false) == Screen::System);
    assert(StartupScreen(kDeviceStateIdle, false, true, false) == Screen::System);
    assert(StartupScreen(kDeviceStateIdle, false, false, false) == Screen::Visual);
    assert(!StartupWaitExpired(kDeviceStateStarting, 64999));
    assert(StartupWaitExpired(kDeviceStateStarting, 65000));
    assert(!StartupWaitExpired(kDeviceStateActivating, 14999));
    assert(StartupWaitExpired(kDeviceStateActivating, 15000));
    assert(!StartupWaitExpired(kDeviceStateUpgrading, 120000));
    assert(StartupScreen(kDeviceStateStarting, false, false, false, true) == Screen::System);
    assert(StartupScreen(kDeviceStateActivating, false, false, false, true) == Screen::System);
    assert(StartupScreen(kDeviceStateIdle, false, false, false, true) == Screen::Visual);
}
