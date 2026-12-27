// Standalone host regression for the event paragraph index.
#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusEventParagraphs.h"
#include <cassert>

int main() {
    limbus_event::Paragraphs index;
    const auto allowed = [](const std::string &s) { return s != "……"; };
    const std::string key = "id=817302\x1f" "eventDesc\x1f";
    const std::string first = "“究竟……是怎么回事……”";
    const std::string eighth = "“我只是，希望所有的希斯克利夫都能幸福而已。”";
    const std::string tagged = "<color=#abc>原有格式</color>";
    const auto matches = [&](const std::string &s) {
        return index.matches("[Text]Scenario", "Viewport", s);
    };
    assert(!matches(first));
    index.rebuild({
        {key + "「一体…どうなってるの…。」\n\n共有", first + "\r\n\r\n " + eighth + "\n" + tagged},
        {"id=101\x1f" "eventDesc\x1f" "本文", "共有\n……\n冲突\n回退\n" + first},
        {"id=102\x1f" "prevDesc\x1f" "序", "其他字段"},
        {"id=103\x1f" "name\x1f" "eventDesc\x1f" "名", "其他名称"}
    }, {{"冲突", "正文"}}, {{"回退", "另一个意思"}}, allowed);
    assert(index.size() == 3);
    assert(matches(first) && matches(eighth) && matches(tagged));
    assert(matches("\r\n" + first + " \t"));
    assert(!matches("") && !matches("“我只是，希望") && !matches(first + "1"));
    assert(!matches(first + "\n" + eighth) && !matches("原有格式"));
    assert(!matches("共有") && !matches("……") && !matches("冲突") && !matches("回退"));
    assert(!index.matches("[Text]Scenario", "Other", first));
    assert(!index.matches("[Text]Label", "Viewport", first));
    index.rebuild({{key + "原文", "下一版"}}, {}, {}, allowed);
    assert(index.size() == 1 && matches("下一版") && !matches(first));
    index.clear();
    assert(!matches("下一版"));
}
