#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusSkillTitle.h"
#include <cassert>

int main() {
    using namespace limbus_title;
    const std::string name = "闭馆-装置艺术第1号“各位四散的肉与骨将化为观众席”";
    const auto split = plan(name, 896.f);
    assert(name.substr(0, split.split) == "闭馆-装置艺术第1号“各位");
    assert(split.size == 34.f);
    assert(plan("取", 36.f).split == std::string::npos);
    assert(plan("退下……", 0).split == std::string::npos);
    assert(plan("标题\n已有换行", 900.f).split == std::string::npos);
    const std::string rich = "<color=#FFFF00>" + name + "</color>";
    assert(rich.substr(plan(rich, 896.f).split) == "四散的肉与骨将化为观众席”</color>");
    const std::string dots = "得、得快点执行指令才行……";
    assert(dots.substr(plan(dots, 468.f).split).size() > 6);
    assert(fitted(36.f, 504.f) == 32.f && fitted(36.f, 0.f) == 36.f);

    History h;
    h.remember("给我等着", 1);
    assert(h.classify("给我…", 6, true, false, 2) == History::Literal);
    assert(h.classify("…", 0, true, false, 3) == History::Literal);
    h.remember("血炎", 4);
    assert(h.classify("血...", 3, false, false, 5) == History::Restore);
    assert(h.classify("…", 0, true, true, 6) == History::Literal);
    h.remember("退下……", 7);
    assert(h.classify("退下……", 9, true, false, 8) == History::Literal);
    assert(h.classify("退...", 3, false, false, 9) == History::Restore);
    h.remember(name, 10);
    assert(h.classify("闭馆...", 6, false, false, 11) == History::Restore);
    assert(h.classify("闭…", 3, true, false, 12) == History::Restore);
    for (int i = 0; i < 6; ++i)
        assert(h.classify("...", 0, false, false, 13+i) == History::Restore);
    assert(h.classify("...", 0, false, false, 20) == History::Suppress);
    assert(h.classify("...", 0, false, false, 1000000011LL) == History::Restore);
    assert(h.classify("...", 0, false, false, 3000000000LL) == History::Literal);
}
