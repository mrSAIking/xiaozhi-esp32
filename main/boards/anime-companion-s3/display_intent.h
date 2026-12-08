#pragma once
#include <array>
#include <charconv>
#include <cstdint>
#include <span>
#include <string_view>
namespace voice {
enum class DisplayAction : uint8_t { None, Timer, Saver };
struct DisplayIntent {
    DisplayAction action = DisplayAction::None;
    int seconds = 0;
};

inline int DurationNumber(std::span<const std::string_view>& words) {
    if (words.empty()) return 0;
    const auto word = words.front();
    int digits = 0;
    const auto parse = std::from_chars(word.data(), word.data() + word.size(), digits);
    if (parse.ec == std::errc{} && parse.ptr == word.data() + word.size() && digits > 0 && digits <= 3600) {
        words = words.subspan(1);
        return digits;
    }
    constexpr std::string_view small[]{"", "one", "two", "three", "four", "five", "six", "seven", "eight",
        "nine", "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
    for (int i = 1; i < 20; ++i) {
        if (word == small[i]) {
            words = words.subspan(1);
            return i;
        }
    }
    constexpr std::string_view tens[]{"twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
    for (int i = 0; i < 8; ++i) {
        if (word != tens[i]) continue;
        int value = 20 + i * 10;
        words = words.subspan(1);
        for (int digit = 1; !words.empty() && digit < 10; ++digit) {
            if (words.front() == small[digit]) {
                value += digit;
                words = words.subspan(1);
                break;
            }
        }
        return value;
    }
    return 0;
}

inline DisplayIntent MatchDisplayIntent(std::string_view text) {
    char normalized[112];
    if (text.size() >= sizeof(normalized)) return {};
    while (!text.empty() && (text.back() == ' ' || text.back() == '.' || text.back() == '!' || text.back() == '?'))
        text.remove_suffix(1);
    const auto alpha_num = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (alpha_num(c)) normalized[i] = (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
        else if (c == ' ' || c == '\t' || (c == ',' && i + 1 < text.size() && text[i+1] == ' ') ||
                 (c == '-' && i > 0 && i + 1 < text.size() && alpha_num(text[i-1]) && alpha_num(text[i+1])))
            normalized[i] = ' ';
        else return {};
    }
    std::array<std::string_view, 15> tokens{};
    size_t count = 0;
    std::string_view input(normalized, text.size());
    while (!input.empty()) {
        if (input.front() == ' ') { input.remove_prefix(1); continue; }
        if (count == tokens.size()) return {};
        tokens[count++] = input.substr(0, input.find(' '));
        input.remove_prefix(tokens[count-1].size());
    }
    std::span<const std::string_view> words(tokens.data(), count);
    const auto take = [&](std::string_view value) {
        if (words.empty() || words.front() != value) return false;
        words = words.subspan(1);
        return true;
    };
    take("please");
    if (!words.empty() && words.back() == "please") words = words.first(words.size() - 1);
    if (take("show") || take("open") || (take("switch") && take("to")) || (take("turn") && take("on"))) {
        take("the");
        if ((take("screensaver") || (take("screen") && take("saver"))) && words.empty())
            return {DisplayAction::Saver};
        return {};
    }
    if (!take("set") && !take("start")) return {};
    if (!take("a")) take("the");
    if (take("timer")) {
        if (!take("for")) return {};
    } else {
        if (words.empty() || words.back() != "timer") return {};
        words = words.first(words.size() - 1);
    }
    int seconds = 0;
    do {
        const auto number = DurationNumber(words);
        if (!number) return {};
        if (take("second") || take("seconds")) seconds += number;
        else if (take("minute") || take("minutes")) seconds += number * 60;
        else if (take("hour") || take("hours")) seconds += number * 3600;
        else return {};
        if (seconds > 3600) return {};
        if (words.empty()) return {DisplayAction::Timer, seconds};
    } while (take("and"));
    return {};
}

}  // namespace voice
