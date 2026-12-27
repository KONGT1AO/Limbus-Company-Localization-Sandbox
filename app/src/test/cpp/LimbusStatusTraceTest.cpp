#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusStatusTrace.h"
#include <cassert>

int main() {
    using namespace limbus_status_trace;
    assert(keyword("呼吸法 34") == Breath && keyword("呼吸") == Breath);
    assert(keyword("伤害强化 3") == Damage && keyword("ダメージ量増加") == Damage);
    assert(keyword("黑兽丸染 1") == Heishou && keyword("黒獣丸染") == Heishou);
    assert(keyword("全体黑兽之主 9") == Master && keyword("全ての黒獣の主") == Master);
    assert(keyword("投影度") == Other);
    assert(shape("呼吸法 34") == "呼吸法 34");
    assert(shape("呼吸法  层数 +1") == "呼吸法  层数 +1");
    assert(shape("呼吸法\n34") == "呼吸法\\n34");
    assert(shape("呼吸法 12345") == "<omitted>");
    assert(shape("呼吸法 私有内容") == "<omitted>");
    Sampling s;
    for (int i = 0; i < 6; ++i) assert(s.allow(Breath, Status, 1));
    assert(!s.allow(Breath, Status, 2));
    assert(s.allow(Damage, Status, 2));
    assert(s.allow(Breath, Status, 10000000001LL));
    assert(!s.allow(Other, Legacy, 2));
    assert(s.allow(Pass, Lookup, 2) && s.allow(Pass, Legacy, 2));
}
