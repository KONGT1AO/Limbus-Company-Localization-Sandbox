#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusVoiceTrace.h"
#include <cassert>
#include <limits>
#include <vector>

int main() {
    using namespace limbus_voice;
    assert(identify("[Tmpro]Dialog ", "[Image]Shadow") == Scene::Result);
    assert(identify("[Tmpro]Dialog", "[Image]Shadow") == Scene::Result);
    assert(identify("tmp_Dialog", "img_DialogPanel") == Scene::Panel);
    assert(identify("tmp_Dialog", "Viewport") == Scene::Viewport);
    assert(identify("SkillViewText", "[Image]Shadow") == Scene::None);
    assert(identify("[Tmpro]Dialog", "Viewport") == Scene::None);
    assert(identify("tmp_Dialog", "SkillNameField") == Scene::None);
    assert(identify("SkillNameText", "SkillNameField") == Scene::None);
    for (bool impact : {false, true}) {
        const std::string branch = impact ? "ImpactPunch-line" : "Subtitle";
        const std::string name = "[LocalizeText]" + branch;
        const std::vector<std::string> path = {"TextLayout", "TextRect", branch,
                "GetNewCardTimeline_Rank3_ver2", "[Mask]PersonalityAcquisition"};
        auto current = path;
        int reads = 0;
        auto read = [&] { ++reads; return current; };
        assert(identify("tmp_Dialog", "Viewport", read) == Scene::Viewport);
        assert(identify("[Tmpro]Dialog ", "[Image]Shadow", read) == Scene::Result);
        assert(identify(name, "Viewport", read) == Scene::None);
        assert(identify("Subtitle", "TextLayout", read) == Scene::None);
        assert(identify("SkillViewText", "[Image]Shadow", read) == Scene::None);
        assert(reads == 0);
        assert(identify(name, "TextLayout", read) ==
               (impact ? Scene::ExtractImpact : Scene::ExtractSubtitle));
        assert(reads == 1);
        current[4] = "GetNewCardTimelineManager";
        assert(identify(name, "TextLayout", read) ==
               (impact ? Scene::ExtractImpact : Scene::ExtractSubtitle));
        current[3] = "GetNewCardTimeline_Ego";
        assert(identify(name, "TextLayout", read) == Scene::None);
        current[3] = "GetNewCardTimeline_Rank3_ver2";
        current[2] = impact ? "Subtitle" : "ImpactPunch-line";
        assert(identify(name, "TextLayout", read) == Scene::None);
        current = path;
        current[4] = "GetNewCardTimelineManager(Clone)";
        assert(identify(name, "TextLayout", read) == Scene::None);
        for (size_t i = 0; i < path.size(); ++i) {
            current = path;
            current[i] = "Other";
            assert(identify(name, "TextLayout", read) == Scene::None);
        }
        current = path;
        current[2] = impact ? "Subtitle" : "ImpactPunch-line";
        assert(identify(name, "TextLayout", read) == Scene::None);
        current.clear();
        assert(identify(name, "TextLayout", read) == Scene::None);
    }
    const std::vector<std::string> uptie = {"TextLayout", "TextRect", "Subtitle",
                                           "[UIPanel]TierUpEffectUIPanel"};
    auto actual = uptie;
    auto scene = [&] {
        return identify("[LocalizeText]Subtitle", "TextLayout", [&] { return actual; });
    };
    assert(scene() == Scene::Uptie);
    actual.push_back("[Rect]Active");
    assert(scene() == Scene::Uptie);
    for (size_t i = 0; i < uptie.size(); ++i) {
        actual = uptie;
        actual[i] = "Other";
        assert(scene() == Scene::None);
    }
    actual = uptie;
    actual.pop_back();
    assert(scene() == Scene::None);
    for (auto panel : {"[UIPanel]TierUpEffectUIPanel(Clone)", "GetNewCardTimeline_Ego",
                       "[UIPopup]GacksungLevelUpCompletion", "GetNewCardTimeline_Rank3_ver2"}) {
        actual = uptie;
        actual[3] = panel;
        assert(scene() == Scene::None);
    }
    actual = uptie;
    actual[2] = "ImpactPunch-line";
    assert(identify("[LocalizeText]ImpactPunch-line", "TextLayout", [&] { return actual; }) ==
           Scene::None);
    assert(!common_glow("KOTRA_BOLD SDF Gacksung 2"));
    assert(common_glow("HigashiOme-Gothic-C-1 CommonGlow"));
    assert(common_glow("HigashiOme-Gothic-C-1 CommonGlow (Instance)"));
    assert(common_glow("HigashiOme-Gothic-C-1 CommonGlow(Clone)"));
    assert(!common_glow("HigashiOme-Gothic-C-1 Material"));
    assert(!common_glow("Corporate-Logo-Bold-ver2 SDF CommonGlow"));
    assert(!common_glow("HigashiOme-Gothic-C-1 CommonGlow Lyrics"));

    const float source[] = {1.721f, 1.721f, 1.721f, .57f};
    const float neutral[] = {1.721f, 1.720f, 1.719f, 1.f};
    const float white[] = {1.f, 1.f, 1.f, 1.f};
    const float pink[] = {1.f, .694f, .706f, 1.f};
    const float gold[] = {3.953f, 1.097f, 0.f, .57f};
    const float colored[] = {1.72f, 1.63f, 1.72f, 1.f};
    const float transparent[] = {1.721f, 1.721f, 1.721f, 0.f};
    const float bad[] = {1.721f, std::numeric_limits<float>::quiet_NaN(), 1.721f, 1.f};
    assert(neutral_gain(source) && neutral_gain(neutral));
    for (auto c : {white, pink, gold, colored, transparent, bad}) assert(!neutral_gain(c));
    float output[4] = {};
    corrected_face(source, output);
    assert(output[0] == 1.f && output[1] == 1.f && output[2] == 1.f);
    assert(output[3] == source[3] && source[0] == 1.721f && !neutral_gain(output));

    TraceBudget b;
    assert(!b.take(Scene::None, Stage::Create, 0));
    for (auto s : {Scene::Result, Scene::Panel, Scene::Viewport,
                   Scene::ExtractImpact, Scene::ExtractSubtitle, Scene::Uptie}) {
        for (auto r : {Stage::Create, Stage::Reuse, Stage::Sync}) {
            assert(b.take(s, r, 0));
            assert(!b.take(s, r, 1999999999LL));
            assert(b.take(s, r, 2000000000LL));
        }
    }
}
