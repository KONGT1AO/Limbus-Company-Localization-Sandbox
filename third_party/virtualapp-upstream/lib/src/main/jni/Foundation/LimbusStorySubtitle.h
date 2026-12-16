#pragma once

#include <string>
#include <unordered_map>

namespace limbus_subtitle {

// Marker subtitles have two timed runs. Never infer offsets from relative
// string lengths. Require exactly the same two punctuation boundaries.
struct Pair {
    std::string first, second;
};

inline bool split_pair(const std::string &text, Pair *parts, bool *comma) {
    if (text.size() < 8 || text.size() > 1024 ||
        text.compare(text.size() - 3, 3, "。") != 0 ||
        text.find_first_of("<>\r\n{}[]!?;,:") != std::string::npos) return false;
    size_t boundary = std::string::npos;
    for (size_t i = 0; i + 3 < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xc0) == 0x80) continue;
        if (text.compare(i, 3, "！") == 0 || text.compare(i, 3, "？") == 0 ||
            text.compare(i, 3, "…") == 0 || text.compare(i, 3, "；") == 0 ||
            text.compare(i, 3, "：") == 0) return false;
        bool pause = text.compare(i, 3, "、") == 0 || text.compare(i, 3, "，") == 0;
        if (!pause && text.compare(i, 3, "。") != 0) continue;
        if (boundary != std::string::npos || i == 0 || i + 6 >= text.size()) return false;
        boundary = i + 3;
        *comma = pause;
    }
    if (boundary == std::string::npos) return false;
    parts->first = text.substr(0, boundary);
    parts->second = text.substr(boundary);
    return true;
}

// Keep the actual presentation wrapper as part of the lookup key. The same
// dialogue can have a different translation in a colored flashback.
struct Line {
    std::string open, body, close;
    bool parse(const std::string &value) {
        open.clear();
        close.clear();
        if (value.empty() || value.size() > 1200) return false;
        if (value[0] != '<') {
            body = value;
        } else {
            const size_t pos = value.find('>');
            if (value.compare(0, 8, "<color=#") != 0 || (pos != 14 && pos != 16) ||
                value.size() <= pos + 9 || value.compare(value.size() - 8, 8, "</color>") != 0 ||
                value.find_first_not_of("0123456789abcdefABCDEF", 8) != pos) return false;
            open = value.substr(0, pos + 1);
            close = "</color>";
            body = value.substr(pos + 1, value.size() - pos - 9);
        }
        return body.find_first_of("<>") == std::string::npos;
    }
    std::string wrap(const std::string &part) const { return open + part + close; }
};

struct Translation {
    Pair jp, zh;
    std::string full;
};

inline bool align(const std::string &source, const std::string &target, Translation *out) {
    Line jp, zh;
    bool jp_pause = false, zh_pause = false;
    if (source == target || !jp.parse(source) || !zh.parse(target) ||
        jp.open != zh.open || jp.body == zh.body ||
        !split_pair(jp.body, &out->jp, &jp_pause) ||
        !split_pair(zh.body, &out->zh, &zh_pause) || jp_pause != zh_pause) return false;
    out->full = target;
    out->jp.first = jp.wrap(out->jp.first);
    out->jp.second = jp.wrap(out->jp.second);
    out->zh.first = jp.wrap(out->zh.first);
    out->zh.second = jp.wrap(out->zh.second);
    return true;
}

class Index {
    using Table = std::unordered_map<std::string, std::string>;
    Table lines_, fragments_;

    static void add_unique(Table &table, const std::string &src, const std::string &dst) {
        auto hit = table.emplace(src, dst);
        // Empty is a permanent ambiguity marker, independent of insertion order.
        if (!hit.second && hit.first->second != dst) hit.first->second.clear();
    }

public:
    void clear() { lines_.clear(); fragments_.clear(); }
    size_t size() const { return lines_.size(); }

    void add(const std::string &key, const std::string &target) {
        // Existing context key: id=N <US> content <US> original.
        const size_t sep = key.find('\x1f');
        if (key.compare(0, 3, "id=") != 0 || sep == std::string::npos ||
            key.compare(sep, 9, "\x1f" "content" "\x1f") != 0) return;
        std::string source = key.substr(sep + 9);
        Translation t;
        if (!align(source, target, &t)) return;
        add_unique(lines_, source, target);
        add_unique(fragments_, t.jp.first, t.zh.first);
        add_unique(fragments_, t.jp.second, t.zh.second);
    }

    bool lookup(const std::string &source, Translation *t) const {
        auto it = lines_.find(source);
        return it != lines_.end() && !it->second.empty() && align(source, it->second, t);
    }

    // Only whole, punctuated fragments in a subtitle renderer are eligible.
    bool fragment(const std::string &source, std::string *out) const {
        auto it = fragments_.find(source);
        if (it == fragments_.end() || it->second.empty() || it->second == source) return false;
        Line line;
        if (!line.parse(source)) return false;
        size_t characters = 0;
        for (unsigned char c : line.body) if ((c & 0xc0) != 0x80) ++characters;
        if (characters < 4) return false;
        *out = it->second;
        return true;
    }
};

}  // namespace limbus_subtitle
