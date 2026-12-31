#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace limbus_title {

// Only a shrinking sequence on the same live TMP component can override
// an indexed literal. A standalone ellipsis is itself a valid skill name.
struct History {
    std::string full;
    int64_t last_seen = 0;
    int64_t window = 0;
    unsigned restores = 0;
    size_t previous_prefix = std::string::npos;
    bool logged = false;

    void remember(const std::string &text, int64_t now) {
        if (full != text) {
            full = text;
            window = 0;
            restores = 0;
            logged = false;
        }
        last_seen = now;
        previous_prefix = std::string::npos;
    }

    enum Action { Literal, Restore, Suppress };
    Action classify(const std::string &text, size_t prefix, bool indexed, bool translated,
                    int64_t now) {
        // prefix is the byte offset of the appended marker, not the size of
        // the resulting string. "血..." and "血炎" have the same byte count.
        const int64_t second = 1000000000LL;
        if (full.empty() || text == full || prefix >= full.size() ||
            full.compare(0, prefix, text, 0, prefix) != 0) return Literal;
        const bool active = restores && now >= window && now - window < second;
        const bool shrinking = active && previous_prefix != std::string::npos &&
                               prefix <= previous_prefix;
        if (translated || (indexed && !shrinking)) return Literal;
        if (now < last_seen || now - last_seen >= second) return Literal;
        last_seen = now;
        if (!active) {
            window = now;
            restores = 0;
            logged = false;
        }
        previous_prefix = prefix;
        if (restores >= 8) return Suppress;
        ++restores;
        return Restore;
    }
};

constexpr float kLimit = 460.0f;
constexpr float kSafe = 448.0f;
constexpr float kSize = 36.0f;

struct Plan {
    size_t split = std::string::npos;
    float size = kSize;
};

inline float fitted(float size, float width) {
    return width > kSafe ? std::max(12.0f, std::floor(size * kSafe / width)) : size;
}

struct Glyph {
    size_t at;
    float advance;
    bool opening, closing, letter, space;
};

// Keep the original bytes, including TMP markup. Estimate relative advances
// for choosing a boundary, then verify the wider line with TMP after setting it.
inline Plan plan(const std::string &text, float preferred) {
    Plan result;
    if (text.empty() || text.size() > 4096 || text.find_first_of("\n\r") != std::string::npos ||
        text.find("<br") != std::string::npos || (preferred > 0 && preferred <= kLimit))
        return result;
    std::vector<Glyph> glyphs;
    float total = 0;
    const std::string opening = "“‘《（「『【〈([{";
    const std::string closing = "”’》）」』】〉，。！？、：；…,.!?;:)]}";
    for (size_t i = 0; i < text.size();) {
        const size_t start = i;
        const unsigned char c = text[i++];
        if (c == '<' && i < text.size() && static_cast<unsigned char>(text[i]) < 128) {
            const size_t end = text.find('>', i);
            if (end != std::string::npos) { i = end + 1; continue; }
        }
        while (i < text.size() && (text[i] & 0xc0) == 0x80) ++i;
        const auto s = text.substr(start, i - start);
        const bool space = c == ' ' || c == '\t';
        const bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || (c >= 0xc3 && c <= 0xc5);
        const float advance = word ? .56f : c >= 128 ? 1.f : space ? .33f : .45f;
        glyphs.push_back({start, advance, opening.find(s) != std::string::npos,
                          closing.find(s) != std::string::npos, word, space});
        total += advance;
    }
    if (glyphs.size() < 2 || (preferred <= 0 && total * kSize <= kLimit)) return result;
    float left = 0, best = 1e9f;
    for (size_t i = 1; i < glyphs.size(); ++i) {
        const Glyph &a = glyphs[i-1], &b = glyphs[i];
        left += a.advance;
        if (a.opening || b.closing || b.space) continue;
        float widest = std::max(left, total - left);
        float score = widest;
        if (a.letter && b.letter) score += 3.f;
        if (a.space || a.closing || b.opening) score -= .65f;
        if (i == 1 || i + 1 == glyphs.size()) score += 2.f;
        if (score < best) {
            best = score;
            result.split = b.at;
            result.size = fitted(kSize, widest * kSize);
        }
    }
    return result;
}

} // namespace limbus_title
