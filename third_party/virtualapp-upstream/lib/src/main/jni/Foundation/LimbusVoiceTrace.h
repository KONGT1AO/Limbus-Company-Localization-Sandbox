#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace limbus_voice {
enum class Scene { Result, Panel, Viewport, ExtractImpact, ExtractSubtitle, Uptie, None };
enum class Stage { Create, Reuse, Sync, Count };

inline Scene identify(const std::string &name, const std::string &parent) {
    // The result prefab in build 364 has a trailing space in its TMP name.
    if (parent == "[Image]Shadow" &&
        (name == "[Tmpro]Dialog " || name == "[Tmpro]Dialog")) return Scene::Result;
    if (name == "tmp_Dialog") {
        if (parent == "img_DialogPanel") return Scene::Panel;
        if (parent == "Viewport") return Scene::Viewport;
    }
    return Scene::None;
}

// Only traverse the hierarchy for the two candidate names. Other scenes
// also contain a Subtitle, and TextLayout alone is not a unique parent.
template <class ReadAncestors>
inline Scene identify(const std::string &name, const std::string &parent,
                      ReadAncestors read_ancestors) {
    if (parent != "TextLayout") return identify(name, parent);
    const bool impact = name == "[LocalizeText]ImpactPunch-line";
    if (!impact && name != "[LocalizeText]Subtitle") return Scene::None;
    const auto path = read_ancestors();
    if (path.size() < 4 || path[0] != parent || path[1] != "TextRect" ||
        path[2] != (impact ? "ImpactPunch-line" : "Subtitle")) return Scene::None;
    // The uptie panel owns the subtitle directly. Its own parent depends on
    // the UI host and is outside the prefab.
    if (!impact && path[3] == "[UIPanel]TierUpEffectUIPanel") return Scene::Uptie;
    if (path.size() != 5 || path[3] != "GetNewCardTimeline_Rank3_ver2")
        return Scene::None;
    // Same Rank3 prefab, hosted by the window replay or the live draw.
    if (path[4] != "[Mask]PersonalityAcquisition" &&
        path[4] != "GetNewCardTimelineManager") return Scene::None;
    return impact ? Scene::ExtractImpact : Scene::ExtractSubtitle;
}

inline bool common_glow(const std::string &name) {
    return name == "HigashiOme-Gothic-C-1 CommonGlow" ||
           name == "HigashiOme-Gothic-C-1 CommonGlow (Instance)" ||
           name == "HigashiOme-Gothic-C-1 CommonGlow(Clone)";
}

// Only the neutral gain is redundant with the game's speaker tint. Leave
// colored HDR effects, alpha, vertex colors and inline color tags alone.
inline bool neutral_gain(const float face[4]) {
    for (int i = 0; i < 4; ++i) if (!std::isfinite(face[i])) return false;
    const float low = std::min({face[0], face[1], face[2]});
    const float high = std::max({face[0], face[1], face[2]});
    return face[3] > 0.001f && low > 1.f && high - low <= 0.01f;
}

inline void corrected_face(const float input[4], float output[4]) {
    output[0] = output[1] = output[2] = 1.f;
    output[3] = input[3];
}

// No object tracking, frame polls or line storage. Throttle diagnostic
// readback only, independently for each control and material path.
struct TraceBudget {
    int64_t next[static_cast<int>(Scene::None)][static_cast<int>(Stage::Count)] = {};
    bool take(Scene scene, Stage stage, int64_t now) {
        if (scene == Scene::None || stage == Stage::Count) return false;
        int64_t &due = next[static_cast<int>(scene)][static_cast<int>(stage)];
        if (now < due) return false;
        due = now + 2000000000LL;
        return true;
    }
};
} // namespace limbus_voice
