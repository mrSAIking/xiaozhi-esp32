#pragma once
#include <atomic>
#include <cstdint>
#include <string_view>

namespace living {
enum class Mood : uint8_t { Neutral, Happy, Sad, Angry, Surprised, Unknown };

inline Mood Lookup(std::string_view name) {
    if (name=="neutral") return Mood::Neutral;
    if (name=="happy" || name=="laughing" || name=="funny" || name=="loving") return Mood::Happy;
    if (name=="sad" || name=="crying") return Mood::Sad;
    if (name=="angry") return Mood::Angry;
    if (name=="surprised" || name=="shocked") return Mood::Surprised;
    return Mood::Unknown;
}

// One bounded mailbox. A delayed packet cannot overwrite a newer cue or turn.
inline std::atomic<uint32_t> expression{0};
inline void Reset() {
    auto old = expression.load();
    while (!expression.compare_exchange_weak(old, (old & ~7u) + 8u)) {}
}
inline bool Apply(uint32_t ticket, Mood mood) {
    return mood < Mood::Unknown &&
        expression.compare_exchange_strong(ticket, ((ticket & ~7u) + 8u) | unsigned(mood));
}
inline Mood Current() { return Mood(expression.load() & 7u); }
} // namespace living
