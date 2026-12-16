#pragma once

#include <algorithm>
#include <cstdio>
#include <string>

namespace limbus_story_ruby {

// Advance widths (1/1000 em) from the bundled ChineseFont[Bold].ttf hmtx.
// CJK and kana use a full em. Macrons keep the advance of the base letter.
inline int width(const std::string &text, bool bold) {
    static const int regular[] = {
        281,690,654,730,722,601,590,757,743,269,571,672,565,903,753,765,639,765,644,642,646,744,690,985,682,679,629,
        562,612,571,612,583,370,613,591,242,242,549,242,876,591,600,612,612,376,528,327,591,562,818,546,562,552
    };
    static const int heavy[] = {
        237,747,662,740,722,607,587,760,747,281,584,719,565,932,762,771,648,777,657,655,667,732,747,1038,738,731,664,
        581,630,588,630,596,398,632,623,271,271,580,271,913,623,613,630,630,407,560,366,623,600,850,580,602,573
    };
    const int *adv = bold ? heavy : regular;
    int total = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = text[i];
        if ((c & 0xc0) == 0x80) continue;
        if (text.compare(i, 2, "\xc5\x8d") == 0) c = 'o';
        if (text.compare(i, 2, "\xc5\xab") == 0) c = 'u';
        if (c >= 'a' && c <= 'z') total += adv[27 + c - 'a'];
        else if (c >= 'A' && c <= 'Z') total += adv[1 + c - 'A'];
        else if (c == ' ') total += adv[0];
        else total += c < 128 ? 550 : 1000;
    }
    return total;
}

inline void space(std::string &out, int units) {
    if (!units) return;
    char tag[48];
    int magnitude = units < 0 ? -units : units;
    std::snprintf(tag, sizeof(tag), "<space=%s%d.%03dem>",
                  units < 0 ? "-" : "", magnitude / 1000, magnitude % 1000);
    out += tag;
}

inline void append_pair(std::string &out, const std::string &base,
                        const std::string &reading, bool bold) {
    const int body = width(base, bold);
    const int natural = width(reading, bold);
    // Shrink long readings moderately, then reserve enough room for both runs.
    const int percent = std::max(35, std::min(50, body * 100 / natural));
    const int top = (natural * percent + 50) / 100;
    const int span = std::max(body, top);
    const int left = (span - body) / 2;
    const int inset = (span - top) / 2;
    out += "<nobr>";
    space(out, left);
    out += base;
    space(out, inset - left - body);
    out += "<voffset=1em><size=" + std::to_string(percent) + "%>";
    out += reading;
    out += "</size></voffset>";
    space(out, span - inset - top);
    out += "</nobr>";
}

// A partial input is accepted only when it matches a known translated line.
// Never copy unread text from that line into the current typewriter frame.
inline bool expand(const std::string &text, bool bold, bool partial, std::string &out) {
    if (text.size() > 65536 || text.find('<') == std::string::npos) return false;
    std::string tags = text;
    for (char &c : tags) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    std::string result;
    size_t pos = 0;
    bool changed = false;
    while (pos < text.size()) {
        size_t start = tags.find('<', pos);
        result.append(text, pos, start - pos);
        if (start == std::string::npos) break;
        if (tags.compare(start, 6, "<ruby=") != 0) {
            if (partial && tags.size() - start < 6 &&
                tags.compare(start, std::string::npos, "<ruby=", tags.size() - start) == 0) {
                changed = true;
                break;
            }
            result += '<';
            pos = start + 1;
            continue;
        }
        const size_t end = tags.find_first_of("<>\r\n", start + 6);
        if (end == std::string::npos && partial) { changed = true; break; }
        if (end == std::string::npos || tags[end] != '>' || end == start + 6) return false;
        size_t close = tags.find_first_of("<>\r\n", end + 1);
        if (partial && (close == std::string::npos ||
            (tags.size() - close < 7 &&
             tags.compare(close, std::string::npos, "</ruby>", tags.size() - close) == 0))) {
            result.append(text, end + 1, close - end - 1);
            changed = true;
            break;
        }
        if (close == std::string::npos || close == end + 1 ||
            tags.compare(close, 7, "</ruby>") != 0) return false;
        const std::string base = text.substr(end + 1, close - end - 1);
        const std::string reading = text.substr(start + 6, end - start - 6);
        if (base.size() > 512 || reading.size() > 512 ||
            width(base, bold) == 0 || width(reading, bold) == 0) return false;
        append_pair(result, base, reading, bold);
        pos = close + 7;
        changed = true;
    }
    if (changed) out.swap(result);
    return changed;
}

}  // namespace limbus_story_ruby
