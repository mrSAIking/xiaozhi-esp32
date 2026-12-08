#pragma once

#include <iterator>
#include "aura_orb.h"
#include "companion_index.h"
#include "device_state.h"

namespace avatar {

struct CharacterRequest {
    orb::Visual visual = orb::Visual::Aura;
    bool half = false;
    bool white = false;
};

constexpr int kAuraFull = 2;
constexpr int kAuronFull = 4;
constexpr int kNoCharacter = -1;

constexpr int ResolveCharacterMode(CharacterRequest request) {
    switch (request.visual) {
        case orb::Visual::Orb: return kNoCharacter;
        case orb::Visual::Auron: return kAuronFull + request.half;
        default: return kAuraFull + request.half;
    }
}

struct CharacterSlice {
    const CharacterBank* bank = nullptr;
    size_t offset = 0;
    size_t bytes = 0;
};

constexpr CharacterSlice CharacterPixels(int selected, bool white) {
    if (selected < kAuraFull || size_t(selected) >= std::size(modes))
        return {};
    const int bank_index = (selected - kAuraFull) / 2;
    const int half = kAuraFull + 2 * bank_index + 1;
    if (size_t(bank_index) >= std::size(banks) || size_t(half) >= std::size(modes))
        return {};
    const auto& bank = banks[bank_index];
    const int start = modes[selected].base;
    const int end = selected == half ? bank.stride : modes[half].base;
    if (start < 0 || start % 2 || end % 2 || end > bank.stride || end <= start ||
        end - start < 320 * 480 * 2)
        return {};
    return {&bank, size_t(start) + (white ? size_t(bank.stride) : 0), size_t(end - start)};
}

template<class Load>
bool TryCharacter(CharacterRequest request, Load load) {
    const int selected = ResolveCharacterMode(request);
    if (selected == kNoCharacter)
        return false;
    return load(selected, request.white) ||
           (request.visual == orb::Visual::Auron && load(kAuraFull + request.half, request.white));
}

enum class Screen { Boot, System, Visual };

constexpr bool AllowsPreview(DeviceState state) {
    return state == kDeviceStateStarting || state == kDeviceStateWifiConfiguring ||
           state == kDeviceStateActivating;
}

constexpr bool StartupWaitExpired(DeviceState state, int64_t elapsed_ms) {
    // Allow the normal 60 s Wi-Fi connection window to reach setup first.
    return (state == kDeviceStateStarting && elapsed_ms >= 65000) ||
           (state == kDeviceStateActivating && elapsed_ms >= 15000);
}

constexpr Screen StartupScreen(DeviceState state, bool preview, bool recovery, bool activation,
                               bool wait_expired = false) {
    if (recovery || activation)
        return Screen::System;
    if (preview || state == kDeviceStateIdle || state == kDeviceStateConnecting ||
        state == kDeviceStateListening || state == kDeviceStateSpeaking ||
        state == kDeviceStateNotifying)
        return Screen::Visual;
    if (state == kDeviceStateStarting || state == kDeviceStateActivating)
        return wait_expired ? Screen::System : Screen::Boot;
    return Screen::System;
}

}  // namespace avatar
