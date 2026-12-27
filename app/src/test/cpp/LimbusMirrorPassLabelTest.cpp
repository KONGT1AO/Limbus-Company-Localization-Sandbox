#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusTextLayoutPolicy.h"
#include <cassert>

int main() {
    using limbus_text_layout::is_mirror_pass_label;
    const std::string row = "[Rect]MirrorDungeonPassExp";
    const std::string label = "[Text]Floor";
    const std::string text = "投影度";
    assert(is_mirror_pass_label(label, row, text));
    assert(is_mirror_pass_label(label, row + " (1)", text));
    assert(is_mirror_pass_label(label, row + " (12)", text));
    for (const auto &suffix : {"Limit", " (Clone)", " (a)", " ()", "(1)", " (-1)",
                               " (2) extra", " (1) (2)", " (2", " (3x)"}) {
        assert(!is_mirror_pass_label(label, row + suffix, text));
    }
    assert(!is_mirror_pass_label("[Text]Title", "[Image]WeeklyMirrorExpLimit", "每周可获得的投影度"));
    assert(!is_mirror_pass_label("[Text]Value", row, text));
    assert(!is_mirror_pass_label(label, "[Rect]Exp", text));
    for (const auto &other : {"", "×0", "投影度 0", "每周可获得的投影度", "投影度 ", "呼吸法"}) {
        assert(!is_mirror_pass_label(label, row + " (1)", other));
    }
}
