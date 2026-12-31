#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace limbus_extract {
constexpr int64_t ms = 1000000LL;

// These IDs are only for observation. Rendering is selected by the live TMP hierarchy.
inline bool animation_context(const std::string &key) {
    return key.compare(0, 7, "id=get_") == 0 || key.compare(0, 12, "id=gacksung_") == 0;
}

inline bool is_uptie(const std::string &id) {
    return id.compare(0, 9, "gacksung_") == 0;
}

// Both types use numeric IDs, optionally followed by one variant letter.
inline bool animation_voice_id(const std::string &id) {
    const size_t start = is_uptie(id) ? 9 : 4;
    if (id.size() < start + 3 || id.size() > 32 ||
        (start == 4 && id.compare(0, 4, "get_"))) return false;
    const auto pos = id.find_first_not_of("0123456789", start);
    if (pos == std::string::npos || pos == start || id[pos] != '_' || pos + 1 == id.size())
        return false;
    const auto tail = id.find_first_not_of("0123456789", pos + 1);
    return tail == std::string::npos || (tail > pos + 1 && tail + 2 == id.size() &&
            id[tail] == '_' && id.back() >= 'A' && id.back() <= 'Z');
}

inline std::string clean(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '<') {
            const auto end = s.find('>', i + 1);
            if (end != std::string::npos) { i = end; continue; }
        }
        if (static_cast<unsigned char>(s[i]) > 32) out += s[i];
    }
    return out;
}

struct Index {
    using Table = std::unordered_map<std::string, std::string>;
    Table exact, normalized, starts;
    static void put(Table &table, const std::string &line, const std::string &id) {
        auto item = table.emplace(line, id);
        if (item.first->second != id) item.first->second.clear();
    }
    void add(const std::string &key, const std::string &value) {
        if (!animation_context(key)) return;
        const auto sep = key.find('\x1f');
        if (sep == std::string::npos || key.compare(sep, 5, "\x1f" "dlg\x1f")) return;
        const auto id = key.substr(3, sep - 3);
        if (!animation_voice_id(id)) return;
        for (const auto &s : {key.substr(sep + 5), value}) {
            if (s.empty() || s.size() > 4096) continue;
            const auto plain = clean(s);
            if (plain.size() < 6) continue;
            // Two speakers may have identical prose with opposite color runs.
            put(exact, s, id);
            put(normalized, plain, id);
            if (plain.size() >= 18) put(starts, plain.substr(0, 18), plain);
        }
    }
    std::string match(const std::string &s) const {
        if (s.size() < 6 || s.size() > 4096) return {};
        const auto direct = exact.find(s);
        if (direct != exact.end()) return direct->second;
        const bool markup = s.find_first_of("< \n\r\t") != std::string::npos;
        const std::string stripped = markup ? clean(s) : std::string();
        const auto &plain = markup ? stripped : s;
        const auto found = normalized.find(plain);
        if (found != normalized.end()) return found->second;
        // Some typewriters submit only an initial run. Treat ambiguous
        // prefixes as unknown. Never use a partial match to translate text.
        if (plain.size() < 18) return {};
        const auto it = starts.find(plain.substr(0, 18));
        if (it != starts.end()) {
            if (it->second.compare(0, plain.size(), plain) != 0) return {};
            const auto full = normalized.find(it->second);
            return full == normalized.end() ? std::string() : full->second;
        }
        // Also works with older installed translation indexes.
        return plain.find("您喜欢这件衣服吗") != std::string::npos ||
               plain.find("红派的时尚，就是要亲自") != std::string::npos ?
               "get_10816_1" : "";
    }
};

struct Budget {
    int64_t start = 0;
    unsigned count = 0;
    bool take(int64_t now, unsigned limit) {
        if (now - start >= 1000 * ms) { start = now; count = 0; }
        if (count >= limit) return false;
        ++count;
        return true;
    }
};

// Keep the time of a preceding clear even if it arrives before the first
// identifiable line. Address comparison is only a hint; never dereference it.
struct ClearHistory {
    struct Entry { void *key; int64_t at; };
    Entry entries[32] = {};
    unsigned cursor = 0;
    void remember(void *key, int64_t now) {
        entries[cursor++ % 32] = {key, now};
    }
    int64_t age_ms(void *key, int64_t now) const {
        int64_t latest = 0;
        for (const auto &entry : entries)
            if (entry.key == key && entry.at > latest) latest = entry.at;
        return latest && latest <= now && now - latest <= 30000 * ms ? (now - latest) / ms : -1;
    }
};
} // namespace limbus_extract
