#pragma once
#include <cJSON.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>
namespace music {
struct Song {
    std::string id, title, artist, url;
    int duration = 0;
};
inline constexpr const char* raw = "https://raw.githubusercontent.com/";
inline bool pathOK(std::string_view s) {
    if (s.empty() || s.size() > 512)
        return false;
    while (!s.empty()) {
        auto end = s.find('/');
        auto part = s.substr(0, end);
        if (part.empty() || part == "." || part == "..")
            return false;
        for (size_t i = 0; i < part.size(); ++i) {
            unsigned char c = part[i];
            if (c == '%' && part.substr(i, 3) == "%20") {
                i += 2;
                continue;
            }
            if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~'))
                return false;
        }
        if (end == s.npos)
            return true;
        s.remove_prefix(end + 1);
    }
    return false;
}
inline std::string root(const std::string& url) {
    if (!url.starts_with(raw))
        return {};
    std::string_view s(url);
    s.remove_prefix(std::char_traits<char>::length(raw));
    if (!pathOK(s))
        return {};
    size_t pos = 0;
    for (int i = 0; i < 3; i++) {
        pos = s.find('/', pos);
        if (pos == s.npos)
            return {};
        pos++;
    }
    return std::string(raw) + std::string(s.substr(0, pos));
}
inline const char* stringField(const cJSON* j, const char* key) {
    auto* v = cJSON_GetObjectItemCaseSensitive(j, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}
inline bool clean(const std::string& v, size_t max) {
    return !v.empty() && v.size() <= max &&
           std::none_of(v.begin(), v.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
inline bool catalog(const std::string& url, const cJSON* j, std::vector<Song>& out) {
    auto origin = root(url);
    auto* songs = cJSON_GetObjectItemCaseSensitive(j, "songs");
    if (origin.empty() ||
        cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(j, "version")) != 1 ||
        !cJSON_IsArray(songs) || cJSON_GetArraySize(songs) > 256)
        return false;
    std::vector<Song> parsed;
    for (auto* s = songs->child; s; s = s->next) {
        Song t{stringField(s, "id"), stringField(s, "title"), stringField(s, "artist"),
               stringField(s, "file")};
        if (!clean(t.id, 64) || !clean(t.title, 128) || !clean(t.artist, 96) ||
            !t.url.ends_with(".mp3"))
            return false;
        // GitHub manifests may contain literal filename spaces or existing %20.
        // Encode only ASCII spaces, then apply the same path and origin checks.
        if (t.url.find(' ') != std::string::npos) {
            const size_t limit = 512 + std::string_view(raw).size();
            if (t.url.size() > limit)
                return false;
            const size_t bytes = t.url.size() + 2 * std::count(t.url.begin(), t.url.end(), ' ');
            if (bytes > limit)
                return false;
            t.url.reserve(bytes);
            for (size_t pos = 0; (pos = t.url.find(' ', pos)) != std::string::npos; pos += 3)
                t.url.replace(pos, 1, "%20");
        }
        if (!t.url.starts_with(raw)) {
            if (!pathOK(t.url))
                return false;
            t.url = url.substr(0, url.rfind('/') + 1) + t.url;
        }
        if (root(t.url) != origin ||
            std::any_of(parsed.begin(), parsed.end(), [&](auto& old) { return old.id == t.id; }))
            return false;
        if (auto* n = cJSON_GetObjectItemCaseSensitive(s, "duration_seconds")) {
            double v = cJSON_GetNumberValue(n);
            if (!std::isfinite(v) || v < 0 || v > 86400 || std::floor(v) != v)
                return false;
            t.duration = int(v);
        }
        parsed.push_back(std::move(t));
    }
    out.swap(parsed);
    return true;
}
inline std::string fold(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return s;
}
// Exact filename fallback for spoken names that differ from display metadata.
// The input URL is already validated. No per-song alias allocation.
inline bool matchesStem(const Song& s, std::string_view folded) {
    std::string_view name(s.url);
    if (folded.empty() || !name.ends_with(".mp3"))
        return false;
    name.remove_prefix(name.rfind('/') + 1);
    name.remove_suffix(4);
    for (char c : folded) {
        if (name.empty())
            return false;
        if (c == ' ' && name.starts_with("%20")) {
            name.remove_prefix(3);
        } else if (c == std::tolower(static_cast<unsigned char>(name.front()))) {
            name.remove_prefix(1);
        } else {
            return false;
        }
    }
    return name.empty();
}
inline bool matches(const Song& s, const std::string& folded) {
    return fold(s.title).find(folded) != std::string::npos ||
           fold(s.artist).find(folded) != std::string::npos || matchesStem(s, folded);
}
inline cJSON* page(const std::vector<Song>& songs, const std::string& query, int offset,
                   int limit, bool titles_only = false) {
    auto j = cJSON_CreateObject(), arr = cJSON_AddArrayToObject(j, "songs");
    auto pattern = fold(query);
    int total = 0;
    limit = std::clamp(limit, 1, 12);
    offset = std::max(offset, 0);
    for (auto& t : songs)
        if (matches(t, pattern)) {
            if (total >= offset && total - offset < limit) {
                auto row = cJSON_CreateObject();
                cJSON_AddStringToObject(row, "id", t.id.c_str());
                cJSON_AddStringToObject(row, "title", t.title.c_str());
                if (!titles_only) {
                    cJSON_AddStringToObject(row, "artist", t.artist.c_str());
                    cJSON_AddNumberToObject(row, "duration", t.duration);
                }
                cJSON_AddItemToArray(arr, row);
            }
            ++total;
        }
    cJSON_AddNumberToObject(j, "total", total);
    if (offset < total - limit)
        cJSON_AddNumberToObject(j, "next_offset", offset + limit);
    return j;
}
inline int frameBytes(const uint8_t* h) {
    if (h[0] != 255 || (h[1] & 0xe0) != 0xe0 || (h[1] & 6) != 2)
        return 0;
    int ver = (h[1] >> 3) & 3, br = h[2] >> 4, sr = (h[2] >> 2) & 3;
    if (ver == 1 || !br || br == 15 || sr == 3)
        return 0;
    constexpr int rates[] = {44100, 48000, 32000};
    constexpr int high[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    constexpr int low[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    int hz = rates[sr] / (ver == 3 ? 1 : ver == 2 ? 2 : 4);
    return (ver == 3 ? 144000 * high[br] : 72000 * low[br]) / hz + ((h[2] >> 1) & 1);
}
}  // namespace music
