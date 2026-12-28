#pragma once
#include <cJSON.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace music {
struct Song {
    std::string id, title, url;
};
inline constexpr auto defaultRepo = "https://github.com/mrSAIking/aura-music";
inline constexpr std::string_view github = "https://github.com/";
inline constexpr std::string_view raw = "https://raw.githubusercontent.com/";
inline std::string fold(std::string s) {
    for (size_t i=0;i<s.size();++i) {
        unsigned char c=s[i];
        if (c >= 'A' && c <= 'Z') s[i]=char(c+32);
        // Inter includes Latin-1. Keep all other UTF-8 sequences intact.
        if (c==0xc3 && i+1<s.size()) {
            unsigned char next=s[i+1];
            if (next>=0x80 && next<=0x9e && next!=0x97) s[i+1]=char(next+32);
        }
    }
    return s;
}
inline bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}
inline std::string repository(std::string_view input) {
    if (!input.starts_with(github)) return {};
    input.remove_prefix(github.size());
    if (input.ends_with('/')) input.remove_suffix(1);
    const auto slash = input.find('/');
    if (!slash || slash > 39) return {};
    auto owner = input.substr(0, slash), name = input.substr(slash + 1);
    if (owner.front() == '-' || owner.back() == '-' || name.empty() ||
        name.size() > 100 || name == "." || name == "..") return {};
    for (char c : owner) if (!alnum(c) && c != '-') return {};
    for (char c : name) if (!alnum(c) && c != '-' && c != '_' && c != '.') return {};
    return std::string(input);
}
inline std::string migrate(std::string_view saved) {
    if (saved.starts_with(raw)) {
        saved.remove_prefix(raw.size());
        const auto branch = saved.find("/main/");
        if (branch == saved.npos || !saved.ends_with(".json")) return {};
        return repository(std::string(github) + std::string(saved.substr(0, branch)));
    }
    return repository(saved);
}
inline const char* stringField(const cJSON* j, const char* key) {
    auto* v = cJSON_GetObjectItemCaseSensitive(j, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}
inline std::string normalize(std::string name) {
    name = fold(name);
    if (name.ends_with(".mp3")) name.resize(name.size()-4);
    size_t i = 0;
    bool gap = false;
    for (unsigned char c : name) {
        if (c < 128 && !alnum(c)) { gap = i != 0; continue; }
        if (gap) name[i++] = ' ';
        name[i++] = c;
        gap = false;
    }
    name.resize(i);
    return name;
}
inline std::string songId(std::string_view path) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : path) hash = (hash ^ c) * 1099511628211ULL;
    char buf[18];
    std::snprintf(buf, sizeof(buf), "m%016llx", static_cast<unsigned long long>(hash));
    return buf;
}
inline bool catalog(const std::string& url, const cJSON* j, std::vector<Song>& out) {
    auto repo = repository(url);
    auto* tree = cJSON_GetObjectItemCaseSensitive(j, "tree");
    if (repo.empty() || !cJSON_IsArray(tree) ||
        !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j, "truncated"))) return false;
    const auto origin = std::string(raw) + repo + "/main/";
    std::vector<Song> parsed;
    size_t budget = 0;
    for (auto* e = tree->child; e; e = e->next) {
        std::string_view path = stringField(e,"path"), mode = stringField(e,"mode");
        if (path.empty() || !*stringField(e,"type")) return false;
        if (std::string_view(stringField(e,"type")) != "blob" ||
            (mode != "100644" && mode != "100755") || path.size() < 4 ||
            fold(std::string(path.substr(path.size()-4))) != ".mp3") continue;
        auto name = path.substr(path.rfind('/') + 1);
        if (name.size() <= 4 || name.size() > 259 || path.size() > 512 || parsed.size() >= 256)
            return false;
        Song song{songId(path),std::string(name.substr(0,name.size()-4)),origin};
        for (auto rest = path; !rest.empty();) {
            auto sep = rest.find('/');
            auto part = rest.substr(0, sep);
            if (part.empty() || part == "." || part == "..") return false;
            if (sep == rest.npos) break;
            rest.remove_prefix(sep+1);
        }
        constexpr char hex[] = "0123456789ABCDEF";
        for (unsigned char c : path) {
            if (c < 32 || c == 127) return false;
            if (alnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/')
                song.url += char(c);
            else {
                song.url += '%';
                song.url += hex[c >> 4];
                song.url += hex[c & 15];
            }
        }
        budget += song.url.capacity() + song.title.capacity() + song.id.capacity();
        if (song.url.size() > 1024 || budget > 65536 ||
            std::any_of(parsed.begin(),parsed.end(),[&](const Song& s){return s.id==song.id;}))
            return false;
        parsed.push_back(std::move(song));
    }
    out.swap(parsed);
    return true;
}
inline cJSON* page(const std::vector<Song>& songs, const std::string& query, int offset, int limit) {
    auto j = cJSON_CreateObject(), arr = cJSON_AddArrayToObject(j, "songs");
    auto pattern = normalize(query);
    int total = 0;
    limit = std::clamp(limit, 1, 12);
    offset = std::max(offset, 0);
    for (const auto& t : songs)
        if (normalize(t.title).find(pattern) != std::string::npos) {
            if (total >= offset && total - offset < limit) {
                auto row = cJSON_CreateObject();
                cJSON_AddStringToObject(row, "id", t.id.c_str());
                cJSON_AddStringToObject(row, "title", t.title.c_str());
                cJSON_AddItemToArray(arr, row);
            }
            ++total;
        }
    cJSON_AddNumberToObject(j, "total", total);
    if (offset < total - limit) cJSON_AddNumberToObject(j, "next_offset", offset + limit);
    return j;
}
}  // namespace music
