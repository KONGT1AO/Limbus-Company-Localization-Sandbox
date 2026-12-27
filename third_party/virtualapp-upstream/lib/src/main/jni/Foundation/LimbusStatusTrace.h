#pragma once

#include <cstdint>
#include <string>

// Temporary host-testable diagnostics. No Unity references or rendered strings
// are stored in the sampling state.
namespace limbus_status_trace {
enum Kind { Other, Breath, Damage, Heishou, Master, Stack, Event, Pass, Weekly, Count };
enum Group { Lookup, Legacy, Status, GroupCount };

inline bool status_kind(Kind k) { return k >= Breath && k <= Stack; }

inline const char *label(Kind k) {
    static const char *const names[] = {"none", "breath", "damage", "heishou", "master",
                                       "stack", "817302", "pass", "weekly"};
    return names[k];
}


struct Word { const char *text; Kind kind; };
static const Word words[] = {
    {"呼吸法", Breath}, {"呼吸", Breath},
    {"伤害强化", Damage}, {"ダメージ量増加", Damage},
    {"黑兽丸染", Heishou}, {"黒獣丸染", Heishou},
    {"全体黑兽之主", Master}, {"全ての黒獣の主", Master}
};

inline Kind keyword(const std::string &s) {
    for (const auto &word : words)
        if (s.find(word.text) != std::string::npos) return word.kind;
    return Other;
}


// Log only known labels, short counts and separators. Never dump a tooltip,
// player text, markup attributes or arbitrary numeric identifiers.
inline std::string shape(const std::string &visible) {
    if (visible.empty() || visible.size() > 96) return "<omitted>";
    std::string out;
    for (size_t i = 0; i < visible.size();) {
        const char c = visible[i];
        if (c >= '0' && c <= '9') {
            const auto end = visible.find_first_not_of("0123456789", i);
            const auto digits = (end == std::string::npos ? visible.size() : end) - i;
            if (digits > 3) return "<omitted>";
            out.append(visible, i, digits);
            i += digits;
            continue;
        }
        if (c == '\n' || c == '\t' || c == '\r') {
            out += c == '\n' ? "\\n" : c == '\t' ? "\\t" : "\\r";
            ++i;
            continue;
        }
        const size_t start = i;
        const auto take = [&](const char *token) {
            const size_t len = std::char_traits<char>::length(token);
            if (visible.compare(i, len, token) != 0) return false;
            out += token;
            i += len;
            return true;
        };
        for (const auto &word : words) if (take(word.text)) break;
        if (i != start) continue;
        for (const char *token : {"层数", "强度", "层", "回数", "威力", " ", "　", "\xc2\xa0",
                                  "+", "-", "−", "×", "x", "/", "(", ")", "（", "）", ":", "："}) {
            if (take(token)) break;
        }
        if (i == start) return "<omitted>";
    }
    return out;
}

struct Sampling {
    struct Budget { int64_t start = 0; unsigned calls = 0; };
    Budget limits[GroupCount][Count]{};
    bool allow(Kind k, Group g, int64_t now) {
        if (k == Other) return false;
        Budget &b = limits[g][k];
        if (now - b.start >= 10000000000LL) {
            b.start = now;
            b.calls = 0;
        }
        const unsigned n = ++b.calls;
        const unsigned limit = !status_kind(k) ? 10u : (k == Stack ? 2u : 6u);
        return n <= limit || (n <= 1000 && n % 250 == 0);
    }
};
} // namespace limbus_status_trace
