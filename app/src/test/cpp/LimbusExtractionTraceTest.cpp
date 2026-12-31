#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusExtractionTrace.h"
#include <cassert>

int main() {
    using namespace limbus_extract;
    Index index;
    const std::string sep = "\x1f" "dlg\x1f";
    index.add("id=get_10816_1" + sep + "お召し物はいかがですか", "您喜欢这件衣服吗？呵呵。");
    index.add("id=get_11016_1" + sep + "別の人格の台詞", "这是另一个人格的台词");
    index.add("id=lobby_night_10816_1" + sep + "夜の対話", "不同的晚间问候");
    index.add("id=get_10816_2\x1f" "desc\x1f" "入手", "获得人格");
    assert(index.match("お召し物はいかがですか") == "get_10816_1");
    assert(index.match("<color=#ffaacc>您喜欢这件衣服吗？\n呵呵。</color>") == "get_10816_1");
    assert(index.match("这是另一个人") == "get_11016_1");
    assert(index.match("不同的晚间问候").empty() && index.match("获得人格").empty());
    index.add("id=get_11016_2" + sep + "別の人格の台詞", "这是另一个人格的别句");
    assert(index.match("这是另一个人").empty() && index.match("別の人格の台詞").empty());
    assert(index.match("这是另一个人格的别句") == "get_11016_2");
    assert(index.match("").empty() && index.match(std::string(5000,'x')).empty());
    assert(Index().match("您喜欢这件衣服吗？呵呵。") == "get_10816_1");
    for (auto s : {"get_a_1","get__2","get_1_","get_1_1\n","get_1_2_3","get_1_1@user"})
        assert(!animation_voice_id(s));

    assert(animation_voice_id("get_10710_1_A"));
    assert(!animation_voice_id("get_10710_1_AA") && !animation_voice_id("get_10710__A"));
    assert(animation_voice_id("gacksung_10817_1") && animation_voice_id("gacksung_10817_1_A"));
    assert(is_uptie("gacksung_10817_1") && !is_uptie("get_10817_1"));
    for (auto s : {"gacksung_1", "gacksung__1", "gacksung_1_a", "gacksung_1_1_x",
                   "gacksung_1_1_extra", "gacksung_1_1\n", "get_gacksung_1_1", "gacksung_1_2@"})
        assert(!animation_voice_id(s));
    index.add("id=gacksung_10817_1" + sep + "同期時のせりふ", "您倒是把我最讨厌的三样全占齐了呢");
    index.add("id=gacksung_10817_1\x1f" "desc\x1f" "同期", "同步进行");
    assert(index.match("同期時のせりふ") == "gacksung_10817_1");
    assert(index.match("您倒是把我最讨厌的三样全占齐了呢") == "gacksung_10817_1");
    assert(index.match("<b>您倒是把我最</b>") == "gacksung_10817_1");
    assert(index.match("同步进行").empty());
    index.add("id=get_10817_1" + sep + "入手時のせりふ", "您倒是把我最喜欢的东西带来了");
    assert(index.match("您倒是把我最").empty());
    assert(index.match("您倒是把我最喜欢的东西带来了") == "get_10817_1");
    const std::string a = "<color=#ffef23>同一段对话</color>不同说话人";
    const std::string b = "同一段对话<color=#8b9c15>不同说话人</color>";
    index.add("id=get_10316_1" + sep + "一人目", a);
    index.add("id=get_11017_1" + sep + "二人目", b);
    assert(index.match(a) == "get_10316_1" && index.match(b) == "get_11017_1");
    assert(index.match(clean(a)).empty() && index.match("同一段对话不").empty());
    index.add("id=get_10502_1" + sep + "火の声", "若您需要火焰，我会为您点燃。");
    assert(index.match("若您需要火焰。").empty());
    assert(index.match("若您需要火焰，我会") == "get_10502_1");

    Budget budget;
    assert(budget.take(0, 2) && budget.take(10 * ms, 2));
    assert(!budget.take(999 * ms, 2) && budget.take(1000 * ms, 2));
    ClearHistory history;
    int first_control, second_control;
    history.remember(&first_control, 51 * ms);
    history.remember(&second_control, 52 * ms);
    history.remember(&first_control, 55 * ms);
    assert(history.age_ms(&first_control, 200 * ms) == 145);
    assert(history.age_ms(&second_control, 200 * ms) == 148);
    assert(history.age_ms(&first_control, 31000 * ms) == -1);
    for (int i=0;i<32;++i) history.remember(&second_control, (60+i) * ms);
    assert(history.age_ms(&first_control, 200 * ms) == -1);
}
