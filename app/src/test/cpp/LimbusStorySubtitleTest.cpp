// Standalone host regression test. Optional stdin: context key<TAB>translation.
// Query lines start with '?' and contain the complete Japanese marker line.
#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusStorySubtitle.h"
#include <cassert>
#include <iostream>

using limbus_subtitle::Index;
using limbus_subtitle::Translation;

int main() {
    const std::string prefix = "id=62\x1f" "content" "\x1f";
    const std::string source = "記憶か、経験か。";
    const std::string color = "<color=#293b95>";
    const std::string close = "</color>";
    const auto painted = [&](const std::string &s) { return color + s + close; };
    Index index;
    Translation pair;
    std::string out;
    index.add("id=62\x1f" "name" "\x1f" + source, "错误，字段。");
    assert(!index.lookup(source, &pair));
    index.add(prefix + source, "记忆，还是经验呢。");
    index.add("id=5\x1f" "content" "\x1f" + painted(source), painted("是记忆，还是经验。"));
    assert(index.lookup(source, &pair) && pair.zh.first == "记忆，" && pair.zh.second == "还是经验呢。");
    assert(index.lookup(painted(source), &pair) && pair.zh.first == painted("是记忆，"));
    assert(index.fragment("記憶か、", &out) && out == "记忆，");
    assert(index.fragment("経験か。", &out) && out == "还是经验呢。");
    assert(index.fragment(painted("経験か。"), &out) && out == painted("还是经验。"));
    assert(!index.fragment("記憶か", &out) && !index.fragment("人々の記憶か、", &out));
    assert(!index.fragment("経験か。続き", &out));
    index.add(prefix + "記憶か、夢なのか。", "是回忆，还是梦呢。");
    assert(!index.fragment("記憶か、", &out) && index.lookup(source, &pair));
    index.add(prefix + source, "记忆，还是经验呢。");
    assert(!index.fragment("記憶か、", &out));
    index.add(prefix + "初めて、知った。", "第一次才知道。");
    index.add(prefix + "空は、青い。", "天空。蓝色。");
    index.add(prefix + "早く、帰れ。", "快点，快点，回去。");
    index.add(prefix + "<ruby=よる>夜</ruby>だ、眠れ。", "夜晚，睡吧。");
    assert(index.size() == 3);
    index.clear();
    assert(!index.fragment("経験か。", &out));
    index.add(prefix + source, "回忆，抑或经历。");
    assert(index.lookup(source, &pair) && pair.zh.second == "抑或经历。");
    assert(index.fragment("記憶か、", &out) && out == "回忆，");
    index.clear();

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        if (line[0] == '?') {
            if (!index.lookup(line.substr(1), &pair)) {
                std::cout << "MISS\n";
                continue;
            }
            std::string a, b;
            index.fragment(pair.jp.first, &a);
            index.fragment(pair.jp.second, &b);
            std::cout << pair.full << '\t' << a << '\t' << b << '\n';
        } else {
            size_t tab = line.find('\t');
            assert(tab != std::string::npos);
            index.add(line.substr(0, tab), line.substr(tab + 1));
        }
    }
    std::cerr << "PASS; indexed sentences=" << index.size() << '\n';
}
