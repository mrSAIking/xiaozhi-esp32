#pragma once
#include <array>
#include <charconv>
#include <cstdint>
#include <span>
#include <string_view>
namespace voice {
enum class DisplayAction : uint8_t { None, Timer, Saver, Calendar, Image, Home, Ask, Limit, Invalid, Show, Pause, Resume, Cancel, Unavailable };
inline bool IsScreen(DisplayAction action) {
    return action==DisplayAction::Saver || action==DisplayAction::Calendar ||
           action==DisplayAction::Image || action==DisplayAction::Home;
}
struct DisplayIntent {
    DisplayAction action = DisplayAction::None;
    int seconds = 0;
};

inline int DurationNumber(std::span<const std::string_view>& words) {
    if (words.empty()) return 0;
    const auto word = words.front();
    int digits = 0;
    const auto parse = std::from_chars(word.data(), word.data() + word.size(), digits);
    if (parse.ec == std::errc{} && parse.ptr == word.data() + word.size() && digits > 0) {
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

inline DisplayIntent MatchDisplayIntent(std::string_view text, bool answering = false) {
    char normalized[112];
    if (text.size() >= sizeof(normalized)) return {};
    while (!text.empty() && (text.back() == ' ' || text.back() == '.' || text.back() == '!' || text.back() == '?'))
        text.remove_suffix(1);
    const auto alpha_num = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (alpha_num(c)) normalized[i] = (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
        else if (c == '.' || (c == '-' && (!i || !alpha_num(text[i-1])))) normalized[i] = c;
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
    if (take("hey") && !take("kira")) return {};
    take("please");
    if (!words.empty() && words.back() == "please") words = words.first(words.size() - 1);
    if (take("can") || take("could") || take("would")) {
        if (!take("you")) return {};
        take("please");
    }
    if (take("return") || take("go")) {
        take("to");
        return take("home") && words.empty() ? DisplayIntent{DisplayAction::Home} : DisplayIntent{};
    }
    if (take("close")) {
        take("the");
        if ((take("screensaver") || (take("screen") && take("saver"))) && words.empty())
            return {DisplayAction::Home};
        return {};
    }
    DisplayAction command = DisplayAction::None;
    if (take("show") || take("open") || (take("switch") && take("to")) || (take("turn") && take("on")))
        command = DisplayAction::Show;
    else if (take("pause")) command = DisplayAction::Pause;
    else if (take("resume") || take("continue")) command = DisplayAction::Resume;
    else if (take("cancel") || take("stop")) command = DisplayAction::Cancel;
    if (command != DisplayAction::None) {
        take("me");
        if (!take("the")) take("my");
        if ((take("timer") || take("countdown")) && words.empty()) return {command};
        if (command == DisplayAction::Show) {
            if (take("calendar")) {
                take("showcase");
                if (words.empty()) return {DisplayAction::Calendar};
                return {};
            }
            if ((take("wallpaper") || (take("custom") && take("image"))) && words.empty())
                return {DisplayAction::Image};
        }
        if (command == DisplayAction::Show &&
            (take("screensaver") || (take("screen") && take("saver"))) && words.empty())
            return {DisplayAction::Saver};
        return {};
    }
    if (take("set") || take("start")) {
        if (!take("a") && !take("my")) take("the");
        if (take("timer") || take("countdown")) {
            take("for");
            if (words.empty()) return {DisplayAction::Ask};
        } else {
            if (words.empty() || (words.back() != "timer" && words.back() != "countdown")) return {};
            words = words.first(words.size() - 1);
        }
    } else if (!answering) return {};

    if (take("half")) {
        take("an");
        if (take("hour") && words.empty()) return {DisplayAction::Timer, 1800};
        return {DisplayAction::Invalid};
    }
    int seconds = 0;
    do {
        if (seconds == 3600 && !words.empty()) return {DisplayAction::Limit};
        if (words.size() >= 2 && words.front().find('.') != std::string_view::npos) {
            int whole = 0;
            const auto token = words.front();
            auto parsed = std::from_chars(token.data(), token.data()+token.size(), whole);
            if (parsed.ec == std::errc{} &&
                ((whole >= 1 && (words[1]=="hour" || words[1]=="hours")) ||
                 (whole >= 60 && (words[1]=="minute" || words[1]=="minutes"))))
                return {DisplayAction::Limit};
            return {DisplayAction::Invalid};
        }
        const int number = (take("an") || take("a")) ? 1 : DurationNumber(words);
        if (!number) return {DisplayAction::Invalid};
        int unit = 0;
        if (take("minute") || take("minutes") || take("min") || take("mins")) unit = 60;
        else if (take("hour") || take("hours") || take("hr") || take("hrs")) unit = 3600;
        else if (take("second") || take("seconds")) unit = 1;
        else if (answering && words.empty()) unit = 60;
        else return {DisplayAction::Invalid};
        if (number > (3600-seconds)/unit) return {DisplayAction::Limit};
        seconds += number*unit;
        if (words.empty()) return seconds%60 == 0 ? DisplayIntent{DisplayAction::Timer, seconds}
                                                 : DisplayIntent{DisplayAction::Invalid};
        if (take("and") && words.empty()) return {DisplayAction::Invalid};
    } while (!words.empty());
    return {DisplayAction::Invalid};
}

}  // namespace voice
