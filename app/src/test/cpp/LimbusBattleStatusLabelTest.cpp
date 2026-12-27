#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusBattleStatusLabel.h"
#include <cassert>

int main() {
    using namespace limbus_status;
    assert(control("[Tmpro]ContentName", "[Rect]Content"));
    assert(!control("[Tmpro]Desc", "[Rect]Content"));
    assert(!control("[Tmpro]ContentName", "[Rect]Other"));
    assert(!control("[Text,Fixed]Typo", "TypoSlot_Buff"));
    assert(hierarchy({"[Rect]Content", "[Script]Name", "[Rect]Content"}));
    assert(!hierarchy({"[Rect]Content", "[Script]Name"}));
    assert(!hierarchy({"[Rect]Content", "[Script]Desc", "[Rect]Content"}));
    assert(!hierarchy({"[Rect]Content", "[Script]Name", "[Rect]Other"}));
    Names names;
    const Dictionary aliases{{"Breath","呼吸法"}, {"AttackDmgUp","伤害强化"}, {"A","同形"},
                             {"B","双 生"}, {"C","<b>标题</b>"}, {"D","unused"}};
    const Dictionary translations{{"呼吸","呼吸法"}, {"ダメージ量増加","伤害强化"},
                                  {"振動","震颤"}, {"同形","其他"}};
    const auto valid = [](const std::string &s){ return s != "unused"; };
    rebuild(names, aliases, translations, valid);
    std::string out;
    for (const char *n : {"0", "1", "12", "17", "34", "100", "0999"}) {
        const std::string suffix = std::string("  ") + n;
        assert(resolve(names, translations, "呼吸" + suffix, out) == Match::Translated);
        assert(out == "呼吸法" + suffix);
        const std::string already = out;
        assert(resolve(names, translations, already, out) == Match::Chinese && out.empty());
        assert(resolve(names, translations, "伤害强化" + suffix, out) == Match::Chinese);
    }
    assert(resolve(names, translations, "ダメージ量増加 2", out) == Match::Translated);
    assert(out == "伤害强化 2");
    assert(resolve(names, translations, "振動 4", out) == Match::Translated && out == "震颤 4");
    assert(resolve(names, translations, "同形 2", out) == Match::Chinese && out.empty());
    assert(resolve(names, translations, "双 生 23", out) == Match::Chinese);
    for (const char *text : {"", "呼吸法", "呼吸法12", " 12", "呼吸法 1.5", "呼吸法 1 ",
                             "呼吸法 2 3", "呼吸法 + 2", "呼吸法 17层", "呼吸法法 34",
                             "未知 34", "unused 1", "呼吸法\n12", "<b>标题</b> 2",
                             "呼吸法 层数 + 2", "12×5% 暴击率", "伤害强化 -1"})
        assert(resolve(names, translations, text, out) == Match::None && out.empty());
    rebuild(names, {{"New","新增效果"}}, {}, valid);
    assert(resolve(names, {}, "呼吸法 12", out) == Match::None);
    assert(resolve(names, {}, "新增效果 12", out) == Match::Chinese);
}
