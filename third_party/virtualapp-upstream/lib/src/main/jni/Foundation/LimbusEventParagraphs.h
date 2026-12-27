#pragma once

#include <string>
#include <unordered_map>
#include <unordered_set>

namespace limbus_event {

// Event text is localized as one value, then displayed one paragraph at a time.
// Keep the resource's punctuation and markup. Do not infer partial matches.
class Paragraphs {
    using Table = std::unordered_map<std::string, std::string>;
    using Lines = std::unordered_set<std::string>;
    Lines translated_;

    static std::string trim(const std::string &text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return {};
        return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    }

    static void collect(const std::string &text, Lines &out) {
        size_t pos = 0;
        while (pos < text.size()) {
            const auto end = text.find_first_of("\r\n", pos);
            const auto line = trim(text.substr(pos, end - pos));
            if (!line.empty()) out.insert(line);
            if (end == std::string::npos) break;
            pos = end + 1;
        }
    }

public:
    void clear() { translated_.clear(); }
    size_t size() const { return translated_.size(); }

    template<class IsChinese>
    void rebuild(const Table &context, const Table &exact, const Table &fallback,
                 IsChinese is_chinese) {
        clear();
        Lines originals, candidates;
        const std::string field = "eventDesc\x1f";
        for (const auto &item : context) {
            const auto sep = item.first.find('\x1f');
            if (sep == std::string::npos || sep == 0 ||
                item.first.compare(sep + 1, field.size(), field) != 0) continue;
            const auto original = item.first.substr(sep + 1 + field.size());
            if (original.empty()) continue;
            collect(original, originals);
            collect(item.second, candidates);
        }
        for (const auto &line : candidates) {
            if (!originals.count(line) && !exact.count(line) && !fallback.count(line) &&
                is_chinese(line)) translated_.insert(line);
        }
    }

    bool matches(const std::string &component, const std::string &parent,
                 const std::string &text) const {
        return component == "[Text]Scenario" && parent == "Viewport" &&
               !text.empty() && !translated_.empty() && translated_.count(trim(text)) != 0;
    }
};

} // namespace limbus_event
