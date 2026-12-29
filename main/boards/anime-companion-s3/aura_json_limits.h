#pragma once
#include <string_view>

namespace aura {
// Bound recursive cJSON stack use for untrusted settings and tree replies.
// cJSON still validates syntax, string escapes and the final document boundary.
inline bool BoundedJson(std::string_view text) {
    int depth=0;
    bool quoted=false, escape=false;
    for (char ch:text) {
        if (!ch) return false;
        if (escape) { escape=false; continue; }
        if (quoted && ch=='\\') { escape=true; continue; }
        if (ch=='"') { quoted=!quoted; continue; }
        if (quoted) continue;
        if ((ch=='{' || ch=='[') && ++depth>12) return false;
        if ((ch=='}' || ch==']') && --depth<0) return false;
    }
    return !quoted && !depth && text.find("\\u0000")==text.npos;
}
} // namespace aura
