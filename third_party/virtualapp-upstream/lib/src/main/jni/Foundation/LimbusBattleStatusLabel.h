#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace limbus_status {
using Names = std::unordered_set<std::string>;
using Dictionary = std::unordered_map<std::string, std::string>;

inline bool control(const std::string &name, const std::string &parent) {
    return name == "[Tmpro]ContentName" && parent == "[Rect]Content";
}

inline bool hierarchy(const std::vector<std::string> &parents) {
    return parents.size() == 3 && parents[0] == "[Rect]Content" &&
           parents[1] == "[Script]Name" && parents[2] == "[Rect]Content";
}

// Never parse tags, counters alone, or a digit belonging to the name itself.
// Return the byte position of the separator. Preserve the complete suffix.
inline size_t separator(const std::string &text) {
    if (text.empty() || text.size() > 256 || text.find_first_of("<>\r\n\t") != std::string::npos)
        return std::string::npos;
    size_t i = text.size();
    while (i && text[i - 1] >= '0' && text[i - 1] <= '9') --i;
    if (!i || i == text.size() || text[i - 1] != ' ') return std::string::npos;
    while (i && text[i - 1] == ' ') --i;
    return i ? i : std::string::npos;
}

template<class IsChinese>
inline void rebuild(Names &names, const Dictionary &aliases, const Dictionary &translations,
                    IsChinese is_chinese) {
    names.clear();
    for (const auto *table : {&aliases, &translations}) {
        for (const auto &pair : *table) {
            const auto &s = pair.second;
            if (!s.empty() && s.size() <= 256 && s.find_first_of("<>\r\n\t") == std::string::npos &&
                is_chinese(s)) names.insert(s);
        }
    }
}

enum class Match { None, Chinese, Translated };

inline Match resolve(const Names &names, const Dictionary &translations,
                     const std::string &text, std::string &replacement) {
    replacement.clear();
    const size_t split = separator(text);
    if (split == std::string::npos) return Match::None;
    const auto name = text.substr(0, split);
    // A target may also be an original keyword. Never translate it twice.
    if (names.count(name)) return Match::Chinese;
    const auto mapped = translations.find(name);
    if (mapped == translations.end() || !names.count(mapped->second)) return Match::None;
    replacement = mapped->second + text.substr(split);
    return Match::Translated;
}
} // namespace limbus_status
