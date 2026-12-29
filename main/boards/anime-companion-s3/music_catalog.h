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
struct Source {
    std::string repo, ref, folder;
};
inline std::string encodePath(std::string_view path, bool slashes=true) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : path) {
        if (alnum(c) || c=='-' || c=='_' || c=='.' || c=='~' || (slashes && c=='/'))
            result+=char(c);
        else {
            result+='%';
            result+=hex[c>>4];
            result+=hex[c&15];
        }
    }
    return result;
}
inline bool safePath(std::string_view path) {
    if (path.empty() || path.back()=='/') return false;
    for (unsigned char c:path) if (c<32 || c==127 || c=='\\') return false;
    for (;;) {
        auto i=path.find('/');
        auto part=path.substr(0,i);
        if (part.empty() || part=="." || part=="..") return false;
        if (i==path.npos) return true;
        path.remove_prefix(i+1);
    }
}
inline bool decodePath(std::string_view input, std::string& out) {
    auto digit=[](char c)->int {
        if (c>='0' && c<='9') return c-'0';
        if (c>='a' && c<='f') return c-'a'+10;
        if (c>='A' && c<='F') return c-'A'+10;
        return -1;
    };
    out.clear();
    for (size_t i=0;i<input.size();++i) {
        if (input[i]!='%') { out+=input[i]; continue; }
        if (i+2>=input.size()) return false;
        int a=digit(input[i+1]), b=digit(input[i+2]);
        if (a<0 || b<0) return false;
        out+=char(a*16+b);
        i+=2;
    }
    return safePath(out);
}
// GitHub's HEAD follows the default branch without an extra API call.
// In /tree/<ref>/<folder>, encode slashes inside a branch name as %2F.
inline std::string repository(std::string_view input, Source* result=nullptr) {
    if (!input.starts_with(github) || input.size()>550 || input.find_first_of("?#")!=input.npos)
        return {};
    input.remove_prefix(github.size());
    if (input.ends_with('/')) input.remove_suffix(1);
    const auto slash=input.find('/');
    if (!slash || slash>39) return {};
    const auto end=input.find('/',slash+1);
    auto owner=input.substr(0,slash), name=input.substr(slash+1,end-slash-1);
    if (owner.front()=='-' || owner.back()=='-' || name.empty() ||
        name.size()>100 || name=="." || name=="..") return {};
    for (char c:owner) if (!alnum(c) && c!='-') return {};
    for (char c:name) if (!alnum(c) && c!='-' && c!='_' && c!='.') return {};
    Source src{std::string(input.substr(0,end)),"HEAD",{}};
    if (end!=input.npos) {
        auto rest=input.substr(end);
        if (!rest.starts_with("/tree/")) return {};
        rest.remove_prefix(6);
        auto split=rest.find('/');
        if (!decodePath(rest.substr(0,split),src.ref) || src.ref.size()>200 ||
            src.ref.find_first_of(" ~^:?*[")!=src.ref.npos ||
            src.ref.find("..")!=src.ref.npos || src.ref.find("@{")!=src.ref.npos) return {};
        if (split!=rest.npos) {
            if (!decodePath(rest.substr(split+1),src.folder)) return {};
            src.folder+='/';
        }
    }
    if (result) *result=std::move(src);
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
    Source src;
    auto repo = repository(url,&src);
    auto* tree = cJSON_GetObjectItemCaseSensitive(j, "tree");
    if (repo.empty() || !cJSON_IsArray(tree) ||
        !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(j, "truncated"))) return false;
    const auto origin = std::string(raw) + src.repo + "/" + encodePath(src.ref) + "/";
    std::vector<Song> parsed;
    size_t budget = 0;
    for (auto* e = tree->child; e; e = e->next) {
        std::string_view path = stringField(e,"path"), mode = stringField(e,"mode");
        std::string_view type = stringField(e,"type");
        if (!safePath(path)) return false;
        if ((type=="tree" && mode=="040000") || (type=="commit" && mode=="160000") ||
            (type=="blob" && mode=="120000")) continue;
        if (type!="blob" || (mode!="100644" && mode!="100755")) return false;
        if (!path.starts_with(src.folder) || path.size()<4 ||
            fold(std::string(path.substr(path.size()-4))) != ".mp3") continue;
        auto name = path.substr(path.rfind('/') + 1);
        if (name.size() <= 4 || name.size() > 259 || path.size() > 512 || parsed.size() >= 256)
            return false;
        Song song{songId(path),std::string(name.substr(0,name.size()-4)),origin};
        song.url+=encodePath(path);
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
    auto j = cJSON_CreateObject();
    if (!j) return nullptr;
    auto arr = cJSON_AddArrayToObject(j, "songs");
    if (!arr) { cJSON_Delete(j); return nullptr; }
    auto pattern = normalize(query);
    int total = 0;
    limit = std::clamp(limit, 1, 12);
    offset = std::max(offset, 0);
    for (const auto& t : songs)
        if (normalize(t.title).find(pattern) != std::string::npos) {
            if (total >= offset && total - offset < limit) {
                auto row = cJSON_CreateObject();
                if (!row || !cJSON_AddStringToObject(row,"id",t.id.c_str()) ||
                    !cJSON_AddStringToObject(row,"title",t.title.c_str()) ||
                    !cJSON_AddItemToArray(arr,row)) {
                    cJSON_Delete(row);
                    cJSON_Delete(j);
                    return nullptr;
                }
            }
            ++total;
        }
    cJSON_AddNumberToObject(j, "total", total);
    if (offset < total - limit) cJSON_AddNumberToObject(j, "next_offset", offset + limit);
    return j;
}
}  // namespace music
