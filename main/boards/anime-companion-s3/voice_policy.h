#pragma once
#include <string>
#include <string_view>
namespace voice {
inline bool EndsConversation(std::string_view text) {
    std::string words;
    bool space = false;
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c >= 'a' && c <= 'z') {
            if (space && !words.empty()) words += ' ';
            words += static_cast<char>(c);
            space = false;
        } else if (c == ' ' || c == ',' || c == '.' || c == '!' || c == '?' || c == '\t') {
            space = true;
        } else return false;
    }
    for (auto phrase : {"okay bye", "bye aura", "goodbye", "i will talk to you later",
                        "okay bye i will talk to you later", "go to standby", "stop listening"})
        if (words == phrase) return true;
    return false;
}
constexpr bool Monitor(bool wake, bool interrupt, bool music) {
    return wake && (!music || interrupt);
}
constexpr bool Accept(int id, bool wake, bool interrupt, bool music) {
    if (id == 1) return wake && (!music || interrupt);
    return id >= 2 && id <= 4 && interrupt && music;
}
}
