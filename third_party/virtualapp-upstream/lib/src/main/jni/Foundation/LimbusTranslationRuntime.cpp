#include "LimbusTranslationRuntime.h"
#include "LimbusTextLayoutPolicy.h"
#include "LimbusStoryRuby.h"
#include "LimbusStorySubtitle.h"
#include "LimbusEventParagraphs.h"
#include "LimbusStatusTrace.h"
#include "LimbusBattleStatusLabel.h"
#include "LimbusSkillTitle.h"
#include "LimbusVoiceTrace.h"
#include "LimbusExtractionTrace.h"
#include "LimbusTranslationProvenance.h"
#include "../Substrate/SubstrateHook.h"

#include <android/log.h>
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <list>
#include <sys/mman.h>
#include <sys/stat.h>
#include <pthread.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <time.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <unistd.h>

#define LT_TAG "LimbusTranslation"
#define LT_LOGI(...) __android_log_print(ANDROID_LOG_INFO, LT_TAG, __VA_ARGS__)
#define LT_LOGW(...) __android_log_print(ANDROID_LOG_WARN, LT_TAG, __VA_ARGS__)

#include "LimbusEgoTrace.h"

namespace {

const unsigned char kIndexMagic[] = {'L', 'Z', 'T', 'I', '1', 0};
const uint32_t kIndexSchema = 16;
const uint32_t kMaxEntries = 1000000;
const uint32_t kMaxStringBytes = 16 * 1024 * 1024;

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_font_state_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_skill_title_cache_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_tmp_typewriter_cache_lock = PTHREAD_MUTEX_INITIALIZER;
char g_active_pointer[PATH_MAX] = {};
std::unordered_map<std::string, std::string> g_index;
// Only translated ruby lines can authorize hiding a partial tag while typing.
std::vector<std::string> g_story_ruby_lines;
limbus_subtitle::Index g_subtitle_index;
// Story text can gain ruby/furigana markup after the resource lookup. This
// index drops TMP control tags while preserving visible characters, so the
// formatted runtime string can still resolve to the package translation.
std::unordered_map<std::string, std::string> g_rich_text_canonical_index;
std::unordered_map<std::string, std::string> g_terms;
// 同文异译的完整文本回退。严格索引仍优先；回退表只用于避免低票冲突直接显示日文。
std::unordered_map<std::string, std::string> g_fallback_index;
// 带稳定对象 ID 的精确映射：ID、字段名与原文组成上下文键，优先于全局字符串索引。
std::unordered_map<std::string, std::string> g_context_index;
std::unordered_set<std::string> g_mirror_theme_titles;
std::unordered_set<std::string> g_skill_titles;
limbus_event::Paragraphs g_event_paragraphs;
// 小贴士表按资源名和数字 ID 保存兼容译文，兼容游戏更新后仍被调用的旧版原文。
std::unordered_map<std::string, std::string> g_battle_hint_index;
// 关键词词典 ID 到中文显示名的自动映射，例如 HowlingCocoonAlly。
std::unordered_map<std::string, std::string> g_keyword_alias_index;
// 关键词词典的日文显示名到中文显示名映射，只用于 TMP 富文本可见文本节点。
std::unordered_map<std::string, std::string> g_keyword_name_index;
limbus_status::Names g_chinese_status_names;
// 部分人格列表会把汉化包标题中的换行压成空格或直接移除；该索引只保存由包内译文
// 推导出的原始分行，让运行时兼容不同页面，而无需硬编码任何人格名称或译文。
std::unordered_map<std::string, std::string> g_package_line_breaks;
// 仅补充已确认的窄卡片，避免把同名宽标题强制拆行。
std::unordered_map<std::string, std::string> g_card_title_line_breaks;
// 多行原文被剧本演出按 \n 拆分并拼接衔接省略号时，保存各行片段到对应中文分段的无歧义映射。
std::unordered_map<std::string, std::string> g_line_fragment_index;
struct TermTrieNode {
    std::unordered_map<unsigned char, size_t> children;
    const std::string *source = nullptr;
    const std::string *translation = nullptr;
};
std::vector<TermTrieNode> g_term_trie;
std::vector<TermTrieNode> g_keyword_name_trie;
bool g_configured = false;
bool g_resolver_reported = false;
bool g_probe_started = false;
bool g_hook_installed = false;
bool g_font_attempted = false;
void *g_tmp_font_asset = nullptr;
void *g_tmp_regular_font_asset = nullptr;
void *g_ui_font = nullptr;
// Unity managed wrappers can outlive all scene-local component references. Keep
// the injected font assets pinned so their raw IL2CPP pointers never dangle
// after battle UI teardown and a later GC.
uintptr_t g_tmp_font_handle = 0;
uintptr_t g_tmp_regular_font_handle = 0;
uintptr_t g_ui_font_handle = 0;
std::unordered_map<void *, uintptr_t> g_styled_chinese_materials;
std::unordered_set<void *> g_pending_tmp_rebuilds;
struct MaterialVisualStyle {
    float face_dilate = 0.0f;
    float outline_width = 0.0f;
    float outline_softness = 0.0f;
    float underlay_offset_x = 0.0f;
    float underlay_offset_y = 0.0f;
    float underlay_dilate = 0.0f;
    float underlay_softness = 0.0f;
    float gradient_scale = 0.0f;
    float scale_ratio_a = 0.0f;
    float scale_ratio_b = 0.0f;
    float scale_ratio_c = 0.0f;
    float texture_width = 0.0f;
    float texture_height = 0.0f;
    float face_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float outline_color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float underlay_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool has_face_dilate = false;
    bool has_outline_width = false;
    bool has_outline_softness = false;
    bool has_underlay_offset_x = false;
    bool has_underlay_offset_y = false;
    bool has_underlay_dilate = false;
    bool has_underlay_softness = false;
    bool has_gradient_scale = false;
    bool has_scale_ratio_a = false;
    bool has_scale_ratio_b = false;
    bool has_scale_ratio_c = false;
    bool has_texture_width = false;
    bool has_texture_height = false;
    bool has_face_color = false;
    bool has_outline_color = false;
    bool has_underlay_color = false;
};
// 译文来源按 UTF-8 内容登记，避免游戏复制 IL2CPP String 后丢失仅依赖对象地址的字体标记。
std::unordered_set<std::string> g_translated_managed_texts;
// 弱句柄只证明同一个存活的托管对象来自接管层；不靠文本内容猜测是否已经翻译。
// 有界弱缓存只回收已死对象，GC 可正常回收字符串，地址复用也不会继承旧来源凭据。
constexpr size_t kMaxTranslatedOrigins = 262144;
struct TranslatedStringOrigin {
    void *object = nullptr;
    uintptr_t handle = 0;
};
std::vector<TranslatedStringOrigin> g_translated_origin_slots;
std::vector<size_t> g_free_translated_origin_slots;
size_t g_translated_origin_cursor = 0;
std::unordered_map<void *, uintptr_t> g_translated_string_origins;
struct LoadingHintStyle {
    bool active = false;
    bool has_spacing = false;
    float original_spacing = 0.0f;
};

// Only the five tracked mirror reward labels use this state. No deferred callbacks.
struct MirrorRewardRetry {
    std::string text;
    void *font = nullptr;  // Identity only, never dereferenced.
    int32_t vertices = 0;
    int64_t last_ns = 0;
    unsigned attempts = 0;

    bool allow(const std::string &value, void *face, int32_t count, int64_t now) {
        static constexpr int64_t delay_ms[] = {0, 0, 16, 50, 100, 250};
        if (text != value || font != face || vertices != count ||
            now <= 0 || last_ns <= 0 || now < last_ns) {
            text = value;
            font = face;
            vertices = count;
            attempts = 0;
        }
        if (attempts >= 2 && now - last_ns < delay_ms[attempts] * 1000000LL) return false;
        last_ns = now;
        if (attempts < 5) ++attempts;
        return true;
    }
};

struct TmpComponentState {
    uintptr_t instance_weak_handle = 0;
    uint64_t owner_generation = 0;
    void *font = nullptr;
    uintptr_t font_weak_handle = 0;
    std::string font_name;
    std::string battle_winrate_text;
    void *shared_material = nullptr;
    uintptr_t shared_material_weak_handle = 0;
    void *source_material = nullptr;
    uintptr_t source_material_weak_handle = 0;
    float line_spacing = 0.0f;
    bool has_line_spacing = false;
    float banner_margin[4] = {};
    bool banner_shifted = false;
    float font_size = 0.0f;
    bool has_font_size = false;
    float font_size_min = 0.0f;
    bool has_font_size_min = false;
    float font_size_max = 0.0f;
    bool has_font_size_max = false;
    bool auto_sizing = false;
    bool has_auto_sizing = false;
    bool word_wrapping = false;
    bool has_word_wrapping = false;
    int32_t overflow_mode = 0;
    bool has_overflow_mode = false;
    int32_t font_style = 0;
    bool has_font_style = false;
    // TMP applies the visible state colour and gradients through the graphic's
    // vertex colours, not through the font material's white _FaceColor. These
    // values must survive the font/material replacement unchanged.
    float text_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    bool has_text_color = false;
    float text_color_gradient[16] = {
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool has_text_color_gradient = false;
    bool enable_vertex_gradient = false;
    bool has_enable_vertex_gradient = false;
    MaterialVisualStyle source_material_style;
    size_t source_visible_codepoints = 0;
    void *translated_material = nullptr;
    uintptr_t translated_material_weak_handle = 0;
    void *translated_material_font = nullptr;
    uintptr_t translated_material_font_weak_handle = 0;
    bool use_regular_title_font = false;
    bool identity_detail_title = false;
    LoadingHintStyle loading_hint;
    bool use_battle_winrate_bold = false;
    bool preserve_source_outline = false;
    bool preserve_special_effect = false;
    bool skill_voice = false;
    std::string known_text_kind;
    MirrorRewardRetry mirror_retry;

    void track_reward_label(const char *kind) {
        const char *label = kind ? kind : "";
        if (known_text_kind != label) {
            known_text_kind = label;
            mirror_retry = {};
        }
    }
};
std::unordered_map<void *, TmpComponentState> g_original_tmp_states;
// Source material presets can be shared by several TMP components and are
// mutated in place after set_text. Track each weak component owner so later
// colour/float changes can be mirrored to the correct Chinese clone.
struct MaterialOwner {
    void *instance;
    uint64_t generation;
};
// Guarded by g_font_state_lock. An index entry never owns or resolves a GC handle.
uint64_t g_next_owner_generation = 0;
std::unordered_map<void *, std::vector<MaterialOwner>> g_source_material_owners;
std::unordered_map<uint64_t, std::vector<void *>> g_owner_materials;
struct UiComponentState {
    uintptr_t instance_weak_handle = 0;
    void *font = nullptr;
    uintptr_t font_weak_handle = 0;
    float line_spacing = 1.0f;
    bool has_line_spacing = false;
    int32_t font_size = 0;
    bool has_font_size = false;
    int32_t resize_min_size = 0;
    bool has_resize_min_size = false;
    int32_t resize_max_size = 0;
    bool has_resize_max_size = false;
    bool resize_best_fit = false;
    bool has_resize_best_fit = false;
    int32_t horizontal_overflow = 0;
    bool has_horizontal_overflow = false;
    int32_t vertical_overflow = 0;
    bool has_vertical_overflow = false;
};
std::unordered_map<void *, UiComponentState> g_original_ui_states;
uint64_t g_translation_hits = 0;
std::atomic<uint64_t> g_exact_matches{0};
std::atomic<uint64_t> g_layout_matches{0};
std::atomic<uint64_t> g_term_matches{0};
std::atomic<uint64_t> g_fallback_matches{0};
std::atomic<uint64_t> g_tmp_material_syncs{0};
std::atomic<uint64_t> g_tmp_material_clones{0};
std::atomic<uint64_t> g_tmp_underlay_rebinds{0};
std::atomic<uint64_t> g_tmp_title_style_logs{0};
std::atomic<uint64_t> g_battle_status_style_diagnostics{0};
std::atomic<uint64_t> g_battle_status_material_set_diagnostics{0};
std::atomic<uint64_t> g_regular_component_resets{0};
std::atomic<uint64_t> g_short_text_diagnostics{0};
std::atomic<uint64_t> g_navigation_refreshes{0};
std::atomic<uint64_t> g_food_title_diagnostics{0};
std::atomic<uint64_t> g_multiline_matches{0};
std::atomic<uint64_t> g_tag_repair_matches{0};
std::atomic<uint64_t> g_keyword_get_text_hits{0};
std::atomic<uint64_t> g_rich_text_keyword_hits{0};
std::atomic<uint64_t> g_rich_text_keyword_misses{0};
std::atomic<uint64_t> g_rich_text_keyword_diagnostics{0};
std::atomic<uint64_t> g_rich_text_probe_count{0};
std::atomic<uint64_t> g_rich_text_canonical_matches{0};
std::atomic<uint64_t> g_rich_text_source_probes{0};
std::atomic<uint64_t> g_unmatched_texts{0};
std::atomic<uint64_t> g_long_text_fit_actions{0};
std::atomic<uint64_t> g_egogift_name_diagnostics{0};
std::atomic<uint64_t> g_fallback_primary_promotions{0};
std::atomic<uint64_t> g_tmp_font_reset_blocks{0};
std::atomic<uint64_t> g_skill_title_cache_actions{0};
std::atomic<uint64_t> g_preserved_source_color_count{0};
std::atomic<uint64_t> g_wedge_outis_skill_fixes{0};
std::atomic<int64_t> g_last_wedge_office_context_ns{0};
struct SkillTitleCacheEntry {
    uintptr_t instance_weak_handle = 0;
    limbus_title::History history;
};
std::unordered_map<void *, SkillTitleCacheEntry> g_skill_title_full_cache;
struct TmpTypewriterTraceEntry {
    uintptr_t instance_weak_handle = 0;
    std::string last_text;
    bool typewriter_active = false;
    // This controller submits the translated line, clears TMP, then emits prefixes.
    // Keep only the text across that clear, never the prefill's glow material.
    std::string ending_line;
    bool ending_cleared = false;
};
std::unordered_map<void *, TmpTypewriterTraceEntry> g_tmp_typewriter_cache;
std::atomic<uint64_t> g_typewriter_ellipsis_skips{0};
char g_il2cpp_path[PATH_MAX] = {};

struct Il2CppStringLayout {
    void *klass;
    void *monitor;
    int32_t length;
    uint16_t chars[1];
};

typedef int32_t (*string_length_fn)(void *);
typedef const uint16_t *(*string_chars_fn)(void *);
typedef void *(*string_new_utf16_fn)(const uint16_t *, int32_t);
typedef void *(*array_addr_with_size_fn)(void *, int32_t, uint32_t);
// arm64 的句柄作为不透明整数传递，兼容 IL2CPP 的整数/指针宽度句柄表示。
typedef uintptr_t (*gchandle_new_fn)(void *, bool);
typedef uintptr_t (*gchandle_new_weakref_fn)(void *, bool);
typedef void *(*gchandle_get_target_fn)(uintptr_t);
typedef void (*gchandle_free_fn)(uintptr_t);
typedef void *(*create_dynamic_font_fn)(void *, int32_t, const void *);
typedef void *(*create_tmp_font_fn)(void *, const void *);
typedef void *(*runtime_invoke_fn)(const void *, void *, void **, void **);
typedef void *(*object_get_class_fn)(void *);
typedef void *(*object_unbox_fn)(void *);
typedef const void *(*class_get_method_global_fn)(void *, const char *, int);
typedef void *(*il2cpp_init_fn)(const char *);
typedef void *(*dlsym_fn)(void *, const char *);
typedef void (*tmp_set_font_fn)(void *, void *, const void *);
typedef void *(*tmp_get_font_fn)(void *, const void *);
typedef void (*tmp_set_material_fn)(void *, void *, const void *);
typedef void (*tmp_set_text_fn)(void *, void *, const void *);
typedef void (*tmp_set_text_string_fn)(void *, void *, bool, const void *);
typedef void (*tmp_set_text_range_fn)(void *, void *, int32_t, int32_t, const void *);
typedef void (*game_object_set_active_fn)(void *, bool, const void *);
struct RuntimeColor {
    float r;
    float g;
    float b;
    float a;
};
struct RuntimeVector4 {
    float x;
    float y;
    float z;
    float w;
};
typedef void (*tmp_set_color_fn)(void *, RuntimeColor, const void *);
typedef void (*material_set_color_fn)(void *, void *, RuntimeColor, const void *);
typedef void (*material_set_float_fn)(void *, void *, float, const void *);
typedef void (*material_set_vector_fn)(void *, void *, RuntimeVector4, const void *);
typedef void (*material_set_float_id_fn)(void *, int32_t, float, const void *);
typedef void (*material_set_color_id_fn)(void *, int32_t, RuntimeColor, const void *);
typedef void (*material_set_vector_id_fn)(void *, int32_t, RuntimeVector4, const void *);
typedef int32_t (*get_language_fn)(void *, const void *);
typedef void *(*class_get_parent_fn)(void *);
typedef const void *(*class_get_fields_fn)(void *, void **);
typedef const char *(*field_get_name_fn)(const void *);
typedef const void *(*field_get_type_fn)(const void *);
typedef void (*field_get_value_fn)(void *, const void *, void *);
typedef void (*field_set_value_fn)(void *, const void *, void *);
typedef void (*field_static_get_value_fn)(const void *, void *);
typedef int (*field_get_flags_fn)(const void *);
typedef const void *(*class_get_type_fn)(void *);
typedef void *(*type_get_object_fn)(const void *);
typedef void *(*class_from_type_fn)(const void *);
typedef bool (*class_is_valuetype_fn)(void *);
typedef bool (*class_is_enum_fn)(void *);
typedef uint32_t (*method_get_flags_fn)(const void *, uint32_t *);
typedef const char *(*class_get_name_global_fn)(void *);
typedef const void *(*class_get_methods_global_fn)(void *, void **);
typedef uint32_t (*method_get_param_count_global_fn)(const void *);
typedef const void *(*method_get_param_global_fn)(const void *, uint32_t);
typedef const void *(*method_get_return_type_global_fn)(const void *);
typedef void (*battle_lyrics_init_fn)(void *, void *, float, int32_t, bool, int32_t, const void *);
typedef void (*battle_lyrics_dot_fn)(void *, float, const void *);
typedef void (*battle_lyrics_void_fn)(void *, const void *);
typedef void *(*bgm_lyrics_get_data_fn)(void *, void *, int32_t, int32_t *, const void *);
typedef void (*material_keyword_fn)(void *, void *, const void *);
typedef void (*tmp_mat_setter_void_fn)(void *, const void *);
typedef void (*battle_effect_void_fn)(void *, const void *);
typedef void (*battle_effect_set_dialog_fn)(void *, void *, float, bool, const void *);
typedef void (*battle_effect_set_dialog_mid_fn)(void *, void *, float, const void *);
typedef void (*battle_effect_set_dialog_upper_fn)(void *, void *, float, float, const void *);
typedef void (*il2cpp_void_method0_fn)(void *, const void *);
typedef void (*il2cpp_void_method1_fn)(void *, void *, const void *);
typedef void *(*il2cpp_obj_method0_fn)(void *, const void *);

string_length_fn g_string_length = nullptr;
string_chars_fn g_string_chars = nullptr;
string_new_utf16_fn g_string_new_utf16 = nullptr;
array_addr_with_size_fn g_array_addr_with_size = nullptr;
gchandle_new_fn g_gchandle_new = nullptr;
gchandle_new_weakref_fn g_gchandle_new_weakref = nullptr;
gchandle_get_target_fn g_gchandle_get_target = nullptr;
gchandle_free_fn g_gchandle_free = nullptr;
create_dynamic_font_fn g_create_dynamic_font = nullptr;
create_tmp_font_fn g_create_tmp_font = nullptr;
runtime_invoke_fn g_runtime_invoke = nullptr;
object_get_class_fn g_object_get_class = nullptr;
object_unbox_fn g_object_unbox = nullptr;
class_get_method_global_fn g_class_get_method = nullptr;
tmp_set_font_fn g_tmp_set_font = nullptr;
tmp_get_font_fn g_tmp_get_font = nullptr;
tmp_set_material_fn g_original_tmp_set_shared_material = nullptr;
tmp_set_material_fn g_original_tmp_set_material = nullptr;
tmp_set_text_fn g_original_tmp_set_text = nullptr;
tmp_set_text_fn g_original_tmp_set_text_one = nullptr;
tmp_set_text_fn g_original_ui_set_text = nullptr;
tmp_set_text_fn g_original_text_mesh_set_text = nullptr;
tmp_set_text_fn g_original_tmp_set_text_chars = nullptr;
tmp_set_text_fn g_original_tmp_set_char_array = nullptr;
tmp_set_text_range_fn g_original_tmp_set_text_chars_range = nullptr;
tmp_set_text_range_fn g_original_tmp_set_char_array_range = nullptr;
tmp_set_text_string_fn g_original_tmp_set_text_string = nullptr;
game_object_set_active_fn g_original_game_object_set_active = nullptr;
thread_local bool g_refreshing_known_tmp_targets = false;
thread_local bool g_suppress_tmp_text_submission = false;
tmp_set_color_fn g_original_tmp_set_color = nullptr;
material_set_color_fn g_original_material_set_color = nullptr;
material_set_float_fn g_original_material_set_float = nullptr;
material_set_vector_fn g_original_material_set_vector = nullptr;
material_set_float_id_fn g_original_material_set_float_id = nullptr;
material_set_color_id_fn g_original_material_set_color_id = nullptr;
material_set_vector_id_fn g_original_material_set_vector_id = nullptr;
material_keyword_fn g_original_material_enable_keyword = nullptr;
material_keyword_fn g_original_material_disable_keyword = nullptr;
const void *g_create_dynamic_font_info = nullptr;
const void *g_create_tmp_font_info = nullptr;
const void *g_tmp_set_font_info = nullptr;
const void *g_tmp_get_font_info = nullptr;
const void *g_tmp_set_text_property_info = nullptr;
const void *g_tmp_set_text_one_info = nullptr;
const void *g_get_fallback_fonts_info = nullptr;
const void *g_tmp_font_get_material_info = nullptr;
const void *g_tmp_font_get_materials_info = nullptr;
const void *g_tmp_font_has_character_info = nullptr;
const void *g_tmp_font_try_add_characters_info = nullptr;
const void *g_tmp_get_font_material_info = nullptr;
const void *g_tmp_set_font_material_info = nullptr;
const void *g_tmp_get_font_materials_info = nullptr;
const void *g_tmp_get_shared_material_info = nullptr;
const void *g_tmp_set_shared_material_info = nullptr;
const void *g_tmp_get_line_spacing_info = nullptr;
const void *g_tmp_set_line_spacing_info = nullptr;
const void *g_tmp_get_character_spacing_info = nullptr;
const void *g_tmp_set_character_spacing_info = nullptr;
const void *g_tmp_get_font_size_info = nullptr;
const void *g_tmp_set_font_size_info = nullptr;
const void *g_tmp_get_font_size_min_info = nullptr;
const void *g_tmp_set_font_size_min_info = nullptr;
const void *g_tmp_get_font_size_max_info = nullptr;
const void *g_tmp_set_font_size_max_info = nullptr;
const void *g_tmp_get_auto_sizing_info = nullptr;
const void *g_tmp_set_auto_sizing_info = nullptr;
const void *g_tmp_get_word_wrapping_info = nullptr;
const void *g_tmp_set_word_wrapping_info = nullptr;
const void *g_tmp_get_overflow_mode_info = nullptr;
const void *g_tmp_set_overflow_mode_info = nullptr;
const void *g_tmp_get_font_style_info = nullptr;
const void *g_tmp_set_font_style_info = nullptr;
const void *g_tmp_get_alignment_info = nullptr;
const void *g_tmp_set_alignment_info = nullptr;
const void *g_tmp_get_margin_info = nullptr;
const void *g_tmp_set_margin_info = nullptr;
const void *g_tmp_get_alpha_info = nullptr;
const void *g_tmp_set_alpha_info = nullptr;
const void *g_tmp_set_max_visible_info = nullptr;
const void *g_tmp_set_first_visible_info = nullptr;
const void *g_tmp_get_text_color_info = nullptr;
const void *g_tmp_set_text_color_info = nullptr;
const void *g_tmp_get_text_color_gradient_info = nullptr;
const void *g_tmp_set_text_color_gradient_info = nullptr;
const void *g_tmp_get_enable_vertex_gradient_info = nullptr;
const void *g_tmp_set_enable_vertex_gradient_info = nullptr;
const void *g_tmp_force_mesh_update_info = nullptr;
int32_t g_tmp_force_mesh_update_arg_count = 0;
const void *g_tmp_get_rect_transform_info = nullptr;
const void *g_tmp_get_preferred_width_info = nullptr;
const void *g_ui_get_font_info = nullptr;
const void *g_ui_set_font_info = nullptr;
const void *g_ui_font_has_character_info = nullptr;
const void *g_ui_get_line_spacing_info = nullptr;
const void *g_ui_set_line_spacing_info = nullptr;
const void *g_ui_get_font_size_info = nullptr;
const void *g_ui_set_font_size_info = nullptr;
const void *g_ui_get_resize_min_size_info = nullptr;
const void *g_ui_set_resize_min_size_info = nullptr;
const void *g_ui_get_resize_max_size_info = nullptr;
const void *g_ui_set_resize_max_size_info = nullptr;
const void *g_ui_get_resize_best_fit_info = nullptr;
const void *g_ui_set_resize_best_fit_info = nullptr;
const void *g_ui_get_horizontal_overflow_info = nullptr;
const void *g_ui_set_horizontal_overflow_info = nullptr;
const void *g_ui_get_vertical_overflow_info = nullptr;
const void *g_ui_set_vertical_overflow_info = nullptr;
const void *g_ui_get_rect_transform_info = nullptr;
const void *g_rect_transform_get_rect_info = nullptr;
const void *g_object_get_name_info = nullptr;
const void *g_component_get_transform_info = nullptr;
const void *g_component_get_game_object_info = nullptr;
const void *g_game_object_get_active_in_hierarchy_info = nullptr;
const void *g_transform_get_parent_info = nullptr;
const void *g_tmp_get_mesh_info = nullptr;
const void *g_tmp_get_text_value_info = nullptr;
const void *g_material_get_float_info = nullptr;
const void *g_material_set_float_info = nullptr;
const void *g_material_get_color_info = nullptr;
const void *g_material_set_color_info = nullptr;
const void *g_material_get_texture_info = nullptr;
const void *g_material_set_texture_info = nullptr;
const void *g_material_enable_keyword_info = nullptr;
const void *g_material_disable_keyword_info = nullptr;
const void *g_material_is_keyword_enabled_info = nullptr;
const void *g_material_has_property_info = nullptr;
const void *g_material_get_shader_info = nullptr;
const void *g_material_get_vector_info = nullptr;
const void *g_material_set_vector_info = nullptr;
const void *g_material_set_float_id_info = nullptr;
const void *g_material_set_color_id_info = nullptr;
const void *g_material_set_vector_id_info = nullptr;
const void *g_shader_property_to_id_info = nullptr;
const void *g_object_set_name_info = nullptr;
const void *g_tmp_get_default_font_asset_path_info = nullptr;
const void *g_resources_load_info = nullptr;
const void *g_material_ref_mgr_get_instance_info = nullptr;
const void *g_material_ref_mgr_add_font_mat_info = nullptr;
const void *g_tmp_get_simple_hash_code_info = nullptr;
const void *g_tmp_get_hash_case_insensitive_info = nullptr;
const void *g_tmp_get_simple_hash_lower_info = nullptr;
const void *g_shader_utilities_update_ratios_info = nullptr;
void *g_material_type_object = nullptr;
void *g_unity_object_class = nullptr;
void *g_tmp_text_class = nullptr;
void *g_tmp_text_type_object = nullptr;
const void *g_component_get_component_type_info = nullptr;
method_get_flags_fn g_method_get_flags = nullptr;
battle_lyrics_init_fn g_original_battle_lyrics_init = nullptr;
battle_lyrics_void_fn g_original_battle_lyrics_create_pres = nullptr;
battle_lyrics_dot_fn g_original_battle_lyrics_set_dot = nullptr;
battle_lyrics_void_fn g_original_battle_lyrics_reset_color = nullptr;
bgm_lyrics_get_data_fn g_original_bgm_lyrics_get_data = nullptr;
tmp_mat_setter_void_fn g_original_mat_setter_write_props = nullptr;
tmp_mat_setter_void_fn g_original_mat_setter_write = nullptr;
tmp_mat_setter_void_fn g_original_mat_setter_reset = nullptr;
tmp_mat_setter_void_fn g_original_mat_setter_reset_material = nullptr;
tmp_mat_setter_void_fn g_original_mat_setter_clone = nullptr;
battle_effect_void_fn g_original_battle_effect_clear_accent = nullptr;
battle_effect_set_dialog_fn g_original_battle_effect_set_dialog = nullptr;
battle_effect_set_dialog_mid_fn g_original_battle_effect_set_dialog_mid = nullptr;
battle_effect_set_dialog_upper_fn g_original_battle_effect_set_dialog_upper = nullptr;
const void *g_unity_object_instantiate_info = nullptr;
il2cpp_init_fn g_original_il2cpp_init = nullptr;
dlsym_fn g_original_unity_dlsym = nullptr;
get_language_fn g_original_get_language = nullptr;
get_language_fn g_original_global_get_language = nullptr;
class_get_parent_fn g_class_get_parent = nullptr;
class_get_fields_fn g_class_get_fields = nullptr;
field_get_name_fn g_field_get_name = nullptr;
field_get_type_fn g_field_get_type = nullptr;
field_get_value_fn g_field_get_value = nullptr;
field_set_value_fn g_field_set_value = nullptr;
field_static_get_value_fn g_field_static_get_value = nullptr;
field_get_flags_fn g_field_get_flags = nullptr;
class_get_type_fn g_class_get_type = nullptr;
type_get_object_fn g_type_get_object = nullptr;
class_from_type_fn g_class_from_type = nullptr;
class_is_valuetype_fn g_class_is_valuetype = nullptr;
class_is_enum_fn g_class_is_enum = nullptr;
typedef char *(*type_get_name_owned_fn)(const void *);
typedef void (*il2cpp_free_owned_fn)(void *);
type_get_name_owned_fn g_type_get_name = nullptr;
il2cpp_free_owned_fn g_il2cpp_free = nullptr;
std::atomic<uint32_t> g_language_hook_hits{0};
std::atomic<uint64_t> g_acquisition_hits{0};
std::atomic<uint64_t> g_battle_hint_id_hits{0};
std::atomic<uint64_t> g_battle_hint_random_hits{0};
pthread_mutex_t g_battle_hint_sync_lock = PTHREAD_MUTEX_INITIALIZER;
void *g_text_data_set_class = nullptr;
void *g_text_data_manager_class = nullptr;
void *g_last_text_data_set = nullptr;
void *g_battle_hint_list_instance = nullptr;
void *g_normal_battle_hint_list_instance = nullptr;
void *g_ab_battle_hint_list_instance = nullptr;
std::atomic<bool> g_json_data_list_random_hook_attempted{false};
il2cpp_void_method0_fn g_original_text_data_set_load_local0 = nullptr;
il2cpp_void_method1_fn g_original_text_data_set_load_local1 = nullptr;
il2cpp_void_method0_fn g_original_text_data_set_load_remote0 = nullptr;
il2cpp_void_method1_fn g_original_text_data_set_load_remote1 = nullptr;
il2cpp_obj_method0_fn g_original_text_data_set_get_battle_hint = nullptr;
il2cpp_obj_method0_fn g_original_text_data_set_get_normal_battle_hint = nullptr;
il2cpp_obj_method0_fn g_original_text_data_set_get_ab_battle_hint = nullptr;
il2cpp_void_method0_fn g_original_loading_set_hint_text0 = nullptr;
il2cpp_void_method1_fn g_original_loading_set_hint_text1 = nullptr;
il2cpp_void_method0_fn g_original_apply_battle_hints0 = nullptr;
il2cpp_void_method1_fn g_original_apply_battle_hints1 = nullptr;
il2cpp_obj_method0_fn g_original_json_data_list_get_random_text = nullptr;
const void *g_text_data_set_get_battle_hint_info = nullptr;
const void *g_text_data_set_get_normal_hint_info = nullptr;
const void *g_text_data_set_get_ab_hint_info = nullptr;
const void *g_text_data_set_get_introduce_character_info = nullptr;
il2cpp_obj_method0_fn g_original_text_data_set_get_introduce_character = nullptr;
void *g_introduce_character_list_instance = nullptr;
std::unordered_set<void *> g_translated_introduce_collections;
il2cpp_void_method0_fn g_original_introduce_desc_start_print0 = nullptr;
il2cpp_void_method1_fn g_original_introduce_desc_start_print1 = nullptr;
il2cpp_void_method0_fn g_original_introduce_effects_play_desc0 = nullptr;
il2cpp_void_method1_fn g_original_introduce_effects_play_desc1 = nullptr;
il2cpp_void_method0_fn g_original_introduce_effects_play_intro0 = nullptr;
il2cpp_void_method1_fn g_original_introduce_effects_play_intro1 = nullptr;
void *g_custom_ruby_tmp_ugui_class = nullptr;
void *g_ruby_tmp_ugui_class = nullptr;
void *g_ruby_tmp_3d_class = nullptr;
tmp_set_text_fn g_original_custom_ruby_set_unedited = nullptr;
tmp_set_text_fn g_original_ruby_ugui_set_unedited = nullptr;
tmp_set_text_fn g_original_ruby_3d_set_unedited = nullptr;
const void *g_custom_ruby_set_unedited_info = nullptr;
const void *g_ruby_ugui_set_unedited_info = nullptr;
const void *g_ruby_3d_set_unedited_info = nullptr;
thread_local void *g_active_ruby_translated_instance = nullptr;
std::atomic<uint64_t> g_ruby_unedited_translations{0};
std::atomic<uint64_t> g_ruby_fallback_redirections{0};
std::unordered_set<std::string> g_logged_battle_hint_syncs;
class_get_name_global_fn g_class_get_name = nullptr;
class_get_methods_global_fn g_class_get_methods = nullptr;
method_get_param_count_global_fn g_method_get_param_count = nullptr;
method_get_param_global_fn g_method_get_param = nullptr;
method_get_return_type_global_fn g_method_get_return_type = nullptr;
std::atomic<uint64_t> g_nested_list_hits{0};
std::atomic<uint64_t> g_tmp_primary_font_switches{0};
std::atomic<uint64_t> g_ui_primary_font_switches{0};
std::atomic<uint64_t> g_layout_decisions{0};
std::atomic<uint64_t> g_material_pin_failures{0};

bool is_unity_object_alive(void *object) {
    if (object == nullptr) return false;
    // 64-bit Unity IL2CPP: UnityEngine.Object.m_CachedPtr is located at offset
    // 16 (sizeof(void*) * 2). Native C++ destruction clears m_CachedPtr while
    // the managed wrapper can remain reachable, so a valid GC handle alone is
    // not enough to prove that the underlying Unity object is still usable.
    intptr_t cached_ptr = 0;
    memcpy(&cached_ptr,
           reinterpret_cast<const uint8_t *>(object) + sizeof(void *) * 2,
           sizeof(cached_ptr));
    return cached_ptr != 0;
}

/**
 * Keeps a managed wrapper strongly rooted for the duration of a native call.
 * TMP can rebuild arrays and trigger a GC between field lookups, so using the
 * raw il2cpp object address without a temporary strong handle is unsafe.
 */
class ManagedObjectPin {
public:
    explicit ManagedObjectPin(void *object) : object_(object) {
        if (object_ == nullptr || g_gchandle_new == nullptr ||
            g_gchandle_get_target == nullptr) {
            return;
        }
        handle_ = g_gchandle_new(object_, true);
    }

    ~ManagedObjectPin() {
        if (handle_ != 0 && g_gchandle_free != nullptr) {
            g_gchandle_free(handle_);
        }
    }

    // System.String has no UnityEngine.Object native pointer.
    bool held() const {
        return object_ != nullptr && handle_ != 0 && g_gchandle_get_target != nullptr &&
                g_gchandle_get_target(handle_) == object_;
    }

    bool alive() const {
        return held() && is_unity_object_alive(object_);
    }

private:
    ManagedObjectPin(const ManagedObjectPin &) = delete;
    ManagedObjectPin &operator=(const ManagedObjectPin &) = delete;

    void *object_;
    uintptr_t handle_ = 0;
};

uintptr_t create_weak_object_handle(void *object) {
    return object == nullptr || g_gchandle_new_weakref == nullptr ?
            0 : g_gchandle_new_weakref(object, false);
}

void *resolve_live_object(uintptr_t handle, void *expected) {
    if (expected == nullptr || handle == 0 || g_gchandle_get_target == nullptr) {
        return nullptr;
    }
    void *target = g_gchandle_get_target(handle);
    if (target != expected) return nullptr;
    return is_unity_object_alive(target) ? target : nullptr;
}

void release_object_handle(uintptr_t handle) {
    if (handle != 0 && g_gchandle_free != nullptr) {
        g_gchandle_free(handle);
    }
}

bool trailing_ellipsis_prefix_length(const std::string &text, size_t *prefix_length) {
    if (text == "..." || text == "\xE2\x80\xA6") {
        if (prefix_length != nullptr) *prefix_length = 0;
        return true;
    }
    if (text.size() > 3 && text.compare(text.size() - 3, 3, "...") == 0) {
        if (prefix_length != nullptr) *prefix_length = text.size() - 3;
        return true;
    }
    if (text.size() > 3 && text.compare(text.size() - 3, 3, "\xE2\x80\xA6") == 0) {
        if (prefix_length != nullptr) *prefix_length = text.size() - 3;
        return true;
    }
    return false;
}

int64_t monotonic_time_ns() {
    struct timespec value = {};
    return clock_gettime(CLOCK_MONOTONIC, &value) == 0 ?
            static_cast<int64_t>(value.tv_sec) * 1000000000LL + value.tv_nsec : 0;
}

bool read_tmp_margin(void *instance, float margin[4]) {
    if (instance == nullptr || margin == nullptr ||
        g_tmp_get_margin_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_tmp_get_margin_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(margin, unboxed, sizeof(float) * 4);
    return true;
}

bool write_tmp_margin(void *instance, const float margin[4]) {
    if (instance == nullptr || margin == nullptr ||
        g_tmp_set_margin_info == nullptr || g_runtime_invoke == nullptr) {
        return false;
    }
    void *args[] = {const_cast<float *>(margin)};
    void *exception = nullptr;
    g_runtime_invoke(g_tmp_set_margin_info, instance, args, &exception);
    return exception == nullptr;
}

// Geometry belongs to the TMP snapshot, even when no full title was cached.
bool apply_two_line_title_margin(void *instance, const TmpComponentState &state) {
    float original[4] = {};
    if (!read_tmp_margin(instance, original)) return false;
    pthread_mutex_lock(&g_font_state_lock);
    auto it = g_original_tmp_states.find(instance);
    const bool owned = it != g_original_tmp_states.end() &&
            it->second.owner_generation == state.owner_generation;
    if (owned && !it->second.banner_shifted) {
        memcpy(it->second.banner_margin, original, sizeof(original));
        it->second.banner_shifted = true;
    } else if (owned) {
        memcpy(original, it->second.banner_margin, sizeof(original));
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (!owned) return false;
    const float adjusted[4] = {original[0], original[1] + 24.f,
                               original[2], original[3] - 24.f};
    return write_tmp_margin(instance, adjusted);
}

template <typename CacheMap>
void prune_weak_instance_cache_locked(CacheMap &cache, size_t max_entries = 256) {
    if (cache.size() <= max_entries) return;
    for (auto entry = cache.begin(); entry != cache.end();) {
        if (resolve_live_object(
                    entry->second.instance_weak_handle, entry->first) == nullptr) {
            release_object_handle(entry->second.instance_weak_handle);
            entry = cache.erase(entry);
        } else {
            ++entry;
        }
    }
    while (cache.size() > max_entries) {
        auto first = cache.begin();
        release_object_handle(first->second.instance_weak_handle);
        cache.erase(first);
    }
}

void prune_skill_title_cache_locked() {
    prune_weak_instance_cache_locked(g_skill_title_full_cache);
}

bool is_typewriter_prefix_extension(const std::string &prev, const std::string &curr) {
    // 逐字打字推进表现为在同一非空前缀后每次追加少量字符，而不是跨词条大幅换词。
    constexpr size_t kMaxSingleStepAppendBytes = 24;
    if (prev.empty() || curr.size() <= prev.size()) return false;
    if (curr.compare(0, prev.size(), prev) != 0) return false;
    return (curr.size() - prev.size()) <= kMaxSingleStepAppendBytes;
}

bool is_tmp_typewriter_continuation(void *instance, const std::string &text) {
    if (instance == nullptr || text.empty()) return false;
    bool continuation = false;
    pthread_mutex_lock(&g_tmp_typewriter_cache_lock);
    auto found = g_tmp_typewriter_cache.find(instance);
    if (found != g_tmp_typewriter_cache.end() &&
        resolve_live_object(found->second.instance_weak_handle, instance) != nullptr) {
        const std::string &prev = found->second.last_text;
        if (text == prev) {
            continuation = found->second.typewriter_active;
        } else if (is_typewriter_prefix_extension(prev, text)) {
            continuation = true;
        }
    }
    pthread_mutex_unlock(&g_tmp_typewriter_cache_lock);
    return continuation;
}

bool is_chapter10_ending_text(const std::string &name, const std::string &parent) {
    return name == "EndingText_a1c10p1_Last(Clone)" && parent == "LastVoiceAmbience";
}

bool matches_ending_prefix(void *instance, const std::string &source) {
    bool match = false;
    pthread_mutex_lock(&g_tmp_typewriter_cache_lock);
    auto it = g_tmp_typewriter_cache.find(instance);
    if (it != g_tmp_typewriter_cache.end() && !it->second.ending_line.empty() &&
        resolve_live_object(it->second.instance_weak_handle, instance) != nullptr) {
        auto &entry = it->second;
        if (source.empty()) {
            entry.ending_cleared = true;
        } else {
            match = entry.ending_cleared && source.size() <= entry.ending_line.size() &&
                    entry.ending_line.compare(0, source.size(), source) == 0;
            if ((!match && source != entry.ending_line) ||
                (match && source.size() == entry.ending_line.size())) {
                entry.ending_line.clear();
                entry.ending_cleared = false;
            }
        }
    }
    pthread_mutex_unlock(&g_tmp_typewriter_cache_lock);
    return match;
}

bool update_tmp_typewriter_progression(void *instance, const std::string &text,
                                       bool ending_control, bool ending_prefill) {
    if (instance == nullptr) return false;
    bool active = false;
    pthread_mutex_lock(&g_tmp_typewriter_cache_lock);
    auto found = g_tmp_typewriter_cache.find(instance);
    if (found != g_tmp_typewriter_cache.end() &&
        resolve_live_object(found->second.instance_weak_handle, instance) != nullptr) {
        const std::string &prev = found->second.last_text;
        if (text.empty()) {
            found->second.typewriter_active = false;
            found->second.last_text.clear();
        } else if (text == prev) {
            active = found->second.typewriter_active;
        } else if (is_typewriter_prefix_extension(prev, text)) {
            found->second.typewriter_active = true;
            found->second.last_text = text;
            active = true;
        } else {
            found->second.typewriter_active = false;
            found->second.last_text = text;
        }
    } else {
        if (found != g_tmp_typewriter_cache.end()) {
            release_object_handle(found->second.instance_weak_handle);
            g_tmp_typewriter_cache.erase(found);
        }
        TmpTypewriterTraceEntry entry;
        entry.instance_weak_handle = create_weak_object_handle(instance);
        entry.last_text = text;
        found = g_tmp_typewriter_cache.emplace(instance, std::move(entry)).first;
    }
    if (ending_prefill) {
        found->second.ending_line = text;
        found->second.ending_cleared = false;
    } else if (!ending_control && !found->second.ending_line.empty()) {
        found->second.ending_line.clear();
        found->second.ending_cleared = false;
    }
    prune_weak_instance_cache_locked(g_tmp_typewriter_cache);
    pthread_mutex_unlock(&g_tmp_typewriter_cache_lock);
    return active;
}

// Classify and update under one lock. Keep the pre-layout title only.
void prepare_skill_title(void *instance, const std::string &text, bool translated,
                         std::string *restored) {
    if (text.empty() || text.find('\n') != std::string::npos) return;
    size_t prefix = 0;
    const bool suffix = trailing_ellipsis_prefix_length(text, &prefix);
    const bool indexed = suffix && g_skill_titles.count(text);
    const int64_t now = monotonic_time_ns();
    bool log_limit = false;
    pthread_mutex_lock(&g_skill_title_cache_lock);
    auto it = g_skill_title_full_cache.find(instance);
    if (it != g_skill_title_full_cache.end() &&
        !resolve_live_object(it->second.instance_weak_handle, instance)) {
        release_object_handle(it->second.instance_weak_handle);
        g_skill_title_full_cache.erase(it);
        it = g_skill_title_full_cache.end();
    }
    if (it == g_skill_title_full_cache.end()) {
        SkillTitleCacheEntry entry;
        entry.instance_weak_handle = create_weak_object_handle(instance);
        it = g_skill_title_full_cache.emplace(instance, std::move(entry)).first;
    }
    auto &history = it->second.history;
    using History = limbus_title::History;
    const auto action = suffix ? history.classify(text, prefix, indexed, translated, now)
                               : History::Literal;
    if (action == History::Restore) {
        *restored = history.full;
    } else if (action == History::Suppress) {
        g_suppress_tmp_text_submission = true;
        log_limit = !history.logged;
        history.logged = true;
    } else if (!suffix || indexed || translated || prefix) {
        history.remember(text, now);
    }
    prune_skill_title_cache_locked();
    pthread_mutex_unlock(&g_skill_title_cache_lock);
    if (suffix && (action != History::Suppress || log_limit)) {
        const auto n = g_skill_title_cache_actions.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 16 || n % 200 == 0)
            LT_LOGI("[Skill363] suffix tmp=%p indexed=%d action=%s bytes=%zu", instance,
                    indexed, action == History::Literal ? "literal" :
                    action == History::Restore ? "restore" : "limit", text.size());
    }
}

// All registration changes are committed together with the TMP state under g_font_state_lock.
void register_source_material_owner_locked(void *material, void *instance,
                                           const TmpComponentState &state) {
    if (!material || !state.instance_weak_handle || !state.owner_generation) return;
    auto &owners = g_source_material_owners[material];
    for (const auto &owner : owners) {
        if (owner.generation == state.owner_generation) return;
    }
    if (owners.size() >= 64) {
        auto oldest = g_owner_materials.find(owners.front().generation);
        if (oldest != g_owner_materials.end()) {
            auto &keys = oldest->second;
            keys.erase(std::remove(keys.begin(), keys.end(), material), keys.end());
            if (keys.empty()) g_owner_materials.erase(oldest);
        }
        owners.erase(owners.begin());
    }
    owners.push_back({instance, state.owner_generation});
    g_owner_materials[state.owner_generation].push_back(material);
}

void erase_material_owner_locked(void *material, uint64_t generation) {
    auto registered = g_source_material_owners.find(material);
    if (registered == g_source_material_owners.end()) return;
    auto &owners = registered->second;
    owners.erase(std::remove_if(owners.begin(), owners.end(), [&](const MaterialOwner &owner) {
        return owner.generation == generation;
    }), owners.end());
    if (owners.empty()) g_source_material_owners.erase(registered);
}

void unregister_source_material_owner_locked(const TmpComponentState &state) {
    const auto links = g_owner_materials.find(state.owner_generation);
    if (links == g_owner_materials.end()) return;
    for (void *material : links->second) {
        erase_material_owner_locked(material, state.owner_generation);
    }
    g_owner_materials.erase(links);
}

// Inspect the committed pair: either weak-handle allocation may have failed.
// Keep unchanged links in place to preserve the shared preset's eviction order.
void update_material_owner_locked(void *material, void *instance,
                                  const TmpComponentState &state,
                                  void *old_source, void *old_shared) {
    if (material != state.source_material && material != state.shared_material) return;
    register_source_material_owner_locked(material, instance, state);
    if (old_source == state.source_material && old_shared == state.shared_material) return;
    const auto links = g_owner_materials.find(state.owner_generation);
    if (links == g_owner_materials.end()) return;

    static uint64_t changes = 0, removed = 0, kept_shared = 0;
    const uint64_t previous_removed = removed;
    auto &keys = links->second;
    keys.erase(std::remove_if(keys.begin(), keys.end(), [&](void *key) {
        if (key == state.source_material) return false;
        if (key == state.shared_material) {
            ++kept_shared;
            return false;
        }
        erase_material_owner_locked(key, state.owner_generation);
        ++removed;
        return true;
    }), keys.end());
    ++changes;
    if (changes == 1 || (!previous_removed && removed) || changes % 256 == 0) {
        LT_LOGI("Material owner cleanup changes=%llu removed=%llu keptShared=%llu"
                " materials=%zu owners=%zu",
                static_cast<unsigned long long>(changes),
                static_cast<unsigned long long>(removed),
                static_cast<unsigned long long>(kept_shared),
                g_source_material_owners.size(), g_owner_materials.size());
    }
}

bool has_source_material_owners(void *material) {
    if (material == nullptr) return false;
    pthread_mutex_lock(&g_font_state_lock);
    const bool registered =
            g_source_material_owners.find(material) != g_source_material_owners.end();
    pthread_mutex_unlock(&g_font_state_lock);
    return registered;
}

void request_tmp_rebuild(void *instance) {
    if (instance == nullptr) return;
    pthread_mutex_lock(&g_font_state_lock);
    if (g_pending_tmp_rebuilds.size() >= 512) g_pending_tmp_rebuilds.clear();
    g_pending_tmp_rebuilds.insert(instance);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end() && !saved->second.known_text_kind.empty()) {
        saved->second.mirror_retry = {};
    }
    pthread_mutex_unlock(&g_font_state_lock);
}

bool consume_tmp_rebuild_request(void *instance) {
    if (instance == nullptr) return false;
    pthread_mutex_lock(&g_font_state_lock);
    bool requested = g_pending_tmp_rebuilds.erase(instance) != 0;
    pthread_mutex_unlock(&g_font_state_lock);
    return requested;
}

bool has_pending_tmp_rebuild(void *instance) {
    if (instance == nullptr) return false;
    pthread_mutex_lock(&g_font_state_lock);
    bool pending = g_pending_tmp_rebuilds.find(instance) != g_pending_tmp_rebuilds.end();
    pthread_mutex_unlock(&g_font_state_lock);
    return pending;
}

void prune_dead_tmp_component_states_locked() {
    if (g_original_tmp_states.size() < 1024 || g_gchandle_get_target == nullptr) {
        return;
    }
    for (auto entry = g_original_tmp_states.begin();
         entry != g_original_tmp_states.end();) {
        TmpComponentState &state = entry->second;
        if (state.instance_weak_handle != 0 &&
            g_gchandle_get_target(state.instance_weak_handle) == entry->first) {
            ++entry;
            continue;
        }
        unregister_source_material_owner_locked(state);
        release_object_handle(state.font_weak_handle);
        release_object_handle(state.shared_material_weak_handle);
        release_object_handle(state.source_material_weak_handle);
        release_object_handle(state.translated_material_weak_handle);
        release_object_handle(state.translated_material_font_weak_handle);
        release_object_handle(state.instance_weak_handle);
        entry = g_original_tmp_states.erase(entry);
    }
}

void prune_dead_ui_component_states_locked() {
    if (g_original_ui_states.size() < 1024 || g_gchandle_get_target == nullptr) {
        return;
    }
    for (auto entry = g_original_ui_states.begin();
         entry != g_original_ui_states.end();) {
        UiComponentState &state = entry->second;
        if (state.instance_weak_handle != 0 &&
            g_gchandle_get_target(state.instance_weak_handle) == entry->first) {
            ++entry;
            continue;
        }
        release_object_handle(state.font_weak_handle);
        release_object_handle(state.instance_weak_handle);
        entry = g_original_ui_states.erase(entry);
    }
}

bool append_utf8(uint32_t codepoint, std::string *output) {
    if (codepoint <= 0x7f) {
        output->push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7ff) {
        output->push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
        output->push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    } else if (codepoint <= 0xffff) {
        output->push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
        output->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    } else if (codepoint <= 0x10ffff) {
        output->push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
        output->push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
    } else {
        return false;
    }
    return true;
}

bool utf16_to_utf8(const uint16_t *input, int32_t length, std::string *output) {
    if (input == nullptr || length < 0) return false;
    output->clear();
    output->reserve(static_cast<size_t>(length));
    for (int32_t i = 0; i < length; ++i) {
        uint32_t codepoint = input[i];
        if (codepoint >= 0xd800 && codepoint <= 0xdbff) {
            if (++i >= length || input[i] < 0xdc00 || input[i] > 0xdfff) return false;
            codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (input[i] - 0xdc00);
        } else if (codepoint >= 0xdc00 && codepoint <= 0xdfff) {
            return false;
        }
        if (!append_utf8(codepoint, output)) return false;
    }
    return true;
}

bool utf8_to_utf16(const std::string &input, std::u16string *output) {
    output->clear();
    for (size_t i = 0; i < input.size();) {
        unsigned char first = static_cast<unsigned char>(input[i++]);
        uint32_t codepoint = 0;
        int continuation = 0;
        if (first <= 0x7f) codepoint = first;
        else if ((first & 0xe0) == 0xc0) { codepoint = first & 0x1f; continuation = 1; }
        else if ((first & 0xf0) == 0xe0) { codepoint = first & 0x0f; continuation = 2; }
        else if ((first & 0xf8) == 0xf0) { codepoint = first & 0x07; continuation = 3; }
        else return false;
        if (i + continuation > input.size()) return false;
        for (int j = 0; j < continuation; ++j) {
            unsigned char next = static_cast<unsigned char>(input[i++]);
            if ((next & 0xc0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if ((continuation == 1 && codepoint < 0x80) ||
            (continuation == 2 && codepoint < 0x800) ||
            (continuation == 3 && codepoint < 0x10000) ||
            codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) return false;
        if (codepoint <= 0xffff) {
            output->push_back(static_cast<char16_t>(codepoint));
        } else {
            codepoint -= 0x10000;
            output->push_back(static_cast<char16_t>(0xd800 + (codepoint >> 10)));
            output->push_back(static_cast<char16_t>(0xdc00 + (codepoint & 0x3ff)));
        }
    }
    return true;
}

bool is_usable_display_text(const std::string &value) {
    std::u16string utf16;
    if (value.empty() || !utf8_to_utf16(value, &utf16)) return false;
    for (char16_t character : utf16) {
        // U+FFFD 与非法控制字符都说明资源在进入索引前已经损坏。
        // 保持日文原文比继续渲染方框、不可见控制符或乱码更安全。
        if (character == 0xfffd ||
            (character < 0x20 && character != u'\n' && character != u'\r' &&
             character != u'\t') ||
            (character >= 0x7f && character <= 0x9f)) {
            return false;
        }
    }
    return true;
}

std::string strip_tmp_control_tags_for_prose(const std::string &value) {
    // link/ruby 等属性可能保留日文键；控制标签中的假名和字符不代表可见正文。
    std::string visible;
    visible.reserve(value.size());
    for (size_t offset = 0; offset < value.size();) {
        if (value[offset] == '<') {
            size_t end = value.find('>', offset + 1);
            size_t name = offset + 1;
            if (name < value.size() && value[name] == '/') ++name;
            size_t name_end = name;
            while (name_end < value.size() &&
                   ((value[name_end] >= 'a' && value[name_end] <= 'z') ||
                    (value[name_end] >= 'A' && value[name_end] <= 'Z') ||
                    value[name_end] == '-')) {
                ++name_end;
            }
            // 但丁对白可能用 <えっと…> 包句子，不能把这类正文当成 TMP 属性丢掉。
            bool control_name = name_end > name && name_end < value.size() &&
                    (value[name_end] == '=' || value[name_end] == '>' ||
                     value[name_end] == ' ' || value[name_end] == '/' ||
                     value[name_end] == '\t');
            if (end != std::string::npos && control_name) {
                offset = end + 1;
                continue;
            }
        }
        visible.push_back(value[offset++]);
    }
    return visible;
}

bool contains_japanese_kana(const std::string &value) {
    const std::string visible = strip_tmp_control_tags_for_prose(value);
    std::u16string utf16;
    if (!utf8_to_utf16(visible, &utf16)) return false;
    return std::any_of(utf16.begin(), utf16.end(), [](char16_t character) {
        // 覆盖平假名、片假名、片假名扩展与半角片假名。日文汉字与中文共用码位，
        // 不能单凭汉字判定，否则会误伤“振動 -> 震颤”一类合法术语。
        return (character >= 0x3040 && character <= 0x30ff) ||
               (character >= 0x31f0 && character <= 0x31ff) ||
               (character >= 0xff66 && character <= 0xff9f);
    });
}

void *new_managed_string(const std::string &value) {
    std::u16string utf16;
    if (g_string_new_utf16 == nullptr || !utf8_to_utf16(value, &utf16)) return nullptr;
    return g_string_new_utf16(reinterpret_cast<const uint16_t *>(utf16.data()),
                              static_cast<int32_t>(utf16.size()));
}

/**
 * Repairs a localization tag that the current game build resolves to the
 * generic enum fallback "Unknown" before the translated text reaches TMP.
 * Keep the repair context-specific so legitimate English "Unknown" text is
 * not changed.
 */
bool repair_unresolved_localization_tags(
        const std::string &source, std::string *output) {
    if (output == nullptr) return false;
    const std::string unresolved = "Unknown效果";
    const std::string translated = "[使用前]效果";
    size_t offset = 0;
    output->clear();
    output->reserve(source.size());
    while (offset < source.size()) {
        const size_t match = source.find(unresolved, offset);
        if (match == std::string::npos) {
            output->append(source, offset, std::string::npos);
            break;
        }
        output->append(source, offset, match - offset);
        output->append(translated);
        offset = match + unresolved.size();
    }
    return *output != source;
}

/**
 * The current Japanese localization data used by the container does not map
 * the translated [使用前] skill-tag key. Translate this one passive's token
 * before the game formatter consumes it; leaving square brackets would make
 * TextData_SkillTag perform the missing lookup again and emit "Unknown".
 */
bool repair_translated_skill_tag_placeholders(std::string *translation) {
    if (translation == nullptr ||
        translation->find("店内广播") == std::string::npos) {
        return false;
    }
    const std::string unresolved = "[使用前]";
    const std::string readable = "使用前";
    bool changed = false;
    size_t offset = 0;
    while ((offset = translation->find(unresolved, offset)) != std::string::npos) {
        translation->replace(offset, unresolved.size(), readable);
        offset += readable.size();
        changed = true;
    }
    return changed;
}

void rebuild_term_trie() {
    g_term_trie.clear();
    g_term_trie.emplace_back();
    for (const auto &entry : g_terms) {
        // 二进制与编译器都拦截非幂等扩展词，不能依赖邻域文本碰巧包含完整译文。
        if (entry.first != entry.second && entry.second.find(entry.first) != std::string::npos) continue;
        if (!is_usable_display_text(entry.first) ||
            !is_usable_display_text(entry.second)) {
            continue;
        }
        size_t node = 0;
        for (unsigned char byte : entry.first) {
            auto child = g_term_trie[node].children.find(byte);
            if (child == g_term_trie[node].children.end()) {
                size_t next = g_term_trie.size();
                g_term_trie[node].children[byte] = next;
                g_term_trie.emplace_back();
                node = next;
            } else {
                node = child->second;
            }
        }
        g_term_trie[node].source = &entry.first;
        g_term_trie[node].translation = &entry.second;
    }
}

void rebuild_keyword_name_trie() {
    g_keyword_name_trie.clear();
    g_keyword_name_trie.emplace_back();
    for (const auto &entry : g_keyword_name_index) {
        if (entry.first.empty() || entry.second.empty() ||
            entry.first == entry.second ||
            !is_usable_display_text(entry.first) ||
            !is_usable_display_text(entry.second)) {
            continue;
        }
        size_t node = 0;
        for (unsigned char byte : entry.first) {
            auto child = g_keyword_name_trie[node].children.find(byte);
            if (child == g_keyword_name_trie[node].children.end()) {
                size_t next = g_keyword_name_trie.size();
                g_keyword_name_trie[node].children[byte] = next;
                g_keyword_name_trie.emplace_back();
                node = next;
            } else {
                node = child->second;
            }
        }
        g_keyword_name_trie[node].source = &entry.first;
        g_keyword_name_trie[node].translation = &entry.second;
    }
}

/**
 * Skips invisible Unicode separators that a formatter may inject inside a
 * localized term for line-breaking or bidirectional text handling.
 *
 * @param source UTF-8 display string.
 * @param offset Byte offset at or after the candidate separator.
 * @return First byte after the separator, or the unchanged offset.
 */
size_t invisible_term_separator_end(const std::string &source, size_t offset) {
    if (offset >= source.size()) return offset;
    const unsigned char first = static_cast<unsigned char>(source[offset]);
    if (first == 0xc2 && offset + 1 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0xad) {
        return offset + 2;  // U+00AD SOFT HYPHEN
    }
    if (first == 0xc2 && offset + 1 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0x85) {
        return offset + 2;  // U+0085 NEXT LINE
    }
    if (first == 0xd8 && offset + 1 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0x9c) {
        return offset + 2;  // U+061C ARABIC LETTER MARK
    }
    if (first == 0xe1 && offset + 2 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0xa0 &&
        static_cast<unsigned char>(source[offset + 2]) == 0x8e) {
        return offset + 3;  // U+180E MONGOLIAN VOWEL SEPARATOR
    }
    if (first == 0xe2 && offset + 2 < source.size()) {
        const unsigned char second = static_cast<unsigned char>(source[offset + 1]);
        const unsigned char third = static_cast<unsigned char>(source[offset + 2]);
        if (second == 0x80 && (third == 0x8b || third == 0x8c || third == 0x8d ||
                               third == 0x8e || third == 0x8f)) {
            return offset + 3;  // ZWSP, ZWNJ, ZWJ and LRM/RLM
        }
        if (second == 0x80 && (third == 0xa8 || third == 0xa9)) {
            return offset + 3;  // U+2028 LINE SEPARATOR / U+2029 PARAGRAPH SEPARATOR
        }
        if (second == 0x80 && third >= 0xaa && third <= 0xae) {
            return offset + 3;  // U+202A..U+202E bidirectional controls
        }
        if (second == 0x80 && third == 0xaf) {
            return offset + 3;  // U+202F NARROW NO-BREAK SPACE
        }
        if (second == 0x81 && third >= 0xa0 && third <= 0xa4) {
            return offset + 3;  // U+2060..U+2064 invisible operators
        }
        if (second == 0x81 && third >= 0xa6 && third <= 0xaf) {
            return offset + 3;  // U+2066..U+206F isolate controls
        }
    }
    if (first == 0xef && offset + 2 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0xbb &&
        static_cast<unsigned char>(source[offset + 2]) == 0xbf) {
        return offset + 3;  // U+FEFF ZERO WIDTH NO-BREAK SPACE
    }
    return offset;
}

/**
 * Skips whitespace that the formatter may leave between characters of a
 * glossary name. The index compiler emits compact aliases for these names,
 * so the trie must traverse those aliases without copying formatting
 * whitespace into the translated term.
 */
size_t internal_term_separator_end(const std::string &source, size_t offset) {
    const size_t invisible_end = invisible_term_separator_end(source, offset);
    if (invisible_end != offset || offset >= source.size()) return invisible_end;

    const unsigned char first = static_cast<unsigned char>(source[offset]);
    if (first == ' ' || first == '\t' || first == '\n' || first == '\r') {
        return offset + 1;
    }
    if (first == 0xc2 && offset + 1 < source.size()) {
        const unsigned char second = static_cast<unsigned char>(source[offset + 1]);
        if (second == 0xa0) return offset + 2;  // U+00A0 NO-BREAK SPACE
    }
    if (first == 0xe1 && offset + 2 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0x9a &&
        static_cast<unsigned char>(source[offset + 2]) == 0x80) {
        return offset + 3;  // U+1680 OGHAM SPACE MARK
    }
    if (first == 0xe2 && offset + 2 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0x80) {
        const unsigned char third = static_cast<unsigned char>(source[offset + 2]);
        if (third >= 0x80 && third <= 0x8a) {
            return offset + 3;  // U+2000..U+200A Unicode spaces
        }
    }
    if (first == 0xe3 && offset + 2 < source.size() &&
        static_cast<unsigned char>(source[offset + 1]) == 0x80 &&
        static_cast<unsigned char>(source[offset + 2]) == 0x80) {
        return offset + 3;  // U+3000 IDEOGRAPHIC SPACE
    }
    return offset;
}

bool looks_like_translated_chinese_prose(const std::string &source) {
    if (source.empty() || contains_japanese_kana(source)) {
        return false;
    }
    const std::string visible = strip_tmp_control_tags_for_prose(source);
    // 仍包含未解析方括号标签（如 [戦闘開始時]）的文本继续交给术语表替换。
    size_t open_bracket = visible.find('[');
    while (open_bracket != std::string::npos) {
        size_t close_bracket = visible.find(']', open_bracket + 1);
        if (close_bracket != std::string::npos && close_bracket > open_bracket + 1) {
            return false;
        }
        open_bracket = visible.find('[', open_bracket + 1);
    }
    std::u16string utf16;
    if (!utf8_to_utf16(visible, &utf16)) {
        return false;
    }
    size_t cjk_count = 0;
    bool has_cn_prose_punctuation = false;
    for (char16_t character : utf16) {
        if (character >= 0x4e00 && character <= 0x9fff) {
            ++cjk_count;
        } else if (character == 0xff0c || character == 0x3002 ||
                   character == 0xff1b || character == 0x3001 ||
                   character == 0xff1a || character == 0xff08 ||
                   character == 0xff09) {
            has_cn_prose_punctuation = true;
        }
    }
    const bool has_link_tag = source.find("<link") != std::string::npos;
    return (cjk_count >= 4 && has_cn_prose_punctuation) ||
           cjk_count >= 8 ||
           (has_link_tag && cjk_count >= 4);
}

/**
 * 判断文本是否属于事件界面中“获得/失去 E.G.O 饰品或器物”的结果提示。
 *
 * 仅在这类极窄且无歧义的格式语境下，才允许内层 `<color>` 包裹的无假名纯汉字
 * 实体名（如第八章器物「銅銭」）做整段精确查表替换。
 */
bool is_event_reward_result_context(const std::string &source) {
    if (source.empty() || source.find("<link") != std::string::npos) {
        return false;
    }
    const std::string visible = strip_tmp_control_tags_for_prose(source);
    if (visible.find('\n') != std::string::npos || visible.find('\r') != std::string::npos) {
        return false;
    }
    std::u16string utf16;
    if (!utf8_to_utf16(visible, &utf16) || utf16.size() > 48) {
        return false;
    }
    if (visible.find("E.G.O饰品") != std::string::npos ||
        visible.find("器物") != std::string::npos) {
        return true;
    }
    const bool has_gain_or_lose =
            visible.find("获得") != std::string::npos ||
            visible.find("失去") != std::string::npos;
    return has_gain_or_lose && visible.find("枚") != std::string::npos;
}

bool match_ascii_ci(const std::string &source, size_t offset, const char *literal, size_t length) {
    if (offset + length > source.size()) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char a = static_cast<unsigned char>(source[offset + i]);
        unsigned char b = static_cast<unsigned char>(literal[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

/**
 * 针对嵌套或独立的最内层 `<color=...>SPAN</color>` 片段执行整段精确查表替换，
 * 保留外层样式与 `<color>` 标签字节不变。
 */
bool translate_colored_exact_spans(
        const std::string &source, std::string *output,
        const std::vector<limbus_translation_guard::ProtectedSpan> *protected_spans = nullptr) {
    if (output == nullptr || source.empty() ||
        (g_index.empty() && g_fallback_index.empty()) ||
        (source.find("<color") == std::string::npos &&
         source.find("<COLOR") == std::string::npos)) {
        return false;
    }
    const bool allow_no_kana = is_event_reward_result_context(source);
    output->clear();
    output->reserve(source.size());
    bool changed = false;
    for (size_t offset = 0; offset < source.size();) {
        if (source[offset] == '<' && offset + 6 < source.size() &&
            match_ascii_ci(source, offset, "<color", 6) &&
            (source[offset + 6] == '=' || source[offset + 6] == '>' ||
             source[offset + 6] == ' ' || source[offset + 6] == '\t')) {
            const size_t tag_end = source.find('>', offset + 6);
            if (tag_end != std::string::npos) {
                const size_t inner_begin = tag_end + 1;
                const size_t next_lt = source.find('<', inner_begin);
                size_t close_end = std::string::npos;
                if (next_lt != std::string::npos &&
                    match_ascii_ci(source, next_lt, "</color", 7)) {
                    size_t cursor = next_lt + 7;
                    while (cursor < source.size() &&
                           (source[cursor] == ' ' || source[cursor] == '\t')) {
                        ++cursor;
                    }
                    if (cursor < source.size() && source[cursor] == '>') {
                        close_end = cursor + 1;
                    }
                }
                if (close_end != std::string::npos && inner_begin < next_lt) {
                    bool overlaps_protected = false;
                    if (protected_spans != nullptr) {
                        for (const auto &span : *protected_spans) {
                            if (span.begin < next_lt && span.end > inner_begin) {
                                overlaps_protected = true;
                                break;
                            }
                        }
                    }
                    if (!overlaps_protected) {
                        auto is_span_space = [](char ch) {
                            return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
                        };
                        size_t core_begin = inner_begin;
                        while (core_begin < next_lt && is_span_space(source[core_begin])) {
                            ++core_begin;
                        }
                        size_t core_end = next_lt;
                        while (core_end > core_begin && is_span_space(source[core_end - 1])) {
                            --core_end;
                        }
                        if (core_begin < core_end) {
                            const std::string core =
                                    source.substr(core_begin, core_end - core_begin);
                            if (contains_japanese_kana(core) || allow_no_kana) {
                                std::string exact_translation;
                                auto exact = g_index.find(core);
                                if (exact != g_index.end()) {
                                    exact_translation = exact->second;
                                } else {
                                    auto fallback = g_fallback_index.find(core);
                                    if (fallback != g_fallback_index.end()) {
                                        exact_translation = fallback->second;
                                    }
                                }
                                if (!exact_translation.empty() &&
                                    exact_translation != core &&
                                    is_usable_display_text(exact_translation)) {
                                    output->append(source, offset, core_begin - offset);
                                    output->append(exact_translation);
                                    output->append(source, core_end, close_end - core_end);
                                    offset = close_end;
                                    changed = true;
                                    continue;
                                }
                            }
                        }
                    }
                }
                output->append(source, offset, tag_end - offset + 1);
                offset = tag_end + 1;
                continue;
            }
        }
        output->push_back(source[offset++]);
    }
    if (!changed) {
        output->clear();
        return false;
    }
    return true;
}

bool translate_embedded_terms(
        const std::string &source, std::string *output,
        const std::vector<limbus_translation_guard::ProtectedSpan> *protected_spans = nullptr,
        bool bracketed_only = false) {
    if (g_term_trie.size() <= 1 || looks_like_translated_chinese_prose(source)) {
        return false;
    }
    output->clear();
    output->reserve(source.size());
    bool changed = false;
    size_t protected_index = 0;
    for (size_t offset = 0; offset < source.size();) {
        const size_t separator_end = bracketed_only ? offset :
                                     invisible_term_separator_end(source, offset);
        if (separator_end != offset) {
            offset = separator_end;
            continue;
        }
        // 这些区间来自本次 formatter 已汉化的字段模板，参数区域仍继续查词。
        if (protected_spans != nullptr) {
            while (protected_index < protected_spans->size() &&
                   (*protected_spans)[protected_index].end <= offset) ++protected_index;
            if (protected_index < protected_spans->size()) {
                const auto &span = (*protected_spans)[protected_index];
                if (span.begin <= offset && offset < span.end) {
                    output->append(source, offset, span.end - offset);
                    offset = span.end;
                    continue;
                }
            }
        }
        // TMP rich-text markup is control data, not display text.  In
        // particular, an ASCII term such as "or" must never rewrite the tail
        // of <color> into <col或>, which makes TMP display the broken tag.
        if (source[offset] == '<') {
            size_t tag_end = source.find('>', offset + 1);
            if (tag_end != std::string::npos) {
                output->append(source, offset, tag_end - offset + 1);
                offset = tag_end + 1;
                continue;
            }
        }
        // 人名兜底后的普通正文可能已经是中文，只补完整的 [条件]。
        if (bracketed_only && source[offset] != '[') {
            output->push_back(source[offset++]);
            continue;
        }
        size_t node = 0;
        size_t best_end = offset;
        const std::string *best_source = nullptr;
        const std::string *best = nullptr;
        for (size_t cursor = offset; cursor < source.size();) {
            const size_t inner_separator_end =
                    node == 0 ? invisible_term_separator_end(source, cursor) :
                    internal_term_separator_end(source, cursor);
            if (inner_separator_end != cursor) {
                cursor = inner_separator_end;
                continue;
            }
            if (protected_spans != nullptr && protected_index < protected_spans->size() &&
                cursor >= (*protected_spans)[protected_index].begin) break;
            unsigned char byte = static_cast<unsigned char>(source[cursor]);
            auto child = g_term_trie[node].children.find(byte);
            if (child == g_term_trie[node].children.end()) break;
            node = child->second;
            if (g_term_trie[node].translation != nullptr &&
                (!bracketed_only || source[cursor] == ']')) {
                best_source = g_term_trie[node].source;
                best = g_term_trie[node].translation;
                best_end = cursor + 1;
            }
            ++cursor;
        }
        if (best != nullptr) {
            bool ascii_word = true;
            for (size_t index = offset; index < best_end; ++index) {
                unsigned char byte = static_cast<unsigned char>(source[index]);
                // 带方括号或标点的英文术语仍是 ASCII，不能让 [Binding]2 命中 [Binding]20。
                if (byte >= 0x80) {
                    ascii_word = false;
                    break;
                }
            }
            auto is_ascii_word_byte = [](unsigned char byte) {
                return (byte >= '0' && byte <= '9') ||
                       (byte >= 'A' && byte <= 'Z') ||
                       (byte >= 'a' && byte <= 'z') || byte == '_';
            };
            if (ascii_word &&
                ((offset > 0 && is_ascii_word_byte(
                        static_cast<unsigned char>(source[offset - 1]))) ||
                 (best_end < source.size() && is_ascii_word_byte(
                        static_cast<unsigned char>(source[best_end]))))) {
                best = nullptr;
            }
        }
        if (best != nullptr) {
            output->append(*best);
            offset = best_end;
            changed = changed || *best != *best_source;
        } else {
            output->push_back(source[offset++]);
        }
    }
    // 短术语只作为格式化后文本的补充通道。若替换后仍残留假名，说明当前文本
    // 只命中了局部词条；拒绝输出半中文半日文的碎片，等待完整映射或后续词表覆盖。
    if (changed && contains_japanese_kana(source) && contains_japanese_kana(*output)) {
        output->clear();
        return false;
    }
    return changed;
}

bool rich_text_ascii_space(char value) {
    return value == ' ' || value == '\t' || value == '\n' || value == '\r';
}

/**
 * Extracts the stable keyword ID from a TMP link opening tag.
 *
 * TMP renders both `<link="ID">` and `<link=ID>` forms. Keeping this parser
 * deliberately narrow avoids interpreting unrelated rich-text tags as links.
 */
bool parse_rich_text_link_id(const std::string &tag, std::string *keyword_id) {
    if (keyword_id == nullptr || tag.compare(0, 5, "<link") != 0) return false;
    size_t offset = 5;
    while (offset < tag.size() && rich_text_ascii_space(tag[offset])) ++offset;
    if (offset >= tag.size() || tag[offset] != '=') return false;
    ++offset;
    while (offset < tag.size() && rich_text_ascii_space(tag[offset])) ++offset;
    if (offset >= tag.size() || tag[offset] == '>') return false;

    size_t end = offset;
    const char quote = tag[offset];
    if (quote == '"' || quote == '\'') {
        ++offset;
        end = tag.find(quote, offset);
        if (end == std::string::npos) return false;
    } else {
        while (end < tag.size() && !rich_text_ascii_space(tag[end]) &&
               tag[end] != '>') {
            ++end;
        }
    }
    if (end <= offset) return false;
    keyword_id->assign(tag, offset, end - offset);
    return !keyword_id->empty();
}

/** Resolves exact and common path-prefixed keyword IDs against the generated alias index. */
const std::string *keyword_alias_for_rich_text_id(const std::string &keyword_id) {
    if (keyword_id.empty() || g_keyword_alias_index.empty()) return nullptr;
    auto exact = g_keyword_alias_index.find(keyword_id);
    if (exact != g_keyword_alias_index.end()) return &exact->second;

    const size_t separator = keyword_id.find_last_of("/:");
    if (separator != std::string::npos && separator + 1 < keyword_id.size()) {
        exact = g_keyword_alias_index.find(keyword_id.substr(separator + 1));
        if (exact != g_keyword_alias_index.end()) return &exact->second;
    }
    if (keyword_id.size() > 2 && keyword_id.front() == '[' &&
        keyword_id.back() == ']') {
        exact = g_keyword_alias_index.find(
                keyword_id.substr(1, keyword_id.size() - 2));
        if (exact != g_keyword_alias_index.end()) return &exact->second;
    }
    return nullptr;
}

/** Removes TMP markup and compact whitespace from the display text of one link. */
std::string compact_rich_text_visible_text(const std::string &source) {
    std::string visible;
    visible.reserve(source.size());
    for (size_t offset = 0; offset < source.size();) {
        if (source[offset] == '<') {
            const size_t end = source.find('>', offset + 1);
            if (end != std::string::npos) {
                offset = end + 1;
                continue;
            }
        }
        if (!rich_text_ascii_space(source[offset])) {
            visible.push_back(source[offset]);
        }
        ++offset;
    }
    return visible;
}

/**
 * Replaces the dominant visible text run inside one link.
 *
 * Nested color/style tags remain byte-for-byte intact. Longest-run selection
 * preserves separate icon glyphs when the game supplies them as another text
 * span, while still translating the complete keyword name in normal markup.
 */
bool replace_rich_text_link_visible_text(
        const std::string &source, const std::string &translation,
        std::string *output) {
    if (output == nullptr || translation.empty()) return false;
    size_t best_begin = std::string::npos;
    size_t best_end = std::string::npos;
    size_t best_score = 0;
    for (size_t offset = 0; offset < source.size();) {
        if (source[offset] == '<') {
            const size_t end = source.find('>', offset + 1);
            if (end != std::string::npos) {
                offset = end + 1;
                continue;
            }
        }
        size_t end = source.find('<', offset);
        if (end == std::string::npos) end = source.size();
        size_t score = 0;
        for (size_t cursor = offset; cursor < end; ++cursor) {
            if (!rich_text_ascii_space(source[cursor])) ++score;
        }
        if (score > best_score) {
            best_begin = offset;
            best_end = end;
            best_score = score;
        }
        offset = end;
    }
    if (best_begin == std::string::npos || best_score == 0) return false;

    size_t core_begin = best_begin;
    while (core_begin < best_end && rich_text_ascii_space(source[core_begin])) {
        ++core_begin;
    }
    size_t core_end = best_end;
    while (core_end > core_begin && rich_text_ascii_space(source[core_end - 1])) {
        --core_end;
    }
    output->assign(source, 0, core_begin);
    output->append(translation);
    output->append(source, core_end, std::string::npos);
    return true;
}

/**
 * Replaces visible keyword names in TMP rich text.
 *
 * The stable `<link>` ID is the primary lookup key. This avoids depending on a
 * complete Japanese-name trie and prevents one unresolved link from rolling the
 * entire paragraph back to Japanese. Every tag remains byte-for-byte intact, so
 * click targets, color and style markup are preserved.
 */
bool translate_rich_text_keyword_names(
        const std::string &source, std::string *output) {
    if (output == nullptr || source.empty() ||
        source.find("<link") == std::string::npos ||
        (g_keyword_alias_index.empty() && g_keyword_name_trie.size() <= 1)) {
        return false;
    }
    output->clear();
    output->reserve(source.size());
    bool changed = false;
    size_t tag_count = 0;
    size_t link_count = 0;
    size_t id_hits = 0;
    size_t name_hits = 0;
    size_t unresolved_links = 0;
    for (size_t offset = 0; offset < source.size();) {
        if (source[offset] != '<') {
            output->push_back(source[offset++]);
            continue;
        }
        const size_t tag_end = source.find('>', offset + 1);
        if (tag_end == std::string::npos) {
            output->push_back(source[offset++]);
            continue;
        }
        const std::string opening_tag = source.substr(offset, tag_end - offset + 1);
        std::string keyword_id;
        const bool is_link = parse_rich_text_link_id(opening_tag, &keyword_id);
        if (!is_link) {
            output->append(opening_tag);
            offset = tag_end + 1;
            ++tag_count;
            continue;
        }

        ++tag_count;
        ++link_count;
        const size_t closing = source.find("</link>", tag_end + 1);
        if (closing == std::string::npos) {
            output->append(opening_tag);
            offset = tag_end + 1;
            ++unresolved_links;
            continue;
        }

        const std::string inner =
                source.substr(tag_end + 1, closing - tag_end - 1);
        const std::string *translation = keyword_alias_for_rich_text_id(keyword_id);
        bool used_id = translation != nullptr;
        std::string fallback_translation;
        if (translation == nullptr && g_keyword_name_trie.size() > 1) {
            const std::string visible = compact_rich_text_visible_text(inner);
            auto exact = g_keyword_name_index.find(visible);
            if (exact != g_keyword_name_index.end()) {
                fallback_translation = exact->second;
                translation = &fallback_translation;
            }
        }

        std::string localized_inner;
        if (translation != nullptr && is_usable_display_text(*translation) &&
            replace_rich_text_link_visible_text(inner, *translation, &localized_inner)) {
            output->append(opening_tag);
            output->append(localized_inner);
            output->append("</link>");
            changed = true;
            if (used_id) ++id_hits;
            else ++name_hits;
        } else {
            output->append(source, offset, closing + 7 - offset);
            ++unresolved_links;
        }
        offset = closing + 7;
        tag_count += 1;
    }

    if (!changed) {
        if (unresolved_links > 0) {
            uint64_t misses = g_rich_text_keyword_misses.fetch_add(
                    1, std::memory_order_relaxed) + 1;
            if (misses <= 20 || misses % 250 == 0) {
                LT_LOGI("TMP rich-text keyword names unresolved misses=%llu links=%zu "
                        "aliasIndex=%zu names=%zu",
                        static_cast<unsigned long long>(misses), link_count,
                        g_keyword_alias_index.size(), g_keyword_name_index.size());
            }
        }
        output->clear();
        return false;
    }

    uint64_t hits = g_rich_text_keyword_hits.fetch_add(
            1, std::memory_order_relaxed) + 1;
    uint64_t diagnostics = g_rich_text_keyword_diagnostics.fetch_add(
            1, std::memory_order_relaxed) + 1;
    if (diagnostics <= 20 || hits % 250 == 0) {
        LT_LOGI("TMP rich-text keyword names translated hits=%llu tags=%zu links=%zu "
                "id=%zu name=%zu unresolved=%zu kana=%d chars=%zu->%zu",
                static_cast<unsigned long long>(hits), tag_count, link_count,
                id_hits, name_hits, unresolved_links,
                contains_japanese_kana(*output) ? 1 : 0,
                source.size(), output->size());
    }
    return true;
}

bool strip_line_height_tags(const std::string &source, std::string *output) {
    output->clear();
    output->reserve(source.size());
    bool changed = false;
    for (size_t offset = 0; offset < source.size();) {
        if (source.compare(offset, 13, "<line-height=") == 0) {
            size_t end = source.find('>', offset + 13);
            if (end != std::string::npos) {
                const std::string tag = source.substr(offset, end - offset + 1);
                if (tag != "<line-height=170%>" && tag != "<line-height=100%>") {
                    // 混入其他布局时拒绝本次归一化，保留整段原始结构供常规匹配处理。
                    *output = source;
                    return false;
                }
                offset = end + 1;
                changed = true;
                continue;
            }
        }
        output->push_back(source[offset++]);
    }
    return changed;
}

bool rich_text_control_tag_end(
        const std::string &source, size_t offset, size_t *tag_end) {
    if (tag_end == nullptr || offset >= source.size() || source[offset] != '<') {
        return false;
    }
    const size_t end = source.find('>', offset + 1);
    if (end == std::string::npos) return false;
    size_t name = offset + 1;
    if (name < end && source[name] == '/') ++name;
    size_t name_end = name;
    while (name_end < end &&
           ((source[name_end] >= 'a' && source[name_end] <= 'z') ||
            (source[name_end] >= 'A' && source[name_end] <= 'Z') ||
            source[name_end] == '-')) {
        ++name_end;
    }
    if (name_end == name || name_end > end) return false;
    const char boundary = source[name_end];
    if (boundary != '=' && boundary != '>' && boundary != ' ' &&
        boundary != '/' && boundary != '\t') {
        return false;
    }
    *tag_end = end;
    return true;
}

/** Removes TMP display-control tags while retaining all visible characters. */
std::string canonicalize_rich_text_for_lookup(const std::string &source) {
    std::string output;
    output.reserve(source.size());
    for (size_t offset = 0; offset < source.size();) {
        // Discard RubyTMP superscript readings: <voffset=...>...</voffset>
        // along with their tags so only the base kanji/character remains.
        if (source.compare(offset, 9, "<voffset=") == 0) {
            const size_t voffset_close = source.find("</voffset>", offset + 9);
            if (voffset_close != std::string::npos) {
                offset = voffset_close + 10;
                continue;
            }
        }
        size_t tag_end = 0;
        if (rich_text_control_tag_end(source, offset, &tag_end)) {
            offset = tag_end + 1;
            continue;
        }
        output.push_back(source[offset++]);
    }
    return output;
}

std::string compact_rich_text_lookup_key(const std::string &source) {
    std::string compact;
    compact.reserve(source.size());
    for (size_t offset = 0; offset < source.size();) {
        const size_t separator_end = invisible_term_separator_end(source, offset);
        if (separator_end != offset) {
            offset = separator_end;
            continue;
        }
        if (!rich_text_ascii_space(source[offset])) compact.push_back(source[offset]);
        ++offset;
    }
    return compact;
}

/**
 * Builds a conflict-safe canonical index from translations whose source
 * contains TMP markup. Hidden ruby readings are discarded with their tags;
 * the visible base character remains part of the key.
 */
void rebuild_rich_text_canonical_index() {
    g_rich_text_canonical_index.clear();
    std::unordered_set<std::string> conflicts;
    std::unordered_set<std::string> primary_locked;
    auto ingest_canonical = [&](const std::unordered_map<std::string, std::string> &src_map,
                                bool is_primary) {
        for (const auto &entry : src_map) {
            const std::string visible =
                    canonicalize_rich_text_for_lookup(entry.first);
            const std::string canonical = compact_rich_text_lookup_key(visible);
            if (canonical.empty() || canonical == entry.first ||
                conflicts.find(canonical) != conflicts.end()) {
                continue;
            }
            if (!is_primary && primary_locked.find(canonical) != primary_locked.end()) {
                continue;
            }
            auto existing = g_rich_text_canonical_index.find(canonical);
            if (existing == g_rich_text_canonical_index.end()) {
                g_rich_text_canonical_index.emplace(canonical, entry.second);
                if (is_primary) primary_locked.insert(canonical);
            } else if (existing->second != entry.second) {
                // 主词典与回退索引中若仅包有不同颜色等富文本外壳而正文相同，不视作冲突。
                const std::string existing_plain =
                        canonicalize_rich_text_for_lookup(existing->second);
                const std::string incoming_plain =
                        canonicalize_rich_text_for_lookup(entry.second);
                if (existing_plain != incoming_plain) {
                    g_rich_text_canonical_index.erase(existing);
                    primary_locked.erase(canonical);
                    conflicts.insert(canonical);
                }
            }
        }
    };
    ingest_canonical(g_index, true);
    ingest_canonical(g_fallback_index, false);
}

std::string apply_dante_line_height(const std::string &translation) {
    std::string output;
    output.reserve(translation.size() + 64);
    for (size_t offset = 0; offset < translation.size(); ++offset) {
        if (translation[offset] != '\n') {
            output.push_back(translation[offset]);
            continue;
        }
        output += "<line-height=170%>\n";
        if (offset + 1 < translation.size() && translation[offset + 1] == '-') {
            output.push_back('-');
            output += "<line-height=100%>";
            ++offset;
        } else {
            output += "<line-height=100%>";
        }
    }
    return output;
}

std::string apply_uniform_line_height(const std::string &text, int32_t percentage) {
    if (text.empty() || text.find("<line-height=") != std::string::npos) {
        return text;
    }
    // 从文本起点开启统一行高且不在中途重置为 100%，确保显式换行与 TMP 自动折行
    // （如未预料的超宽词条）均遵守同一行距，彻底杜绝负 lineSpacing 控件上下行重叠。
    std::string output;
    output.reserve(text.size() + 24);
    output += "<line-height=";
    output += std::to_string(percentage);
    output += "%>";
    output += text;
    return output;
}

float personality_title_character_width(uint32_t codepoint) {
    // 按更纱黑体实际渲染占位估算：汉字=1.0，大写拉丁约0.62，小写/数字约0.52，
    // 西里尔字母约0.60，空格约0.30，窄标点(.:-·：)约0.32。
    if (codepoint == ' ') return 0.30f;
    if (codepoint == '.' || codepoint == ':' || codepoint == '-' ||
        codepoint == 0x00b7 /* · */ || codepoint == 0xff1a /* ： */) {
        return 0.32f;
    }
    if (codepoint >= 'A' && codepoint <= 'Z') return 0.62f;
    if ((codepoint >= 'a' && codepoint <= 'z') ||
        (codepoint >= '0' && codepoint <= '9')) {
        return 0.52f;
    }
    if (codepoint <= 0x7f) return 0.50f;
    if (codepoint >= 0x0400 && codepoint <= 0x04ff) return 0.60f;
    return 1.0f;
}

std::vector<std::string> split_utf8_codepoints(const std::string &text) {
    std::vector<std::string> codepoints;
    for (size_t offset = 0; offset < text.size();) {
        unsigned char lead = static_cast<unsigned char>(text[offset]);
        size_t length = 1;
        if ((lead & 0xe0) == 0xc0) length = 2;
        else if ((lead & 0xf0) == 0xe0) length = 3;
        else if ((lead & 0xf8) == 0xf0) length = 4;
        if (offset + length > text.size()) length = 1;
        codepoints.emplace_back(text.substr(offset, length));
        offset += length;
    }
    return codepoints;
}

uint32_t first_utf8_codepoint(const std::string &text) {
    if (text.empty()) return 0;
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(text.data());
    if ((bytes[0] & 0x80) == 0) return bytes[0];
    if ((bytes[0] & 0xe0) == 0xc0 && text.size() >= 2) {
        return ((bytes[0] & 0x1f) << 6) | (bytes[1] & 0x3f);
    }
    if ((bytes[0] & 0xf0) == 0xe0 && text.size() >= 3) {
        return ((bytes[0] & 0x0f) << 12) | ((bytes[1] & 0x3f) << 6) |
               (bytes[2] & 0x3f);
    }
    if ((bytes[0] & 0xf8) == 0xf0 && text.size() >= 4) {
        return ((bytes[0] & 0x07) << 18) | ((bytes[1] & 0x3f) << 12) |
               ((bytes[2] & 0x3f) << 6) | (bytes[3] & 0x3f);
    }
    return bytes[0];
}

float measure_personality_title_width(const std::string &line) {
    float total_width = 0.0f;
    for (const std::string &codepoint : split_utf8_codepoints(line)) {
        total_width += personality_title_character_width(first_utf8_codepoint(codepoint));
    }
    return total_width;
}

std::string trim_ascii_spaces(const std::string &text) {
    size_t start = 0;
    while (start < text.size() && text[start] == ' ') ++start;
    size_t end = text.size();
    while (end > start && text[end - 1] == ' ') --end;
    return text.substr(start, end - start);
}

constexpr float kPersonalityCardSingleLineMaxWidth = 6.30f;
constexpr float kPersonalityCardTargetFitWidth = 6.20f;
constexpr float kPersonalityCardSpaceSplitThreshold = 8.00f;

std::vector<std::string> wrap_personality_title_line(const std::string &line,
                                                     float maximum_width) {
    if (line.find("<size=") != std::string::npos ||
        line.find("<line-height=") != std::string::npos) {
        return {line};
    }
    float total_width = measure_personality_title_width(line);
    // 中英混排前缀（如「脑叶公司E.G.O::」）在超宽且无空格时，于 E.G.O 前自然断行，
    // 保持标准字号并排成工整三行（脑叶公司 / E.G.O:: / 人格名）。
    const size_t ego_pos = line.find("E.G.O");
    if (ego_pos != std::string::npos && ego_pos > 0 && line[ego_pos - 1] != ' ' &&
        total_width > kPersonalityCardSingleLineMaxWidth) {
        std::string left = trim_ascii_spaces(line.substr(0, ego_pos));
        std::string right = trim_ascii_spaces(line.substr(ego_pos));
        if (!left.empty() && !right.empty()) {
            return {left, right};
        }
    }
    // 汉化包分行拥有最高优先级：仅当超长多词行超过拆分阈值且含空格时在空格处拆行，
    // 避免将两行临界词条（如「黑派 3F 广播室」）强行拆成三行或拆断汉字。
    if (total_width <= maximum_width || line.find(' ') == std::string::npos) {
        return {line};
    }
    std::vector<std::string> result;
    std::vector<std::string> codepoints = split_utf8_codepoints(line);
    size_t start = 0;
    while (start < codepoints.size()) {
        float width = 0.0f;
        size_t end = start;
        size_t last_space = std::string::npos;
        while (end < codepoints.size()) {
            uint32_t codepoint = first_utf8_codepoint(codepoints[end]);
            float next_width = personality_title_character_width(codepoint);
            if (end > start && width + next_width > maximum_width) break;
            width += next_width;
            if (codepoint == ' ') last_space = end;
            ++end;
        }
        if (end < codepoints.size() && last_space != std::string::npos && last_space > start) {
            end = last_space;
        } else if (end < codepoints.size()) {
            // 当前剩余片段找不到可用空格时保留整段，不在汉字中间制造新换行。
            end = codepoints.size();
        }
        std::string wrapped;
        for (size_t index = start; index < end; ++index) wrapped += codepoints[index];
        while (!wrapped.empty() && wrapped.back() == ' ') wrapped.pop_back();
        if (!wrapped.empty()) result.push_back(wrapped);
        start = end;
        while (start < codepoints.size() && codepoints[start] == " ") ++start;
    }
    if (result.empty()) result.push_back(line);
    return result;
}

std::string fit_personality_title_segment_width(const std::string &segment) {
    if (segment.empty() || segment.find("<size=") != std::string::npos) {
        return segment;
    }
    const float segment_width = measure_personality_title_width(segment);
    if (segment_width <= kPersonalityCardSingleLineMaxWidth) {
        return segment;
    }
    // 拆分后仍略超 230px 卡宽的行（如「瓦吉特 先锋三队」「清扫人员 - CCA」），
    // 对该行按比例做轻量微缩，防止掉出孤立单字或挤成四行。
    int32_t percentage = static_cast<int32_t>(
            (kPersonalityCardTargetFitWidth / segment_width) * 100.0f);
    if (percentage < 75) percentage = 75;
    if (percentage > 95) percentage = 95;
    return "<size=" + std::to_string(percentage) + "%>" + segment + "</size>";
}

std::string reflow_personality_title(const std::string &text, size_t *line_count) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        std::string line = text.substr(start, end == std::string::npos ?
                std::string::npos : end - start);
        // 先按 E.G.O 边界与多词上限（8.0f）拆分，再对仍超出实机单行极限（6.3f）的
        // 完整词组行包裹局部 <size=XX%> 微缩，确保既不断词也不溢出。
        std::vector<std::string> wrapped =
                wrap_personality_title_line(line, kPersonalityCardSpaceSplitThreshold);
        for (const std::string &segment : wrapped) {
            lines.push_back(fit_personality_title_segment_width(segment));
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (line_count != nullptr) *line_count = lines.size();
    std::string output;
    for (size_t index = 0; index < lines.size(); ++index) {
        if (index > 0) output.push_back('\n');
        output += lines[index];
    }
    return output;
}

/** 为当前 formatter 保存已汉化字段模板，离开调用栈即丢弃，避免跨页面内容碰撞。 */
struct FormatterTranslationScope;
bool is_translation_owned_string(void *text);
thread_local FormatterTranslationScope *g_formatter_translation_scope = nullptr;
struct FormatterTranslationScope {
    FormatterTranslationScope *previous = g_formatter_translation_scope;
    std::vector<std::string> templates;
    std::string result;
    size_t bytes = 0;
    bool truncated = false;
    bool result_incomplete = false;

    // 每层 formatter 独立收集字段，嵌套返回后恢复上层，不共享其他线程的参数。
    FormatterTranslationScope() { g_formatter_translation_scope = this; }
    ~FormatterTranslationScope();
};

/** 仅记录接管层已经产生的字段值，供同一 formatter 的字面区间保护使用。 */
void remember_formatter_translation(const std::string &text) {
    auto *scope = g_formatter_translation_scope;
    if (scope == nullptr || text.empty()) return;
    if (text.size() > 64 * 1024 || scope->templates.size() >= 256 ||
        scope->bytes + text.size() > 256 * 1024) {
        scope->truncated = true;
        return;
    }
    if (std::find(scope->templates.begin(), scope->templates.end(), text) == scope->templates.end()) {
        scope->templates.push_back(text);
        scope->bytes += text.size();
    }
}

FormatterTranslationScope::~FormatterTranslationScope() {
    g_formatter_translation_scope = previous;
    // 只把子 formatter 的最终返回值交给上层参数，不泄漏子对象的其他私有字段模板。
    if (!result.empty()) remember_formatter_translation(result);
    if (result_incomplete && previous != nullptr) previous->truncated = true;
}

/** 记录本层最终返回给上层的已译值，参数复制成新字符串后仍能在同一调用链保留来源。 */
void remember_formatter_result(FormatterTranslationScope *scope, void *text) {
    if (scope == nullptr || !is_translation_owned_string(text)) return;
    int32_t length = g_string_length(text);
    if (length >= 0 && length <= 65536) {
        utf16_to_utf8(g_string_chars(text), length, &scope->result);
    } else {
        scope->result_incomplete = true;
    }
}

/** 检查弱句柄当前仍指向同一个活对象，旧地址被 GC 复用时不能跳过新的日文字符串。 */
bool is_translation_owned_string(void *text) {
    if (text == nullptr || g_gchandle_get_target == nullptr) return false;
    pthread_mutex_lock(&g_font_state_lock);
    auto found = g_translated_string_origins.find(text);
    bool owned = found != g_translated_string_origins.end() &&
            g_gchandle_get_target(found->second) == text;
    if (found != g_translated_string_origins.end() && !owned) g_translated_string_origins.erase(found);
    pthread_mutex_unlock(&g_font_state_lock);
    return owned;
}

/** 登记新建译文的弱来源；只回收失效句柄，所有凭据存活并满额时拒绝发布新译文。 */
bool remember_translation_owned_string(void *text, size_t capacity = kMaxTranslatedOrigins) {
    if (text == nullptr || g_gchandle_new_weakref == nullptr ||
        g_gchandle_get_target == nullptr || g_gchandle_free == nullptr) return false;
    uintptr_t handle = g_gchandle_new_weakref(text, false);
    if (handle == 0) return false;
    pthread_mutex_lock(&g_font_state_lock);
    // 每次增量扫描少量弱凭据；只回收已被 GC 收走的对象，不淘汰仍存活的原地汉化字段。
    size_t scans = std::min<size_t>(32, g_translated_origin_slots.size());
    if (g_translated_origin_slots.size() >= capacity && g_free_translated_origin_slots.empty()) {
        scans = g_translated_origin_slots.size();
    }
    for (size_t index = 0; index < scans && !g_translated_origin_slots.empty(); ++index) {
        size_t position = g_translated_origin_cursor++ % g_translated_origin_slots.size();
        auto &candidate = g_translated_origin_slots[position];
        if (candidate.handle == 0 || g_gchandle_get_target(candidate.handle) != nullptr) continue;
        auto old = g_translated_string_origins.find(candidate.object);
        if (old != g_translated_string_origins.end() && old->second == candidate.handle) {
            g_translated_string_origins.erase(old);
        }
        g_gchandle_free(candidate.handle);
        candidate.object = nullptr;
        candidate.handle = 0;
        g_free_translated_origin_slots.push_back(position);
    }
    size_t position = 0;
    if (!g_free_translated_origin_slots.empty()) {
        position = g_free_translated_origin_slots.back();
        g_free_translated_origin_slots.pop_back();
    } else if (g_translated_origin_slots.size() < capacity) {
        position = g_translated_origin_slots.size();
        g_translated_origin_slots.emplace_back();
    } else {
        // 所有凭据都存活且达到固定上限时，宁可保留本次原文，也不能发布失去来源的中文。
        g_gchandle_free(handle);
        pthread_mutex_unlock(&g_font_state_lock);
        return false;
    }
    auto &slot = g_translated_origin_slots[position];
    // 容器 native 使用 C++11；带默认成员值的类型不能按聚合列表赋值。
    slot.object = text;
    slot.handle = handle;
    g_translated_string_origins[text] = handle;
    pthread_mutex_unlock(&g_font_state_lock);
    return true;
}

/** 独立审计隔离每条探针的来源状态；生产中的弱缓存自然按上限淘汰。 */
void clear_translation_owned_strings() {
    pthread_mutex_lock(&g_font_state_lock);
    for (auto &slot : g_translated_origin_slots) {
        if (slot.handle != 0 && g_gchandle_free != nullptr) g_gchandle_free(slot.handle);
        slot.object = nullptr;
        slot.handle = 0;
    }
    g_translated_origin_cursor = 0;
    g_translated_origin_slots.clear();
    g_free_translated_origin_slots.clear();
    g_translated_string_origins.clear();
    pthread_mutex_unlock(&g_font_state_lock);
}

/** Identifies the small set of user-reported strings without logging general UI text. */
const char *known_text_probe_kind(const std::string &source) {
    if (source ==
        "E.G.Oに侵蝕された囚人は、敵味方を区別せずに攻撃しますのでご注意ください。" ||
        source == "被E.G.O侵蚀的罪人会无差别地进行攻击，请多加留意。") {
        return "battle-hint-id-7";
    }
    if (source == "探査終了報酬" || source == "探索结束奖励") {
        return "mirror-finished-title";
    }
    if (source == "ウィークリー追加報酬" || source == "每周加成") {
        return "mirror-weekly-bonus";
    }
    if (source == "受け取り拒否" || source == "放弃奖励") {
        return "mirror-give-up";
    }
    if (source == "管理人経験値" || source == "经理经验值") {
        return "mirror-manager-exp";
    }
    if (source == "受け取り" || source == "受取" || source == "领取") {
        return "mirror-claim";
    }
    return nullptr;
}

bool is_mirror_dungeon_reward_control(
        const std::string &component_name,
        const std::string &parent_name,
        const std::string &text = std::string()) {
    if ((component_name == "TilteText" && parent_name == "Title") ||
        (component_name == "[Text]AdditionalRewardLabel" && parent_name == "[Rect]Upper") ||
        (component_name == "[Text]Text" && parent_name == "[Button]Cancel") ||
        (component_name == "[Text]Text" && (parent_name == "[Button]Ok" || parent_name == "[Button]Confirm" || parent_name == "[Button]Receive" || parent_name == "[Button]Claim")) ||
        (component_name == "[Text]Label" && parent_name == "[Rect]Exp") ||
        component_name == "[Text]AdditionalRewardLabel") {
        return true;
    }
    if (parent_name.find("MirrorDungeon") != std::string::npos ||
        parent_name.find("DungeonReward") != std::string::npos ||
        parent_name.find("ClearResult") != std::string::npos ||
        parent_name.find("Cancel") != std::string::npos ||
        parent_name.find("Upper") != std::string::npos ||
        parent_name.find("Exp") != std::string::npos ||
        component_name.find("AdditionalReward") != std::string::npos ||
        component_name.find("ClearReward") != std::string::npos) {
        return true;
    }
    if (!text.empty()) {
        static const char *const keywords[] = {
                "探査終了報酬", "探索结束奖励",
                "ウィークリー追加報酬", "每周加成",
                "受け取り拒否", "放弃奖励",
                "受け取り", "受取", "领取",
                "管理人経験値", "经理经验值",
                "投影度",
                "追加報酬", "额外奖励",
                "クリア報酬", "通关奖励",
                "困難難易度", "困难难度",
                "ガラス窓", "玻璃窗", "硝子窓"
        };
        for (const char *kw : keywords) {
            if (text.find(kw) != std::string::npos) return true;
        }
    }
    return false;
}

bool is_tracked_mirror_result_control(
        const char *kind, const std::string &component_name,
        const std::string &parent_name) {
    if (kind == nullptr) return false;
    const std::string label(kind);
    if (label == "mirror-finished-title") {
        return component_name == "TilteText" && parent_name == "Title";
    }
    if (label == "mirror-weekly-bonus") {
        return component_name == "[Text]AdditionalRewardLabel" &&
                parent_name == "[Rect]Upper";
    }
    if (label == "mirror-give-up") {
        return component_name == "[Text]Text" &&
                parent_name == "[Button]Cancel";
    }
    if (label == "mirror-manager-exp") {
        return component_name == "[Text]Label" &&
                parent_name == "[Rect]Exp";
    }
    if (label == "mirror-claim") {
        return (component_name == "[Text]Text" && (parent_name == "[Button]Ok" || parent_name == "[Button]Confirm" || parent_name == "[Button]Receive" || parent_name == "[Button]Claim")) ||
               parent_name.find("Ok") != std::string::npos ||
               parent_name.find("Claim") != std::string::npos;
    }
    return false;
}

void log_known_text_probe(
        const char *kind, const char *stage, const std::string &source,
        const std::string &result, bool translated, bool incomplete,
        size_t template_count) {
    if (kind == nullptr || stage == nullptr) return;
    static std::atomic<uint64_t> probes{0};
    uint64_t hit = probes.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hit > 160) return;
    LT_LOGI("Known text probe kind=%s stage=%s translated=%d incomplete=%d"
            " templates=%zu sourceChars=%zu resultChars=%zu source=%s result=%s",
            kind, stage, translated ? 1 : 0, incomplete ? 1 : 0,
            template_count, source.size(), result.size(),
            source.c_str(), result.c_str());
}

bool translate_exact_ui_text(const std::string &source, std::string *translation);

/**
 * Translates a formatter-composed value line by line when every non-empty line
 * has its own authoritative full-text translation. This covers labels joined to
 * descriptions with newlines without allowing short-term substitutions inside
 * arbitrary sentences.
 */
std::string replace_all_substrings(const std::string &input,
                                   const std::string &needle,
                                   const std::string &replacement,
                                   bool skip_tag_attributes = false) {
    if (needle.empty()) return input;
    std::string output;
    output.reserve(input.size());
    size_t start = 0;
    size_t tag = skip_tag_attributes ? input.find('<') : std::string::npos;
    while (true) {
        size_t pos = input.find(needle, start);
        if (pos == std::string::npos) {
            output.append(input, start, std::string::npos);
            break;
        }
        // 人名也可能出现在 link ID 或 sprite 属性中，不能改变点击目标或图标。
        bool in_tag = false;
        while (tag < pos) {
            if (static_cast<unsigned char>(input[tag + 1]) >= 0x80) {
                tag = input.find('<', tag + 1);
                continue;
            }
            const size_t end = input.find('>', tag + 1);
            tag = end == std::string::npos ? end : input.find('<', end + 1);
            if (end != std::string::npos && end >= pos) {
                output.append(input, start, end + 1 - start);
                start = end + 1;
                in_tag = true;
                break;
            }
        }
        if (in_tag) continue;
        output.append(input, start, pos - start);
        output.append(replacement);
        start = pos + needle.size();
    }
    return output;
}

bool lookup_template_translation(const std::string &template_candidate,
                                 const std::string &zh_sinner,
                                 std::string *translated) {
    auto exact = g_index.find(template_candidate);
    if (exact != g_index.end()) {
        *translated = replace_all_substrings(exact->second, "{0}", zh_sinner);
        return true;
    }
    auto fallback = g_fallback_index.find(template_candidate);
    if (fallback != g_fallback_index.end()) {
        *translated = replace_all_substrings(fallback->second, "{0}", zh_sinner);
        return true;
    }
    return false;
}

bool translate_story_theater_compound_title(const std::string &source,
                                           std::string *translated) {
    if (translated == nullptr || source.empty()) return false;

    // 检查是否存在确认弹窗包装（如 "要查看\n{0}吗？"）
    std::string prefix_wrap;
    std::string suffix_wrap;
    std::string inner = source;
    if (inner.rfind("要查看\n", 0) == 0 && inner.size() >= 16 &&
        inner.compare(inner.size() - 6, 6, "吗？") == 0) {
        prefix_wrap = "要查看\n";
        suffix_wrap = "吗？";
        inner = inner.substr(10, inner.size() - 16);
    }

    struct SinnerNamePair {
        const char *jp;
        const char *zh;
    };
    static const SinnerNamePair kSinnerNames[] = {
            {"ドンキホーテ", "堂吉诃德"},
            {"ヒースクリフ", "希斯克利夫"},
            {"イシュメール", "以实玛利"},
            {"ジア・シーチュン", "贾惜春"},
            {"ファウスト", "浮士德"},
            {"シンクレア", "辛克莱"},
            {"ウーティス", "奥提斯"},
            {"グレゴール", "格里高尔"},
            {"ムルソー", "默尔索"},
            {"ロージャ", "罗佳"},
            {"イサン", "李箱"},
            {"ホンル", "鸿璐"},
            {"良秀", "良秀"},
    };

    static const char *const kStorySuffixes[] = {
            "的故事", "の物語", "の話"
    };

    static const char *const kSeparators[] = {
            ", ", ", \n", ",\n", ",", "，", "、"
    };

    for (const SinnerNamePair &pair : kSinnerNames) {
        const char *const candidates[] = {pair.jp, pair.zh};
        for (const char *sinner : candidates) {
            for (const char *suffix : kStorySuffixes) {
                const std::string sinner_suffix = std::string(sinner) + suffix;
                const size_t pos = inner.rfind(sinner_suffix);
                if (pos == std::string::npos || pos + sinner_suffix.size() != inner.size()) {
                    continue;
                }
                for (const char *sep : kSeparators) {
                    const size_t sep_len = strlen(sep);
                    if (pos >= sep_len && inner.compare(pos - sep_len, sep_len, sep) == 0) {
                        std::string raw_title = inner.substr(0, pos - sep_len);
                        while (!raw_title.empty() &&
                               (raw_title.front() == ' ' || raw_title.front() == '\n' || raw_title.front() == '\r')) {
                            raw_title.erase(raw_title.begin());
                        }
                        while (!raw_title.empty() &&
                               (raw_title.back() == ' ' || raw_title.back() == '\n' || raw_title.back() == '\r')) {
                            raw_title.pop_back();
                        }
                        if (raw_title.empty()) continue;

                        std::string zh_title;
                        auto try_lookup = [&](const std::string &cand) -> bool {
                            if (cand.empty()) return false;
                            auto it = g_index.find(cand);
                            if (it != g_index.end()) { zh_title = it->second; return true; }
                            auto it_f = g_fallback_index.find(cand);
                            if (it_f != g_fallback_index.end()) { zh_title = it_f->second; return true; }
                            return false;
                        };

                        bool found = try_lookup(raw_title);
                        if (!found) {
                            // 移除内部由于 UI 宽度自动折行插入的 \n 换行符
                            std::string compact_folded = raw_title;
                            compact_folded.erase(
                                    std::remove(compact_folded.begin(), compact_folded.end(), '\n'),
                                    compact_folded.end());
                            found = try_lookup(compact_folded);
                            if (!found) {
                                std::string spaced_folded = raw_title;
                                std::replace(spaced_folded.begin(), spaced_folded.end(), '\n', ' ');
                                found = try_lookup(spaced_folded);
                            }
                            if (!found) {
                                // 尝试将空格反向转换为 \n（匹配数据表中原生的两行头衔）
                                for (size_t si = 0; si < compact_folded.size(); ++si) {
                                    if (compact_folded[si] == ' ') {
                                        std::string nl_cand = compact_folded;
                                        nl_cand[si] = '\n';
                                        found = try_lookup(nl_cand);
                                        if (found) break;
                                    }
                                }
                            }
                        }

                        if (found && !zh_title.empty()) {
                            // 规范化单行卡片标题，将译文内部的 \n 统一替换为单空格
                            std::string clean_zh_title = zh_title;
                            std::replace(clean_zh_title.begin(), clean_zh_title.end(), '\n', ' ');
                            size_t dbl = 0;
                            while ((dbl = clean_zh_title.find("  ", dbl)) != std::string::npos) {
                                clean_zh_title.replace(dbl, 2, " ");
                            }
                            std::string result = prefix_wrap + clean_zh_title + "，" + pair.zh + "的故事" + suffix_wrap;
                            *translated = std::move(result);
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

bool translate_sinner_formatted_text(const std::string &source,
                                     std::string *translated) {
    if (translated == nullptr || source.empty()) return false;
    struct SinnerNamePair {
        const char *jp;
        const char *zh;
    };
    static const SinnerNamePair kSinnerNames[] = {
            {"ドンキホーテ", "堂吉诃德"},
            {"ヒースクリフ", "希斯克利夫"},
            {"イシュメール", "以实玛利"},
            {"ジア・シーチュン", "贾惜春"},
            {"ファウスト", "浮士德"},
            {"シンクレア", "辛克莱"},
            {"ウーティス", "奥提斯"},
            {"グレゴール", "格里高尔"},
            {"ムルソー", "默尔索"},
            {"ロージャ", "罗佳"},
            {"イサン", "李箱"},
            {"ホンル", "鸿璐"},
            {"良秀", "良秀"},
    };
    for (const SinnerNamePair &pair : kSinnerNames) {
        const char *const candidates[] = {pair.jp, pair.zh};
        for (const char *candidate : candidates) {
            if (candidate == nullptr || source.find(candidate) == std::string::npos) {
                continue;
            }
            std::string template_plain = replace_all_substrings(source, candidate, "{0}");
            if (lookup_template_translation(template_plain, pair.zh, translated)) {
                return true;
            }
            std::string bracketed = std::string("[") + candidate + "]";
            if (source.find(bracketed) != std::string::npos) {
                std::string template_bracket = replace_all_substrings(source, bracketed, "{0}");
                if (lookup_template_translation(template_bracket, pair.zh, translated)) {
                    return true;
                }
            }
        }
    }
    if (contains_japanese_kana(source)) {
        std::string replaced = source;
        for (const SinnerNamePair &pair : kSinnerNames) {
            if (strcmp(pair.jp, pair.zh) == 0) continue;
            if (replaced.find(pair.jp) != std::string::npos) {
                replaced = replace_all_substrings(replaced, pair.jp, pair.zh, true);
            }
        }
        if (replaced != source && !contains_japanese_kana(replaced)) {
            // 罪人名可能是整段唯一的假名。其余纯汉字链接名和条件仍可能是日文。
            std::string localized;
            if (translate_rich_text_keyword_names(replaced, &localized)) {
                replaced.swap(localized);
            }
            if (replaced.find('[') != std::string::npos &&
                translate_embedded_terms(replaced, &localized, nullptr, true)) {
                replaced.swap(localized);
                g_term_matches.fetch_add(1, std::memory_order_relaxed);
            }
            *translated = std::move(replaced);
            return true;
        }
    }
    return false;
}

bool translate_multiline_exact(const std::string &source, std::string *translation) {
    if (translation == nullptr || source.find('\n') == std::string::npos) {
        return false;
    }
    std::string result;
    result.reserve(source.size());
    bool translated_nonempty_line = false;
    size_t line_start = 0;
    while (line_start <= source.size()) {
        const size_t newline = source.find('\n', line_start);
        std::string line = source.substr(
                line_start, newline == std::string::npos ? std::string::npos : newline - line_start);
        const bool has_cr = !line.empty() && line.back() == '\r';
        if (has_cr) line.pop_back();
        // TMP formatters can retain a UTF-8 non-breaking space at a line boundary.
        // It is layout-only and must not prevent an otherwise exact line match.
        while (line.size() >= 2 &&
               static_cast<unsigned char>(line[line.size() - 2]) == 0xc2 &&
               static_cast<unsigned char>(line.back()) == 0xa0) {
            line.resize(line.size() - 2);
        }
        while (line.size() >= 2 &&
               static_cast<unsigned char>(line[0]) == 0xc2 &&
               static_cast<unsigned char>(line[1]) == 0xa0) {
            line.erase(0, 2);
        }
        if (!line.empty()) {
            auto exact = g_index.find(line);
            auto fallback = g_fallback_index.find(line);
            if (exact != g_index.end()) {
                result += exact->second;
                g_exact_matches.fetch_add(1, std::memory_order_relaxed);
                translated_nonempty_line = true;
            } else if (fallback != g_fallback_index.end()) {
                result += fallback->second;
                g_fallback_matches.fetch_add(1, std::memory_order_relaxed);
                translated_nonempty_line = true;
            } else {
                std::string line_sinner_translated;
                if (translate_sinner_formatted_text(line, &line_sinner_translated)) {
                    result += line_sinner_translated;
                    g_exact_matches.fetch_add(1, std::memory_order_relaxed);
                    translated_nonempty_line = true;
                } else if (!contains_japanese_kana(line)) {
                    // An earlier formatter may already have translated this line.
                    result += line;
                } else {
                    return false;
                }
            }
        }
        if (has_cr) result.push_back('\r');
        if (newline == std::string::npos) break;
        result.push_back('\n');
        line_start = newline + 1;
    }
    if (!translated_nonempty_line) return false;
    *translation = std::move(result);
    uint64_t hits = g_multiline_matches.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits == 1 || hits % 500 == 0) {
        LT_LOGI("Multiline exact translation hits=%llu",
                static_cast<unsigned long long>(hits));
    }
    return true;
}

bool decode_next_utf8_codepoint(
        const std::string &text, size_t *offset, uint32_t *out_codepoint) {
    if (offset == nullptr || *offset >= text.size()) return false;
    const size_t pos = *offset;
    const unsigned char first = static_cast<unsigned char>(text[pos]);
    uint32_t cp = 0;
    size_t len = 1;
    if (first <= 0x7f) {
        cp = first;
    } else if ((first & 0xe0) == 0xc0 && pos + 1 < text.size()) {
        cp = first & 0x1f;
        len = 2;
    } else if ((first & 0xf0) == 0xe0 && pos + 2 < text.size()) {
        cp = first & 0x0f;
        len = 3;
    } else if ((first & 0xf8) == 0xf0 && pos + 3 < text.size()) {
        cp = first & 0x07;
        len = 4;
    } else {
        *offset = pos + 1;
        if (out_codepoint != nullptr) *out_codepoint = first;
        return true;
    }
    for (size_t i = 1; i < len; ++i) {
        const unsigned char next = static_cast<unsigned char>(text[pos + i]);
        if ((next & 0xc0) != 0x80) {
            *offset = pos + 1;
            if (out_codepoint != nullptr) *out_codepoint = first;
            return true;
        }
        cp = (cp << 6) | (next & 0x3f);
    }
    *offset = pos + len;
    if (out_codepoint != nullptr) *out_codepoint = cp;
    return true;
}

size_t count_utf8_codepoints(const std::string &text) {
    size_t count = 0;
    for (size_t off = 0; off < text.size();) {
        uint32_t dummy = 0;
        decode_next_utf8_codepoint(text, &off, &dummy);
        ++count;
    }
    return count;
}

void trim_spaces_and_fullwidth(std::string *text) {
    if (text == nullptr) return;
    static const char *const kSpaces[] = {" ", "\t", "\r", "\n", "\xc2\xa0", "\xe3\x80\x80"};
    bool changed = true;
    while (changed && !text->empty()) {
        changed = false;
        for (const char *sp : kSpaces) {
            const size_t slen = strlen(sp);
            if (text->size() >= slen && text->compare(0, slen, sp) == 0) {
                text->erase(0, slen);
                changed = true;
            }
            if (text->size() >= slen && text->compare(text->size() - slen, slen, sp) == 0) {
                text->resize(text->size() - slen);
                changed = true;
            }
        }
    }
}

void strip_fragment_ellipsis_and_space(
        const std::string &text, std::string *stripped_out,
        bool *has_leading, bool *has_trailing) {
    if (stripped_out == nullptr) return;
    *stripped_out = text;
    if (has_leading != nullptr) *has_leading = false;
    if (has_trailing != nullptr) *has_trailing = false;
    static const char *const kEllipsisTokens[] = {
            "\xe2\x80\xa6",          // … (U+2026)
            "\xe2\x8b\xaf",          // ⋯ (U+22EF)
            "\xe3\x83\xbb\xe3\x83\xbb\xe3\x83\xbb",  // ・・・
            "\xc2\xb7\xc2\xb7\xc2\xb7",              // ···
            "..."
    };
    trim_spaces_and_fullwidth(stripped_out);
    bool changed = true;
    while (changed && !stripped_out->empty()) {
        changed = false;
        for (const char *tok : kEllipsisTokens) {
            const size_t tlen = strlen(tok);
            if (stripped_out->size() >= tlen &&
                stripped_out->compare(0, tlen, tok) == 0) {
                stripped_out->erase(0, tlen);
                if (has_leading != nullptr) *has_leading = true;
                changed = true;
            }
            if (stripped_out->size() >= tlen &&
                stripped_out->compare(stripped_out->size() - tlen, tlen, tok) == 0) {
                stripped_out->resize(stripped_out->size() - tlen);
                if (has_trailing != nullptr) *has_trailing = true;
                changed = true;
            }
        }
        if (changed) trim_spaces_and_fullwidth(stripped_out);
    }
}

bool split_translation_into_line_segments(
        const std::string &source_jp, const std::string &translation,
        std::vector<std::string> *out_jp_lines,
        std::vector<std::string> *out_zh_parts) {
    if (out_jp_lines == nullptr || out_zh_parts == nullptr ||
        source_jp.find('\n') == std::string::npos || translation.empty()) {
        return false;
    }
    out_jp_lines->clear();
    out_zh_parts->clear();

    auto split_nonempty_lines = [](const std::string &src, std::vector<std::string> *out) {
        size_t pos = 0;
        while (pos <= src.size()) {
            const size_t nl = src.find('\n', pos);
            std::string line = src.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            trim_spaces_and_fullwidth(&line);
            if (!line.empty()) out->push_back(std::move(line));
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    };

    split_nonempty_lines(source_jp, out_jp_lines);
    const size_t n = out_jp_lines->size();
    if (n <= 1) return false;

    if (translation.find('\n') != std::string::npos) {
        std::vector<std::string> zh_lines;
        split_nonempty_lines(translation, &zh_lines);
        if (zh_lines.size() == n) {
            *out_zh_parts = std::move(zh_lines);
            return true;
        }
    }

    std::string flat_zh = translation;
    std::replace(flat_zh.begin(), flat_zh.end(), '\n', ' ');
    trim_spaces_and_fullwidth(&flat_zh);

    std::vector<uint32_t> cps;
    std::vector<size_t> byte_starts;
    std::vector<bool> safe_after;
    int angle_depth = 0, bracket_depth = 0, brace_depth = 0;
    for (size_t off = 0; off < flat_zh.size();) {
        byte_starts.push_back(off);
        uint32_t cp = 0;
        decode_next_utf8_codepoint(flat_zh, &off, &cp);
        cps.push_back(cp);
        if (cp == '<') ++angle_depth;
        else if (cp == '>' && angle_depth > 0) --angle_depth;
        else if (cp == '[') ++bracket_depth;
        else if (cp == ']' && bracket_depth > 0) --bracket_depth;
        else if (cp == '{') ++brace_depth;
        else if (cp == '}' && brace_depth > 0) --brace_depth;
        safe_after.push_back(angle_depth == 0 && bracket_depth == 0 && brace_depth == 0);
    }
    byte_starts.push_back(flat_zh.size());
    const size_t total_zh_cps = cps.size();
    if (total_zh_cps < n * 2) return false;

    std::vector<size_t> jp_cp_lens(n, 0);
    size_t total_jp_cps = 0;
    for (size_t i = 0; i < n; ++i) {
        jp_cp_lens[i] = count_utf8_codepoints((*out_jp_lines)[i]);
        total_jp_cps += jp_cp_lens[i];
    }
    if (total_jp_cps == 0) return false;

    auto is_in_set = [](uint32_t cp, const uint32_t *arr, size_t cnt) {
        for (size_t i = 0; i < cnt; ++i) {
            if (arr[i] == cp) return true;
        }
        return false;
    };
    static const uint32_t kStrongPunct[] = {0x3002, 0xFF01, 0xFF1F, 0x2026};  // 。！？…
    static const uint32_t kMediumPunct[] = {0xFF0C, 0x3001, 0xFF1B, 0xFF1A, ',', ';'};
    static const uint32_t kCloseQuotes[] = {0x300D, 0x300F, 0x201D, 0x2019, 0xFF09, ')'};
    static const uint32_t kFuncAfter[] = {0x7684, 0x4E86, 0x7740, 0x5728, 0x4E0E, 0x548C};  // 的了着在与和
    static const uint32_t kFuncBefore[] = {
            0x5E76, 0x6216, 0x800C, 0x4F46, 0x5374, 0x8FD9, 0x90A3, 0x56E0, 0x6240, 0x5176
    };  // 并或而但却这那因所其

    std::vector<size_t> split_cp_indices;
    size_t start_cp = 0;
    size_t cum_jp = 0;
    for (size_t idx = 0; idx + 1 < n; ++idx) {
        cum_jp += jp_cp_lens[idx];
        const size_t rem = n - 1 - idx;
        const size_t min_pos = start_cp + 2;
        const size_t max_pos = total_zh_cps - rem * 2;
        const double ideal = (static_cast<double>(cum_jp) / total_jp_cps) * total_zh_cps;

        size_t best_pos = total_zh_cps;
        double best_cost = 1e9;
        for (size_t pos = min_pos; pos <= max_pos; ++pos) {
            if (!safe_after[pos - 1]) continue;
            const uint32_t prev_cp = cps[pos - 1];
            const uint32_t cur_cp = pos < total_zh_cps ? cps[pos] : 0;
            double pen = -1.0;
            size_t p = pos;
            if (is_in_set(prev_cp, kStrongPunct, sizeof(kStrongPunct) / sizeof(uint32_t))) {
                while (p < max_pos &&
                       (is_in_set(cps[p], kCloseQuotes, sizeof(kCloseQuotes) / sizeof(uint32_t)) ||
                        cps[p] == 0x2026 || cps[p] == 0x3002)) {
                    ++p;
                }
                pen = 0.0;
            } else if (is_in_set(prev_cp, kMediumPunct, sizeof(kMediumPunct) / sizeof(uint32_t))) {
                while (p < max_pos &&
                       is_in_set(cps[p], kCloseQuotes, sizeof(kCloseQuotes) / sizeof(uint32_t))) {
                    ++p;
                }
                pen = 0.36;
            } else if (is_in_set(cur_cp, kFuncBefore, sizeof(kFuncBefore) / sizeof(uint32_t))) {
                pen = 0.85;
            } else if (is_in_set(prev_cp, kFuncAfter, sizeof(kFuncAfter) / sizeof(uint32_t))) {
                pen = 0.95;
            }
            if (pen < 0.0 || p < min_pos || p > max_pos) continue;
            const double dist = std::fabs(static_cast<double>(p) - ideal) /
                    std::max<size_t>(total_zh_cps, 1);
            const double cost = dist * 2.8 + pen;
            if (cost < best_cost) {
                best_cost = cost;
                best_pos = p;
            }
        }
        if (best_pos > max_pos) {
            size_t fallback_pos = static_cast<size_t>(std::llround(ideal));
            if (fallback_pos < min_pos) fallback_pos = min_pos;
            if (fallback_pos > max_pos) fallback_pos = max_pos;
            while (fallback_pos < max_pos && !safe_after[fallback_pos - 1]) ++fallback_pos;
            best_pos = fallback_pos;
        }
        split_cp_indices.push_back(best_pos);
        start_cp = best_pos;
    }

    size_t prev_byte = 0;
    for (size_t cp_idx : split_cp_indices) {
        std::string part = flat_zh.substr(prev_byte, byte_starts[cp_idx] - prev_byte);
        trim_spaces_and_fullwidth(&part);
        out_zh_parts->push_back(std::move(part));
        prev_byte = byte_starts[cp_idx];
    }
    std::string tail = flat_zh.substr(prev_byte);
    trim_spaces_and_fullwidth(&tail);
    out_zh_parts->push_back(std::move(tail));
    return out_zh_parts->size() == n;
}

bool translate_split_line_fragment(const std::string &source, std::string *translated) {
    if (translated == nullptr ||
        (g_line_fragment_index.empty() && g_index.empty() && g_fallback_index.empty()) ||
        source.find("<link") != std::string::npos) {
        return false;
    }
    const bool source_has_tags = source.find('<') != std::string::npos;

    auto lookup_candidate = [&](const std::string &candidate,
                                std::string *out_value,
                                bool *out_leading,
                                bool *out_trailing,
                                size_t *out_key_size) -> bool {
        std::string clean_key;
        bool has_leading = false;
        bool has_trailing = false;
        strip_fragment_ellipsis_and_space(
                candidate, &clean_key, &has_leading, &has_trailing);
        if (clean_key.empty()) return false;

        const size_t clean_cps = count_utf8_codepoints(clean_key);
        // 只有明确带有演出衔接省略号，或者长度足够独特的纯片段，才命中拆行片段索引，防止误伤普通短 UI。
        if (!has_leading && !has_trailing && clean_cps < 10) {
            return false;
        }

        std::string matched;
        auto frag_hit = g_line_fragment_index.find(clean_key);
        if (frag_hit == g_line_fragment_index.end()) {
            std::string trimmed = candidate;
            trim_spaces_and_fullwidth(&trimmed);
            frag_hit = g_line_fragment_index.find(trimmed);
        }
        if (frag_hit != g_line_fragment_index.end() && !frag_hit->second.empty()) {
            matched = frag_hit->second;
        } else if ((has_leading || has_trailing) && clean_cps >= 6) {
            // 部分单行台词或含颜色外壳台词会在演出中被增删首尾省略号；仅在已存在首尾省略号变化时兜底查询整句/规范化索引。
            auto idx_hit = g_index.find(clean_key);
            if (idx_hit != g_index.end()) {
                matched = idx_hit->second;
            } else {
                auto fb_hit = g_fallback_index.find(clean_key);
                if (fb_hit != g_fallback_index.end()) {
                    matched = fb_hit->second;
                } else {
                    const std::string canonical_key = compact_rich_text_lookup_key(
                            canonicalize_rich_text_for_lookup(clean_key));
                    if (!canonical_key.empty()) {
                        auto can_hit = g_rich_text_canonical_index.find(canonical_key);
                        if (can_hit != g_rich_text_canonical_index.end()) {
                            matched = can_hit->second;
                        }
                    }
                }
            }
        }
        if (matched.empty()) return false;
        if (!source_has_tags && matched.find('<') != std::string::npos) {
            matched = canonicalize_rich_text_for_lookup(matched);
        }
        if (matched.empty()) return false;
        *out_value = std::move(matched);
        *out_leading = has_leading;
        *out_trailing = has_trailing;
        *out_key_size = clean_key.size();
        return true;
    };

    std::string out;
    bool has_leading = false;
    bool has_trailing = false;
    size_t key_size = 0;
    if (!lookup_candidate(source, &out, &has_leading, &has_trailing, &key_size)) {
        if (!source_has_tags) return false;
        const std::string stripped_source = canonicalize_rich_text_for_lookup(source);
        if (stripped_source.empty() || stripped_source == source ||
            !lookup_candidate(
                    stripped_source, &out, &has_leading, &has_trailing, &key_size)) {
            return false;
        }
    }

    auto starts_with_token = [](const std::string &s, const char *tok) {
        const size_t len = strlen(tok);
        return s.size() >= len && s.compare(0, len, tok) == 0;
    };
    auto ends_with_token = [](const std::string &s, const char *tok) {
        const size_t len = strlen(tok);
        return s.size() >= len && s.compare(s.size() - len, len, tok) == 0;
    };

    if (has_leading &&
        !starts_with_token(out, "\xe2\x80\xa6") &&
        !starts_with_token(out, "...")) {
        out.insert(0, "\xe2\x80\xa6\xe2\x80\xa6");
    }
    if (has_trailing) {
        // 若分句落在逗号/顿号处且原演出带有续接省略号，将尾逗号改作 …… 保持自然断句韵律；句末标点或原有省略号则保留原貌。
        static const char *const kSoftTrailingCommas[] = {"\xef\xbc\x8c", "\xe3\x80\x81", ",", " "};
        for (const char *comma : kSoftTrailingCommas) {
            if (ends_with_token(out, comma)) {
                out.resize(out.size() - strlen(comma));
                out.append("\xe2\x80\xa6\xe2\x80\xa6");
                break;
            }
        }
    }
    *translated = std::move(out);
    static std::atomic<uint64_t> fragment_logs{0};
    const uint64_t n = fragment_logs.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 25) {
        LT_LOGI("Split line fragment match n=%llu lead=%d trail=%d keyChars=%zu result=%s",
                static_cast<unsigned long long>(n), has_leading ? 1 : 0, has_trailing ? 1 : 0,
                key_size, translated->c_str());
    }
    return true;
}

bool restore_ellipsis_truncated_translation(const std::string &text,
                                            std::string *restored,
                                            bool allow_literal_ellipsis_prefix = false) {
    size_t prefix_len = 0;
    if (!trailing_ellipsis_prefix_length(text, &prefix_len) || prefix_len < 6) {
        return false;
    }
    bool found = false;
    std::string best_match;
    pthread_mutex_lock(&g_font_state_lock);
    for (const std::string &entry : g_translated_managed_texts) {
        if (entry == text) continue;
        if (entry.size() > prefix_len &&
            entry.find('\n') == std::string::npos &&
            entry.compare(0, prefix_len, text, 0, prefix_len) == 0) {
            if (!allow_literal_ellipsis_prefix) {
                // 若候选全文在截断点本身就是省略号（例如打字机推进到句中 "……" / "..."），
                // 说明当前串是原句切片而不是被 UI 裁断后追加的省略号，禁止替换全文。
                const bool literal_exact =
                        entry.size() >= text.size() &&
                        entry.compare(0, text.size(), text) == 0;
                const bool starts_with_ellipsis_at_split =
                        entry[prefix_len] == '.' ||
                        (entry.size() - prefix_len >= 3 &&
                         entry.compare(prefix_len, 3, "\xE2\x80\xA6") == 0);
                if (literal_exact || starts_with_ellipsis_at_split) {
                    continue;
                }
            }
            if (!found || entry.size() < best_match.size()) {
                best_match = entry;
                found = true;
            }
        }
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (found && restored != nullptr) *restored = std::move(best_match);
    return found;
}

bool is_registered_translation_text(const std::string &text) {
    pthread_mutex_lock(&g_font_state_lock);
    bool registered = g_translated_managed_texts.find(text) != g_translated_managed_texts.end();
    pthread_mutex_unlock(&g_font_state_lock);
    if (!registered) {
        std::string restored;
        // 仅识别前置片段以保留中文主字体并避免二次翻译，不把中途片段写入全局译文集合。
        if (restore_ellipsis_truncated_translation(text, &restored, true)) {
            registered = true;
        }
    }
    return registered;
}

// The formatter may wrap an already localized card name in a fresh rich text
// string. Only guard the entire visible title, never a word inside other UI.
bool protected_mirror_theme_title(const std::string &source) {
    if (g_mirror_theme_titles.empty() || source.empty() || source.size() > 1024) return false;
    if (g_mirror_theme_titles.count(source)) return true;
    if (source.front() != ' ' && source.back() != ' ' &&
        source.find('<') == std::string::npos) return false;
    return g_mirror_theme_titles.count(trim_ascii_spaces(
            canonicalize_rich_text_for_lookup(source))) != 0;
}

void extract_mirror_theme_titles(std::unordered_map<std::string, std::string> &context) {
    static const std::string prefix("@mirror-theme\x1f");
    g_mirror_theme_titles.clear();
    for (auto it = context.begin(); it != context.end();) {
        if (it->first.compare(0, prefix.size(), prefix) != 0) {
            ++it;
            continue;
        }
        if (!it->second.empty() && it->first.substr(prefix.size()) == it->second) {
            const std::string visible = trim_ascii_spaces(
                    canonicalize_rich_text_for_lookup(it->second));
            if (!visible.empty() && !g_index.count(visible) && !g_fallback_index.count(visible))
                g_mirror_theme_titles.insert(visible);
        }
        it = context.erase(it);
    }
}

std::string translation_context_key(const std::string &prefix, const std::string &source) {
    std::string key(prefix);
    key.push_back('\x1f');
    key.append(source);
    return key;
}

// Temporary diagnostics. No text, managed references or material handles retained.
namespace font350 {
using namespace ::limbus_status_trace;

Kind classify(const std::string &s) {
    if (s.empty() || s.size() > 8192) return Other;
    if (s.find("我只是，希望") != std::string::npos ||
        s.find("究竟……是怎么回事") != std::string::npos ||
        s.find("私はただ、全てのヒース") != std::string::npos) return Event;
    if (s.find("投影度") != std::string::npos)
        return s.find("每周") != std::string::npos || s.find("ウィークリー") != std::string::npos
                ? Weekly : Pass;
    return Other;
}

Kind classify_tmp(const std::string &s, const std::string &name, const std::string &parent) {
    if (limbus_status::control(name, parent) && limbus_status::separator(s) != std::string::npos) {
        const Kind k = keyword(s);
        return k == Other ? Stack : k;
    }
    return s.size() <= 256 && s.find('<') != std::string::npos ?
            classify(strip_tmp_control_tags_for_prose(s)) : classify(s);
}

const char *tag(Kind k) { return status_kind(k) ? "Font353" : "Font350"; }

// Status submissions emit a single bounded line after the setter completes.
__attribute__((format(printf, 2, 3)))
void trace(Kind k, const char *format, ...) {
    char line[1024];
    va_list args;
    va_start(args, format);
    const int size = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (size < 0) return;
    LT_LOGI("%s %s", tag(k), line);
    if (!status_kind(k)) return;
    timespec wall = {};
    clock_gettime(CLOCK_REALTIME, &wall);
    char prefix[80];
    snprintf(prefix, sizeof(prefix), "%lld.%03ld pid=%d Font353 ",
             static_cast<long long>(wall.tv_sec), wall.tv_nsec / 1000000L, getpid());
    for (char *p = line; *p; ++p) {
        if (*p == '\n' || *p == '\r') *p = ' ';
    }
    limbus_trace::persist(limbus_trace::status, std::string(prefix) + line + "\n");
}

bool sample(Kind k, Group g) {
    if (k == Other) return false;
    static thread_local Sampling limits;
    return limits.allow(k, g, monotonic_time_ns());
}
} // namespace font350

namespace extract366 {
using namespace limbus_extract;
static Index catalog;
static thread_local Budget lookups;

void emit(const std::string &message) {
    timespec wall = {};
    clock_gettime(CLOCK_REALTIME, &wall);
    char prefix[96];
    snprintf(prefix, sizeof(prefix), "%lld.%03ld pid=%d [Extract369] ",
             static_cast<long long>(wall.tv_sec), wall.tv_nsec / 1000000L, getpid());
    LT_LOGI("%s%s", prefix, message.c_str());
    limbus_trace::persist(limbus_trace::extract, std::string(prefix) + message + "\n");
}

// This event can be a table preload; only a renderer submission proves that
// a subtitle reached a UI control. No line contents cross the writer boundary.
void lookup(const std::string *context, const char *stage, size_t in, size_t out) {
    if (!context || !animation_context(*context)) return;
    const auto pos = context->find('\x1f');
    if (pos == std::string::npos || context->compare(pos, std::string::npos, "\x1f" "dlg")) return;
    const auto id = context->substr(3, pos - 3);
    if (!animation_voice_id(id) || !lookups.take(monotonic_time_ns(), 4)) return;
    char buffer[192];
    snprintf(buffer, sizeof(buffer), "lookup id=%s route=%.44s bytes=%zu->%zu",
             id.c_str(), stage ? stage : "-", in, out);
    emit(buffer);
}
} // namespace extract366

void *translate_managed_string(
        void *managed_text, const std::vector<std::string> *formatter_templates = nullptr,
        bool formatter_provenance_incomplete = false,
        const std::string *translation_context = nullptr) {
    if (managed_text == nullptr || g_string_length == nullptr || g_string_chars == nullptr) {
        return managed_text;
    }
    int32_t length = g_string_length(managed_text);
    std::string source;
    if (length < 0 || length > 1024 * 1024 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &source)) {
        return managed_text;
    }
    const char *probe_kind = known_text_probe_kind(source);
    const size_t probe_template_count =
            formatter_templates == nullptr ? 0 : formatter_templates->size();
    const auto probe = [&](const char *stage, const std::string &result,
                           bool translated, bool incomplete) {
        extract366::lookup(translation_context, stage, source.size(), result.size());
        auto kind = font350::classify(source);
        if (kind == font350::Other && translated) kind = font350::classify(result);
        if (font350::sample(kind, font350::Lookup)) {
            font350::trace(kind, "%s lookup=%s bytes=%zu->%zu translated=%d context=%d formatter=%d templates=%zu incomplete=%d",
                    font350::label(kind), stage, source.size(), result.size(), translated,
                    translation_context != nullptr, formatter_templates != nullptr,
                    probe_template_count, incomplete);
        }
        log_known_text_probe(
                probe_kind, stage, source, result, translated, incomplete,
                probe_template_count);
    };
    if (source.find("<link") != std::string::npos) {
        uint64_t probes = g_rich_text_probe_count.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (probes <= 20 || probes % 250 == 0) {
            size_t link_count = 0;
            size_t offset = 0;
            while ((offset = source.find("<link", offset)) != std::string::npos) {
                ++link_count;
                offset += 5;
            }
            LT_LOGI("TMP rich-text probe count=%llu links=%zu chars=%zu"
                    " keywordNameMatches=%d",
                    static_cast<unsigned long long>(probes), link_count,
                    source.size(), g_keyword_name_trie.size() > 1 ? 1 : 0);
        }
    }
    // Formatter/object hooks can hand the same translated value to TMP after the
    // original managed object has been copied. Never feed a known Chinese output
    // back through the short-term trie: terms such as 最高 are also valid Japanese
    // source strings and would otherwise be translated a second time.
    if (is_registered_translation_text(source)) {
        remember_formatter_translation(source);
        probe("already-registered", source, true, false);
        return managed_text;
    }
    std::string repaired;
    if (repair_unresolved_localization_tags(source, &repaired) &&
        is_usable_display_text(repaired)) {
        void *replacement = new_managed_string(repaired);
        if (replacement == nullptr || !remember_translation_owned_string(replacement)) {
            probe("tag-repair-owned-failed", repaired, false, false);
            return managed_text;
        }
        remember_formatter_translation(repaired);
        pthread_mutex_lock(&g_font_state_lock);
        g_translated_managed_texts.insert(repaired);
        pthread_mutex_unlock(&g_font_state_lock);
        uint64_t hits = g_tag_repair_matches.fetch_add(1, std::memory_order_relaxed) + 1;
        if (hits == 1 || hits % 500 == 0) {
            LT_LOGI("Repaired unresolved localization tags=%llu",
                    static_cast<unsigned long long>(hits));
        }
        probe("tag-repaired", repaired, true, false);
        return replacement;
    }
    if (is_translation_owned_string(managed_text)) {
        remember_formatter_translation(source);
        probe("owned-managed-text", source, true, false);
        return managed_text;
    }
    auto protected_spans = formatter_templates == nullptr ?
            std::vector<limbus_translation_guard::ProtectedSpan>() :
            limbus_translation_guard::protected_template_spans(source, *formatter_templates);
    std::unordered_map<std::string, std::string>::const_iterator match = g_index.find(source);
    std::unordered_map<std::string, std::string>::const_iterator fallback_match =
            g_fallback_index.find(source);
    std::string translated;
    std::unordered_map<std::string, std::string>::const_iterator context_match =
            g_context_index.end();
    if (translation_context != nullptr) {
        context_match = g_context_index.find(
                translation_context_key(*translation_context, source));
    }
    const bool exact_ui_override =
            protected_spans.empty() && !formatter_provenance_incomplete &&
            translate_exact_ui_text(source, &translated);
    const char *probe_stage = nullptr;
    if (formatter_provenance_incomplete) {
        // 来源模板截断时不能猜测哪些中文片段可再译；保留 formatter 的现有输出并续传凭据。
        translated = source;
        probe_stage = "formatter-incomplete";
    } else if (context_match != g_context_index.end()) {
        translated = context_match->second;
        probe_stage = "context-match";
        g_exact_matches.fetch_add(1, std::memory_order_relaxed);
    } else if (exact_ui_override) {
        probe_stage = "exact-ui-match";
        g_exact_matches.fetch_add(1, std::memory_order_relaxed);
    } else if (protected_spans.empty() && match != g_index.end()) {
        translated = match->second;
        probe_stage = "exact-index-match";
        g_exact_matches.fetch_add(1, std::memory_order_relaxed);
    } else if (protected_spans.empty() && fallback_match != g_fallback_index.end()) {
        translated = fallback_match->second;
        probe_stage = "fallback-index-match";
        g_fallback_matches.fetch_add(1, std::memory_order_relaxed);
    } else {
        std::string normalized;
        bool line_height_normalized = protected_spans.empty() && strip_line_height_tags(source, &normalized);
        if (line_height_normalized) {
            match = g_index.find(normalized);
            fallback_match = g_fallback_index.find(normalized);
        }
        std::string canonical_source;
        // A miss must reach the complete-title guard. End iterators from
        // different maps are not interchangeable, even for identical keys.
        auto canonical_match = g_rich_text_canonical_index.cend();
        auto canonical_exact = g_index.cend();
        auto canonical_fallback = g_fallback_index.cend();
        if (protected_spans.empty()) {
            canonical_source = compact_rich_text_lookup_key(
                    canonicalize_rich_text_for_lookup(source));
            if (!canonical_source.empty()) {
                // 即使演出已剥离全部 `<color=...>` 标签（此时 canonical_source == source），
                // 也要允许命中富文本规范化索引；精确无标签词条已在上方先行返回，不会互相覆盖。
                canonical_match =
                        g_rich_text_canonical_index.find(canonical_source);
                if (canonical_match == g_rich_text_canonical_index.cend() && canonical_source != source) {
                    canonical_exact = g_index.find(canonical_source);
                    canonical_fallback = g_fallback_index.find(canonical_source);
                }
            }
        }
        if (line_height_normalized && match != g_index.end()) {
            translated = apply_dante_line_height(match->second);
            probe_stage = "normalized-index-match";
            g_layout_matches.fetch_add(1, std::memory_order_relaxed);
        } else if (line_height_normalized && fallback_match != g_fallback_index.end()) {
            translated = apply_dante_line_height(fallback_match->second);
            probe_stage = "normalized-fallback-match";
            g_fallback_matches.fetch_add(1, std::memory_order_relaxed);
        } else if (canonical_match != g_rich_text_canonical_index.cend() ||
                   canonical_exact != g_index.cend() || canonical_fallback != g_fallback_index.cend()) {
            const bool from_fallback = canonical_match == g_rich_text_canonical_index.cend() &&
                    canonical_exact == g_index.cend();
            if (from_fallback) translated = canonical_fallback->second;
            else if (canonical_exact != g_index.cend()) translated = canonical_exact->second;
            else translated = canonical_match->second;
            if (source.find('<') == std::string::npos &&
                translated.find('<') != std::string::npos) {
                // 运行时原文已移除外壳富文本标签（如靠材质渐变上色的台词），同步输出纯文本以免破坏颜色渐变或打字机。
                std::string plain = canonicalize_rich_text_for_lookup(translated);
                if (!plain.empty()) translated = std::move(plain);
            }
            if (from_fallback) {
                probe_stage = "rich-text-canonical-fallback";
                g_fallback_matches.fetch_add(1, std::memory_order_relaxed);
            } else {
                probe_stage = "rich-text-canonical-match";
                uint64_t hits = g_rich_text_canonical_matches.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                if (hits <= 40 || hits % 250 == 0) {
                    LT_LOGI("Rich-text canonical story match hits=%llu chars=%zu->%zu",
                            static_cast<unsigned long long>(hits),
                            source.size(), canonical_source.size());
                }
            }
        } else if (protected_spans.empty() && translate_story_theater_compound_title(source, &translated)) {
            probe_stage = "story-theater-compound-match";
            g_exact_matches.fetch_add(1, std::memory_order_relaxed);
        } else if (protected_spans.empty() && translate_sinner_formatted_text(source, &translated)) {
            probe_stage = "sinner-template-match";
            g_exact_matches.fetch_add(1, std::memory_order_relaxed);
        } else if (protected_spans.empty() && translate_multiline_exact(source, &translated)) {
            // The formatter joined several already-localized fields with newlines.
            probe_stage = "multiline-match";
        } else if (protected_spans.empty() && translate_split_line_fragment(source, &translated)) {
            probe_stage = "split-line-fragment-match";
            g_fallback_matches.fetch_add(1, std::memory_order_relaxed);
        } else if (protected_mirror_theme_title(source)) {
            // Exact, context and original JP fragment mappings retain priority.
            // Reuse the normal translated-result registration, including tags.
            translated = source;
            probe_stage = "mirror-theme-title";
            static std::atomic<uint64_t> guard_hits{0};
            const auto n = guard_hits.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 12 || n % 200 == 0)
                LT_LOGI("Mirror theme title protected hits=%llu rich=%d bytes=%zu",
                        static_cast<unsigned long long>(n), source.find('<') != std::string::npos,
                        source.size());
        } else if (protected_spans.empty() &&
                   translate_rich_text_keyword_names(source, &translated)) {
            probe_stage = "rich-text-keyword-match";
            // A passive line can contain both clickable keyword links and
            // ordinary SkillTag tokens such as [戦闘開始時]. The rich-text pass
            // above only rewrites link-visible names, so continue with the
            // embedded-term pass on its result instead of returning early and
            // leaving those condition labels in Japanese.
            std::string translated_terms;
            if (translate_embedded_terms(translated, &translated_terms)) {
                translated = std::move(translated_terms);
                probe_stage = "rich-text-keyword-and-term-match";
                g_term_matches.fetch_add(1, std::memory_order_relaxed);
            }
        } else if (translate_colored_exact_spans(source, &translated, &protected_spans)) {
            probe_stage = "colored-exact-span-match";
            g_exact_matches.fetch_add(1, std::memory_order_relaxed);
            if (contains_japanese_kana(translated)) {
                std::string translated_terms;
                if (translate_embedded_terms(translated, &translated_terms)) {
                    translated = std::move(translated_terms);
                    probe_stage = "colored-exact-span-and-term-match";
                    g_term_matches.fetch_add(1, std::memory_order_relaxed);
                }
            }
        } else if (!translate_embedded_terms(source, &translated, &protected_spans)) {
            if (!protected_spans.empty()) {
                // 原 formatter 已使用本次汉化字段，即使只替换了数字也要传递新的来源凭据。
                translated = source;
                probe_stage = "protected-passthrough";
            } else {
                // Metadata only: no game text, user input or account data in logs.
                uint64_t misses = g_unmatched_texts.fetch_add(1, std::memory_order_relaxed) + 1;
                if (misses == 1 || misses % 1000 == 0) {
                    LT_LOGI("Text lookup totals exact=%llu layout=%llu terms=%llu fallback=%llu unchanged=%llu",
                            static_cast<unsigned long long>(g_exact_matches.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_layout_matches.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_term_matches.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_fallback_matches.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(misses));
                }
                probe("miss", source, false, false);
                return managed_text;
            }
        } else {
            probe_stage = "embedded-term-match";
            g_term_matches.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (repair_translated_skill_tag_placeholders(&translated)) {
        g_tag_repair_matches.fetch_add(1, std::memory_order_relaxed);
    }
    if (!is_usable_display_text(translated)) {
        probe(probe_stage == nullptr ? "unusable-result" : probe_stage,
              translated, false, false);
        return managed_text;
    }
    void *replacement = new_managed_string(translated);
    if (replacement != nullptr) {
        if (!remember_translation_owned_string(replacement)) {
            probe("owned-limit", translated, false, formatter_provenance_incomplete);
            return managed_text;
        }
        remember_formatter_translation(translated);
        pthread_mutex_lock(&g_font_state_lock);
        // 只登记接管层确实生成过的完整译文，不能按“含非 ASCII”泛化为中文主字体。
        g_translated_managed_texts.insert(translated);
        pthread_mutex_unlock(&g_font_state_lock);
        uint64_t hits = g_acquisition_hits.fetch_add(1, std::memory_order_relaxed) + 1;
        if (hits == 1 || hits % 500 == 0) {
            LT_LOGI("Text acquisition translation hits=%llu",
                    static_cast<unsigned long long>(hits));
        }
    }
    probe(probe_stage == nullptr ? "replacement-passthrough" : probe_stage,
          translated, replacement != managed_text, formatter_provenance_incomplete);
    return replacement == nullptr ? managed_text : replacement;
}

/** 按资源表和稳定数字 ID 查找小贴士译文，供方法挂钩与 JsonDataList 集合同步共用。 */
bool lookup_battle_hint_translation_by_id(
        const std::string &table, const std::string &raw_id, std::string *out_translation) {
    if (table.empty() || raw_id.empty() || g_battle_hint_index.empty()) return false;
    size_t start = 0;
    size_t end = raw_id.size();
    while (start < end && isspace(static_cast<unsigned char>(raw_id[start]))) ++start;
    while (end > start && isspace(static_cast<unsigned char>(raw_id[end - 1]))) --end;
    if (start >= end) return false;
    const std::string id = raw_id.substr(start, end - start);
    auto match = g_battle_hint_index.find(table + '\x1f' + id);
    if (match == g_battle_hint_index.end() || !is_usable_display_text(match->second)) {
        return false;
    }
    if (out_translation != nullptr) *out_translation = match->second;
    return true;
}

void register_battle_hint_translated_string(const std::string &translated) {
    if (translated.empty()) return;
    remember_formatter_translation(translated);
    pthread_mutex_lock(&g_font_state_lock);
    g_translated_managed_texts.insert(translated);
    pthread_mutex_unlock(&g_font_state_lock);
}

/** 用 BattleHint 资源表和稳定数字 ID 接管游戏仍未更新的旧版小贴士文案。 */
void *translate_battle_hint_by_id(
        const std::string &table, void *managed_id, void *managed_text) {
    if (table.empty() || managed_id == nullptr || managed_text == nullptr ||
        g_battle_hint_index.empty()) {
        return nullptr;
    }
    // acquisition1 is hooked directly on the IL2CPP instance method, so the
    // second ABI slot carries the integer value itself rather than an address.
    int32_t id = static_cast<int32_t>(reinterpret_cast<intptr_t>(managed_id));
    std::string translated;
    const bool probe_id = id == 7;
    if (!lookup_battle_hint_translation_by_id(table, std::to_string(id), &translated)) {
        if (probe_id) {
            LT_LOGI("BattleHint ID probe table=%s id=%d lookup=miss",
                    table.c_str(), id);
        }
        return nullptr;
    }
    void *replacement = new_managed_string(translated);
    if (replacement == nullptr || !remember_translation_owned_string(replacement)) {
        return nullptr;
    }
    register_battle_hint_translated_string(translated);
    if (probe_id) {
        LT_LOGI("BattleHint ID probe table=%s id=%d lookup=hit resultChars=%zu result=%s",
                table.c_str(), id, translated.size(), translated.c_str());
    }
    uint64_t hits = g_battle_hint_id_hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits == 1 || hits % 100 == 0) {
        LT_LOGI("BattleHint ID translation hits=%llu table=%s id=%d",
                static_cast<unsigned long long>(hits), table.c_str(), id);
    }
    return replacement;
}

bool is_translated_managed_string(void *managed_text) {
    if (managed_text == nullptr || g_string_length == nullptr || g_string_chars == nullptr) {
        return false;
    }
    int32_t length = g_string_length(managed_text);
    std::string text;
    if (length < 0 || length > 1024 * 1024 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &text)) {
        return false;
    }
    pthread_mutex_lock(&g_font_state_lock);
    bool translated = g_translated_managed_texts.find(text) !=
            g_translated_managed_texts.end();
    pthread_mutex_unlock(&g_font_state_lock);
    return translated;
}

bool translate_exact_ui_text(const std::string &source, std::string *translation) {
    if (translation == nullptr) return false;
    // 设置菜单的部分固定控件使用独立的日文 UI 表，没有进入通用文本索引。
    // 这里只做逐项精确匹配，避免短词替换误伤剧情、编号或用户输入。
    static const std::unordered_map<std::string, std::string> overrides = {
            {"戻る", "返回"},
            {"環境設定", "设置"},
            {"環境設置", "设置"},
            {"基本設定", "基础设置"},
            {"グラフィック", "图像"},
            {"音声", "音量"},
            {"通知", "通知"},
            {"その他", "杂项"},
            {"ダウンロード", "下载"},
            {"ダウンロード完了", "下载完成"},
            {"映像リソース", "视频资源"},
            {"音声リソース", "音频资源"},
            {"アニメーションリソース", "动效资源"},
            {"E.G.O演出", "E.G.O动效"},
            {"一日に一回だけ再生", "每天一次"},
            {"低", "低"},
            {"中", "中"},
            {"高", "高"},
            {"解像度", "分辨率"},
            {"ウィンドウ", "窗口化"},
            {"全画面", "全屏"},
            {"テクスチャの品質", "材质质量"},
            {"画質が高くなるほど、電力消費の増加や発熱を引き起こす可能性があります。",
             "画质越高，越可能导致功耗增加和设备发热。"},
            {"フレームレートが高くなるほど、電力消費の増加や発熱を引き起こす可能性があります。",
             "帧率越高，越可能导致功耗增加和设备发热。"},
            {"ポストプロセス", "后处理"},
            {"戦闘にて使うカメラ効果を制御します。パフォーマンスに影響を及ぼします。",
             "控制战斗中的镜头效果。影响游戏性能。"},
            {"アンチエイリアス", "抗锯齿"},
            {"設定の初期化", "恢复默认"},
            {"全ての設定を初期化しますか？", "要将所有选项都恢复为默认状态吗？"},
            {"レンダリングの加速", "加速渲染"},
            {"マスター", "总音量"},
            {"効果音", "音效音量"},
            {"ボイス", "语音音量"},
            {"アナウンサー", "播报员"},
            {"エンケファリン充填完了の通知", "恢复脑啡肽"},
            {"プロモーション通知", "广告通知"},
            {"プロモーション通知(夜間)", "广告通知（夜间）"},
            {"言語変更", "语言设置"},
            {"言語更换", "语言设置"},
            {"言語変更はゲーム再起動時に適用されます。",
             "更改语言将在游戏重启后生效。"},
            {"メインストーリー", "主线剧情"},
            {"サポートサービス", "联系客服"},
            {"Google連携", "绑定Google账号"},
            {"Apple連携", "绑定Apple账号"},
            {"アカウント", "账号"},
            {"アカウント削除", "停用账号"},
            {"連携済みアカウント", "关联账号"},
            {"ご利用のアカウントから退会時、全てのアカウント情報および購入情報が削除されます。",
             "账号停用后，所有游戏数据和消费记录都会被清除。"},
            {"アカウント削除期間は7日で、期間内にログインすると削除がキャンセルできます。",
             "您将获得 7 天缓冲期，此期间内登录即可取消停用。"},
            {"※上記の内容に同意するなら、\nテキストボックス内の文字を入力してください。",
             "※ 若您同意上述条款，\n请输入框内字符。"},
            {"該当アカウントは削除処理中です。\n残り時間：{0}日{1}時間{2}分\n"
             "今ログインすれば復旧可能です。\nアカウントを復旧しますか？",
             "该账号目前正处于停用倒计时。\n剩余时间：{0}天{1}小时{2}分\n"
             "现在登录即可恢复该账号。\n要恢复账号吗？"},
            {"復旧", "恢复"},
            {"削除申請", "停用账号"},
            {"削除申請に成功しました。", "已成功请求停用。"},
            {"ブルーム", "泛光"},
            {"ブラー", "模糊"},
            {"光のにじむ効果を制御します。パフォーマンスに影響します。",
             "控制泛光模糊效果。影响游戏性能。"},
            {"ぼかし効果を制御します。パフォーマンスに影響します。",
             "控制模糊效果。影响游戏性能。"},
            {"一般FPS", "普通FPS"},
            {"戦闘FPS", "战斗FPS"},
            {"レンダリングスケール", "渲染比例"},
            {"PC環境では「高」、モバイル環境では「中」以下の値を推奨します。\n"
             "レンダリングスケールの値が高くなるほど、電力消耗増加および発熱現象が誘発されることがあります。",
             "PC端推荐设置为[高]，手机端推荐设置为[中]或[低]。\n"
             "更高的渲染比例可能会导致设备发热和功耗上升。"},
            {"ストーリーボイス", "剧情语音"},
            {"ストーリーボイスのダウンロード・削除を管理します。",
             "下载或删除剧情语音。"},
            {"管理", "管理"},
            {"自動投擲コイン", "自动投掷硬币"},
            {"戦闘中表示詳細情報UI", "战斗中显示详细信息UI"},
            {"戦闘中の詳細情報UI表示", "战斗中显示详细信息UI"},
            {"サービス利用約款", "用户协议"},
            {"利用約款", "用户协议"},
            {"個人情報収集および利用に関する案内", "信息与隐私政策"},
            {"同意します。", "我同意。"},
            {"連携コード生成", "生成继承码"},
            {"連携コード入力", "输入继承码"},
            {"連携解除", "解除绑定"},
            {"オン", "开启"},
            {"オフ", "关闭"},
            // 第10章末尾演出将 S1042B 默尔索独白拆分为独立短语依次显示，
            // 官方日文表与汉化包均未单独收录切片词条；按 S1042B 汉化包原文精确对应。
            {"記憶か", "记忆"},
            {"経験か", "还是经验呢"},
            {"そのどちらでもない", "二者都不是"},
            {"そのどちらでもない。", "二者都不是"},
            {"どちらでもない", "二者都不是"},
            {"どちらでもない。", "二者都不是"},
    };
    auto match = overrides.find(source);
    if (match != overrides.end()) {
        *translation = match->second;
        return true;
    }
    // 部分剧情/演出短语（如第10章末尾独白）可能带外层单色标签 <color=#293b95>...</color>，
    // 剥离最外层成对富文本标签后再精确查表，并在命中时保留原外层样式标签。
    size_t prefix_len = 0;
    size_t suffix_len = 0;
    while (source.size() > prefix_len + suffix_len &&
           source[prefix_len] == '<' &&
           source[source.size() - suffix_len - 1] == '>') {
        const size_t open_end = source.find('>', prefix_len + 1);
        const size_t tail_end = source.size() - suffix_len;
        const size_t close_start = source.rfind("</", tail_end - 1);
        if (open_end == std::string::npos || close_start == std::string::npos ||
            open_end >= close_start) {
            break;
        }
        // 提取开标签名（遇到 '=' 或 '>' 结束）并校验与最外层闭标签名一致。
        size_t name_end = prefix_len + 1;
        while (name_end < open_end && source[name_end] != '=' &&
               source[name_end] != ' ' && source[name_end] != '>') {
            ++name_end;
        }
        const size_t tag_name_len = name_end - (prefix_len + 1);
        if (tag_name_len == 0 ||
            tail_end - (close_start + 2) - 1 != tag_name_len ||
            source.compare(prefix_len + 1, tag_name_len, source, close_start + 2, tag_name_len) != 0) {
            break;
        }
        prefix_len = open_end + 1;
        suffix_len += (tail_end - close_start);
    }
    if (prefix_len > 0 && source.size() > prefix_len + suffix_len) {
        const std::string inner = source.substr(prefix_len, source.size() - prefix_len - suffix_len);
        if (inner.find('<') == std::string::npos) {
            auto inner_match = overrides.find(inner);
            if (inner_match != overrides.end()) {
                *translation = source.substr(0, prefix_len) + inner_match->second +
                               source.substr(source.size() - suffix_len);
                return true;
            }
        }
    }
    return false;
}

bool is_display_string_field(const char *name) {
    if (name == nullptr) return false;
    static const char *const fields[] = {
            "content", "dialog", "dlg", "teller", "name", "nameWithTitle",
            "desc", "description", "title", "summary", "flavor", "place",
            "shortName", "subName", "abName", "simpleDesc", "successDesc", "failureDesc",
            "message", "messageDesc", "result", "text", "subText", "mainText",
            "rawDesc", "acquisitionMethod", "skinItemTitle", "skinItemDesc",
            "oneLineTitle", "nickName", "longName", "specialName",
            "abnormalityName", "panicName", "behaveDesc", "eventDesc", "prevDesc",
            "subDesc", "panicDescription", "lowMoraleDescription", "codeName", "clue",
            "sentence", "story", "openCondition", "openConditionNumber",
            "relatedChapterText", "askLevelUp", "company", "area", "chapter",
            "chapterNumber", "chaptertitle", "parttitle", "timeline", "teacher",
            "add", "min", "variation", "variation2", "speaker", "displayName", "statText",
            "goalDescription1", "goalDescription2", "goalDescription3", "goalDescription4",
            "goalDescription5", "goalDescription6", "goalDescription7", "goalDescription8"
    };
    for (const char *field : fields) {
        if (strcmp(name, field) == 0) return true;
    }
    return false;
}

// 兼容 C# 私有字段（如 _name、_levelList）与自动属性支持字段（如 <Name>k__BackingField），
// 还原为与 JSON 字段名及 g_context_index 键一致的规范字段名。
std::string canonical_reflection_field_name(const char *raw_name) {
    if (raw_name == nullptr || raw_name[0] == '\0') return {};
    std::string name(raw_name);
    static const char kBackingSuffix[] = ">k__BackingField";
    const size_t suffix_len = sizeof(kBackingSuffix) - 1;
    if (name.size() > suffix_len + 1 && name[0] == '<' &&
        name.compare(name.size() - suffix_len, suffix_len, kBackingSuffix) == 0) {
        name = name.substr(1, name.size() - suffix_len - 1);
        if (!name.empty() && name != "ID") {
            name[0] = static_cast<char>(tolower(static_cast<unsigned char>(name[0])));
        }
    } else if (name.size() > 1 && name[0] == '_') {
        name.erase(0, 1);
    }
    return name;
}

bool read_identity_field_string(void *instance, const void *field, std::string *out) {
    if (instance == nullptr || field == nullptr || out == nullptr ||
        g_field_get_type == nullptr || g_field_get_value == nullptr ||
        g_type_get_name == nullptr || g_il2cpp_free == nullptr) {
        return false;
    }
    char *type_name = g_type_get_name(g_field_get_type(field));
    std::string value;
    if (type_name != nullptr && strcmp(type_name, "System.String") == 0) {
        void *object = nullptr;
        g_field_get_value(instance, field, &object);
        if (object != nullptr && g_string_length != nullptr && g_string_chars != nullptr) {
            int32_t length = g_string_length(object);
            if (length >= 0 && length <= 160) {
                utf16_to_utf8(g_string_chars(object), length, &value);
            }
        }
    } else if (type_name != nullptr && strcmp(type_name, "System.Int32") == 0) {
        int32_t number = 0;
        g_field_get_value(instance, field, &number);
        value = std::to_string(number);
    } else if (type_name != nullptr && strcmp(type_name, "System.Int64") == 0) {
        int64_t number = 0;
        g_field_get_value(instance, field, &number);
        value = std::to_string(number);
    }
    if (type_name != nullptr) g_il2cpp_free(type_name);
    if (value.empty() || value.size() > 160) return false;
    *out = std::move(value);
    return true;
}

std::string read_object_stable_identity(void *instance) {
    if (instance == nullptr || g_object_get_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_fields == nullptr ||
        g_field_get_name == nullptr) {
        return {};
    }
    static const char *const canonical_identities[] = {
            "id", "key", "originalId", "index", "idx", "level"
    };
    int best_rank = 99;
    std::string best_identity;
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            if (field_name == nullptr) continue;
            std::string canonical = canonical_reflection_field_name(field_name);
            if (canonical == "ID" || canonical == "Id") canonical = "id";
            int rank = -1;
            for (int i = 0; i < 6; ++i) {
                if (canonical == canonical_identities[i]) {
                    rank = i;
                    break;
                }
            }
            if (rank < 0 || rank >= best_rank) continue;
            std::string value;
            if (read_identity_field_string(instance, field, &value)) {
                best_rank = rank;
                best_identity = canonical + "=" + value;
                if (best_rank == 0) return best_identity;
            }
        }
    }
    return best_identity;
}

std::string read_instance_string_field_by_canonical_name(void *instance, const char *target_name) {
    if (instance == nullptr || target_name == nullptr || g_object_get_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_fields == nullptr ||
        g_field_get_name == nullptr || g_field_get_type == nullptr ||
        g_field_get_value == nullptr || g_type_get_name == nullptr ||
        g_il2cpp_free == nullptr) {
        return {};
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            if (field_name == nullptr) continue;
            if (canonical_reflection_field_name(field_name) != target_name) continue;
            char *type_name = g_type_get_name(g_field_get_type(field));
            bool is_string = type_name != nullptr && strcmp(type_name, "System.String") == 0;
            if (type_name != nullptr) g_il2cpp_free(type_name);
            if (!is_string) continue;
            void *value = nullptr;
            g_field_get_value(instance, field, &value);
            if (value == nullptr || g_string_length == nullptr || g_string_chars == nullptr) {
                return {};
            }
            int32_t length = g_string_length(value);
            if (length <= 0 || length > 16384) return {};
            std::string utf8;
            if (utf16_to_utf8(g_string_chars(value), length, &utf8)) return utf8;
            return {};
        }
    }
    return {};
}

void translate_string_collection_elements(void *collection, const std::string &context_prefix) {
    if (collection == nullptr || g_object_get_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_method == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return;
    }
    void *klass = g_object_get_class(collection);
    const void *count_method = nullptr;
    const void *get_item_method = nullptr;
    const void *set_item_method = nullptr;
    const void *length_method = nullptr;
    for (void *cur = klass; cur != nullptr; cur = g_class_get_parent(cur)) {
        if (count_method == nullptr) count_method = g_class_get_method(cur, "get_Count", 0);
        if (get_item_method == nullptr) get_item_method = g_class_get_method(cur, "get_Item", 1);
        if (set_item_method == nullptr) set_item_method = g_class_get_method(cur, "set_Item", 2);
        if (length_method == nullptr) length_method = g_class_get_method(cur, "get_Length", 0);
    }
    const void *active_count_method = count_method != nullptr ? count_method : length_method;
    if (active_count_method == nullptr) return;
    void *exception = nullptr;
    void *boxed_count = g_runtime_invoke(active_count_method, collection, nullptr, &exception);
    int32_t *count_ptr = (exception == nullptr && boxed_count != nullptr) ?
            static_cast<int32_t *>(g_object_unbox(boxed_count)) : nullptr;
    if (count_ptr == nullptr) return;
    int32_t count = *count_ptr;
    if (count <= 0 || count > 256) return;
    const bool array_like = set_item_method == nullptr && length_method != nullptr;
    if (set_item_method == nullptr && !array_like) return;
    for (int32_t index = 0; index < count; ++index) {
        void *item = nullptr;
        if (get_item_method != nullptr) {
            void *args[] = {&index};
            exception = nullptr;
            item = g_runtime_invoke(get_item_method, collection, args, &exception);
            if (exception != nullptr) item = nullptr;
        } else if (array_like) {
            void *address = g_array_addr_with_size == nullptr ? nullptr :
                    g_array_addr_with_size(
                            collection, static_cast<int32_t>(sizeof(void *)),
                            static_cast<uint32_t>(index));
            if (address == nullptr) {
                constexpr size_t kIl2CppArrayVectorOffset = sizeof(void *) * 4;
                address = reinterpret_cast<unsigned char *>(collection) +
                        kIl2CppArrayVectorOffset + static_cast<size_t>(index) * sizeof(void *);
            }
            if (address != nullptr) memcpy(&item, address, sizeof(item));
        }
        if (item == nullptr) continue;
        void *replacement = translate_managed_string(
                item, nullptr, false,
                context_prefix.empty() ? nullptr : &context_prefix);
        if (replacement == nullptr || replacement == item) continue;
        if (set_item_method != nullptr) {
            void *args[] = {&index, replacement};
            exception = nullptr;
            g_runtime_invoke(set_item_method, collection, args, &exception);
        } else if (array_like) {
            void *address = g_array_addr_with_size == nullptr ? nullptr :
                    g_array_addr_with_size(
                            collection, static_cast<int32_t>(sizeof(void *)),
                            static_cast<uint32_t>(index));
            if (address == nullptr) {
                constexpr size_t kIl2CppArrayVectorOffset = sizeof(void *) * 4;
                address = reinterpret_cast<unsigned char *>(collection) +
                        kIl2CppArrayVectorOffset + static_cast<size_t>(index) * sizeof(void *);
            }
            if (address != nullptr) memcpy(address, &replacement, sizeof(replacement));
        }
    }
}

std::string read_managed_string_value(void *managed_text);

void translate_object_string_fields(
        void *instance, const std::string &inherited_identity = std::string()) {
    if (instance == nullptr || g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_type == nullptr || g_field_get_value == nullptr ||
        g_field_set_value == nullptr || g_type_get_name == nullptr || g_il2cpp_free == nullptr) {
        return;
    }
    const std::string own_identity = read_object_stable_identity(instance);
    std::string identity = !inherited_identity.empty() ? inherited_identity : own_identity;
    // 若直接从子对象（如 TextData_SkillPerLevel）入口触发且尚未获得外层技能 id，
    // 结合同实例独有的 desc 特征自动补全 id=1111603，防止独立入口退化为全局多数派“穿刺”。
    if (identity.empty() || identity.compare(0, 6, "level=") == 0) {
        const std::string desc_text =
                read_instance_string_field_by_canonical_name(instance, "desc");
        if (desc_text.find("ComboWedgeDawn") != std::string::npos ||
            desc_text.find("WedgeOffice") != std::string::npos ||
            desc_text.find("\xE9\xBB\x8E\xE6\x98\x8E\xE4\xBA\x8B\xE5\x8A\xA1\xE6\x89\x80") !=
                    std::string::npos) {
            const std::string name_text =
                    read_instance_string_field_by_canonical_name(instance, "name");
            if (name_text == "\xE8\xB2\xAB\xE3\x81\x8F" ||
                name_text == "\xE7\xA9\xBF\xE5\x88\xBA") {
                identity = "id=1111603";
            }
        }
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            const std::string canonical_field = canonical_reflection_field_name(field_name);
            if (!is_display_string_field(canonical_field.c_str())) continue;
            char *type_name = g_type_get_name(g_field_get_type(field));
            bool is_string = type_name != nullptr && strcmp(type_name, "System.String") == 0;
            bool is_string_collection = type_name != nullptr && !is_string &&
                    strstr(type_name, "System.String") != nullptr;
            if (type_name != nullptr) g_il2cpp_free(type_name);
            if (!is_string && !is_string_collection) continue;
            void *value = nullptr;
            g_field_get_value(instance, field, &value);
            std::string context_prefix;
            if (!identity.empty() && !canonical_field.empty()) {
                context_prefix = identity;
                context_prefix.push_back('\x1f');
                context_prefix.append(canonical_field);
            }
            if (is_string) {
                void *replacement = translate_managed_string(
                        value, nullptr, false,
                        context_prefix.empty() ? nullptr : &context_prefix);
                // 若该子对象字段此前已被无上下文调用提前译成“穿刺”，此处按技能 ID 自愈为“贯穿”。
                if ((identity == "id=1111603" || identity == "id=158303") &&
                    canonical_field == "name") {
                    const std::string cur_text = read_managed_string_value(replacement);
                    if (cur_text == "\xE7\xA9\xBF\xE5\x88\xBA" ||
                        cur_text == "\xE8\xB2\xAB\xE3\x81\x8F") {
                        void *corrected = new_managed_string("\xE8\xB4\xAF\xE7\xA9\xBF");
                        if (corrected != nullptr && remember_translation_owned_string(corrected)) {
                            replacement = corrected;
                            pthread_mutex_lock(&g_font_state_lock);
                            g_translated_managed_texts.insert("\xE8\xB4\xAF\xE7\xA9\xBF");
                            pthread_mutex_unlock(&g_font_state_lock);
                        }
                    }
                    const std::string final_text = read_managed_string_value(replacement);
                    if (final_text == "\xE8\xB4\xAF\xE7\xA9\xBF" && replacement != value) {
                        uint64_t fixes = g_wedge_outis_skill_fixes.fetch_add(
                                1, std::memory_order_relaxed) + 1;
                        if (fixes <= 30 || fixes % 100 == 0) {
                            LT_LOGI("Resolved contextual skill name=贯穿 at data layer identity=%s fixes=%llu",
                                    identity.c_str(), static_cast<unsigned long long>(fixes));
                        }
                    }
                }
                if (replacement != value) g_field_set_value(instance, field, replacement);
            } else {
                translate_string_collection_elements(value, context_prefix);
            }
        }
    }
}

bool is_nested_text_field(const char *name) {
    if (name == nullptr) return false;
    static const char *const fields[] = {
            "levelList", "levellist", "coinList", "coinlist",
            "coinDescs", "coindescs", "options", "storyList", "storylist",
            "simpleDesc", "simpledesc", "stageList", "stagelist",
            "nameList", "namelist", "effects", "texts", "textsEffects", "textseffects"
    };
    for (const char *field : fields) {
        if (strcmp(name, field) == 0) return true;
    }
    return false;
}

void translate_object_graph_impl(void *instance, int depth,
                                 std::unordered_set<void *> *visited,
                                 const std::string &inherited_identity = std::string()) {
    if (instance == nullptr || depth > 4 || visited == nullptr ||
        !visited->insert(instance).second) {
        return;
    }
    const std::string own_identity = read_object_stable_identity(instance);
    const std::string effective_identity =
            !inherited_identity.empty() ? inherited_identity : own_identity;
    translate_object_string_fields(instance, effective_identity);
    if (g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_value == nullptr || g_class_get_method == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            const std::string canonical_field = canonical_reflection_field_name(field_name);
            if (!is_nested_text_field(canonical_field.c_str())) continue;
            void *list = nullptr;
            g_field_get_value(instance, field, &list);
            void *list_class = list == nullptr ? nullptr : g_object_get_class(list);
            const void *count_method = list_class == nullptr ? nullptr :
                    g_class_get_method(list_class, "get_Count", 0);
            const void *item_method = list_class == nullptr ? nullptr :
                    g_class_get_method(list_class, "get_Item", 1);
            if (count_method == nullptr || item_method == nullptr) continue;
            void *exception = nullptr;
            void *boxed_count = g_runtime_invoke(count_method, list, nullptr, &exception);
            int32_t *count_value = exception == nullptr && boxed_count != nullptr ?
                    static_cast<int32_t *>(g_object_unbox(boxed_count)) : nullptr;
            int32_t count = count_value == nullptr ? 0 : *count_value;
            if (count < 0 || count > 512) continue;
            uint64_t nested_hits = g_nested_list_hits.fetch_add(1, std::memory_order_relaxed) + 1;
            if (nested_hits == 1 || nested_hits % 1000 == 0) {
                LT_LOGI("Nested text list traversal hits=%llu field=%s count=%d depth=%d",
                        static_cast<unsigned long long>(nested_hits), field_name, count, depth);
            }
            for (int32_t index = 0; index < count; ++index) {
                void *args[] = {&index};
                exception = nullptr;
                void *child = g_runtime_invoke(item_method, list, args, &exception);
                if (exception == nullptr && child != nullptr) {
                    translate_object_graph_impl(
                            child, depth + 1, visited, effective_identity);
                }
            }
        }
    }
}

void translate_object_graph(void *instance) {
    std::unordered_set<void *> visited;
    translate_object_graph_impl(instance, 0, &visited);
}

bool read_collection_count(void *collection, int32_t *count);
void *read_collection_item(void *collection, int32_t index);

typedef void *(*acquisition0_fn)(void *, const void *);
typedef void *(*acquisition1_fn)(void *, void *, const void *);
typedef void *(*acquisition2_fn)(void *, void *, void *, const void *);
const size_t kAcquisitionSlots = 64;
acquisition0_fn g_acquisition0[kAcquisitionSlots] = {};
acquisition1_fn g_acquisition1[kAcquisitionSlots] = {};
acquisition2_fn g_acquisition2[kAcquisitionSlots] = {};
std::string g_acquisition1_battle_hint_tables[kAcquisitionSlots];
std::string g_acquisition2_battle_hint_tables[kAcquisitionSlots];
bool g_acquisition1_is_lyrics[kAcquisitionSlots] = {};
bool g_acquisition2_is_lyrics[kAcquisitionSlots] = {};

const size_t kKeywordTextGetterSlots = 8;
typedef void *(*keyword_text_getter_fn)(void *, void *);
keyword_text_getter_fn g_keyword_text_getters[kKeywordTextGetterSlots] = {};
std::string g_keyword_text_getter_classes[kKeywordTextGetterSlots];
bool g_keyword_text_getter_object_arrays[kKeywordTextGetterSlots] = {};

/**
 * Resolves a translated keyword name by the stable ID passed to a game
 * TextData GetText method. The caller keeps ownership of clickable markup.
 */
void *translated_keyword_alias_for_key(void *key, bool object_array) {
    if (key == nullptr || g_keyword_alias_index.empty()) return nullptr;
    std::string keyword_id;
    std::unordered_map<std::string, std::string>::const_iterator match =
            g_keyword_alias_index.end();
    if (!object_array) {
        keyword_id = read_managed_string_value(key);
        match = g_keyword_alias_index.find(keyword_id);
    } else {
        int32_t count = 0;
        if (!read_collection_count(key, &count)) return nullptr;
        count = std::min(std::max(count, 0), 16);
        for (int32_t index = 0; index < count; ++index) {
            void *item = read_collection_item(key, index);
            if (item == nullptr) continue;
            const std::string candidate = read_managed_string_value(item);
            if (candidate.empty()) continue;
            auto found = g_keyword_alias_index.find(candidate);
            if (found != g_keyword_alias_index.end()) {
                keyword_id = candidate;
                match = found;
                break;
            }
        }
    }
    if (keyword_id.empty() || match == g_keyword_alias_index.end() ||
        !is_usable_display_text(match->second)) return nullptr;
    void *replacement = new_managed_string(match->second);
    if (replacement == nullptr ||
        !remember_translation_owned_string(replacement)) {
        return nullptr;
    }
    remember_formatter_translation(match->second);
    pthread_mutex_lock(&g_font_state_lock);
    g_translated_managed_texts.insert(match->second);
    pthread_mutex_unlock(&g_font_state_lock);
    uint64_t hits = g_keyword_get_text_hits.fetch_add(
            1, std::memory_order_relaxed) + 1;
    if (hits <= 20 || hits % 500 == 0) {
        LT_LOGI("Translated keyword GetText hit=%llu id=%s",
                static_cast<unsigned long long>(hits), keyword_id.c_str());
    }
    return replacement;
}

void *invoke_keyword_text_getter(size_t slot, void *instance, void *key) {
    if (slot >= kKeywordTextGetterSlots || g_keyword_text_getters[slot] == nullptr) {
        return nullptr;
    }
    void *formatted = g_keyword_text_getters[slot](instance, key);
    void *translated = translate_managed_string(formatted);
    if (translated == formatted) {
        void *alias = translated_keyword_alias_for_key(
                key, g_keyword_text_getter_object_arrays[slot]);
        if (alias != nullptr) translated = alias;
    }
    return translated == nullptr ? formatted : translated;
}

#define DEFINE_KEYWORD_TEXT_GETTER(N) \
    void *replacement_keyword_text_getter_##N(void *instance, void *key) { \
        return invoke_keyword_text_getter(N, instance, key); \
    }
#define KEYWORD_TEXT_GETTER_SLOTS(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7)
KEYWORD_TEXT_GETTER_SLOTS(DEFINE_KEYWORD_TEXT_GETTER)
#undef DEFINE_KEYWORD_TEXT_GETTER
#define KEYWORD_TEXT_GETTER_ENTRY(N) replacement_keyword_text_getter_##N,
keyword_text_getter_fn const kKeywordTextGetterReplacements[] = {
        KEYWORD_TEXT_GETTER_SLOTS(KEYWORD_TEXT_GETTER_ENTRY)
};
#undef KEYWORD_TEXT_GETTER_ENTRY
#undef KEYWORD_TEXT_GETTER_SLOTS

bool keyword_text_formatter_class(const std::string &class_name) {
    return class_name == "TextData_BattleKeywords" ||
           class_name == "TextData_Buf" ||
           class_name == "TextData_BuffAbility" ||
           class_name == "TextData_KeywordDictionary";
}

bool battle_hint_table_name(
        const std::string &class_name, std::string *table_name) {
    static const std::string prefix("TextData_");
    if (table_name == nullptr ||
        class_name.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    std::string candidate = class_name.substr(prefix.size());
    if (candidate != "BattleHint" &&
        candidate.compare(0, strlen("BattleHint_"), "BattleHint_") != 0) {
        return false;
    }
    *table_name = std::move(candidate);
    return true;
}

void *invoke_acquisition0(size_t slot, void *instance, const void *method) {
    FormatterTranslationScope scope;
    translate_object_graph(instance);
    void *formatted = g_acquisition0[slot](instance, method);
    void *result = translate_managed_string(formatted, &scope.templates, scope.truncated);
    remember_formatter_result(&scope, result);
    return result;
}
void *invoke_acquisition1(size_t slot, void *instance, void *arg0, const void *method) {
    if (g_acquisition1_is_lyrics[slot]) {
        void *formatted = g_acquisition1[slot](instance, arg0, method);
        static std::atomic<uint64_t> raw_lyrics_calls{0};
        uint64_t n = raw_lyrics_calls.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 30) {
            LT_LOGI("Probe TextData_Lyrics acq1 slot=%zu call=%llu val=%s",
                    slot, static_cast<unsigned long long>(n),
                    read_managed_string_value(formatted).c_str());
        }
        return formatted;
    }
    FormatterTranslationScope scope;
    translate_object_graph(instance);
    void *formatted = g_acquisition1[slot](instance, arg0, method);
    void *result = translate_managed_string(formatted, &scope.templates, scope.truncated);
    if (result == formatted && !g_acquisition1_battle_hint_tables[slot].empty()) {
        void *battle_hint = translate_battle_hint_by_id(
                g_acquisition1_battle_hint_tables[slot], arg0, formatted);
        if (battle_hint != nullptr) result = battle_hint;
    }
    remember_formatter_result(&scope, result);
    return result;
}
void *invoke_acquisition2(size_t slot, void *instance, void *arg0, void *arg1,
                          const void *method) {
    if (g_acquisition2_is_lyrics[slot]) {
        void *formatted = g_acquisition2[slot](instance, arg0, arg1, method);
        static std::atomic<uint64_t> raw_lyrics_calls2{0};
        uint64_t n = raw_lyrics_calls2.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 30) {
            LT_LOGI("Probe TextData_Lyrics acq2 slot=%zu call=%llu val=%s",
                    slot, static_cast<unsigned long long>(n),
                    read_managed_string_value(formatted).c_str());
        }
        return formatted;
    }
    FormatterTranslationScope scope;
    translate_object_graph(instance);
    void *formatted = g_acquisition2[slot](instance, arg0, arg1, method);
    void *result = translate_managed_string(formatted, &scope.templates, scope.truncated);
    if (result == formatted && !g_acquisition2_battle_hint_tables[slot].empty()) {
        void *battle_hint = translate_battle_hint_by_id(
                g_acquisition2_battle_hint_tables[slot], arg0, formatted);
        if (battle_hint != nullptr) result = battle_hint;
    }
    remember_formatter_result(&scope, result);
    return result;
}

#define ACQUISITION_SLOTS(X) \
    X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) \
    X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) \
    X(16) X(17) X(18) X(19) X(20) X(21) X(22) X(23) \
    X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) \
    X(32) X(33) X(34) X(35) X(36) X(37) X(38) X(39) \
    X(40) X(41) X(42) X(43) X(44) X(45) X(46) X(47) \
    X(48) X(49) X(50) X(51) X(52) X(53) X(54) X(55) \
    X(56) X(57) X(58) X(59) X(60) X(61) X(62) X(63)
#define DEFINE_ACQUISITION_WRAPPERS(N) \
    void *replacement_acquisition0_##N(void *i, const void *m) { \
        return invoke_acquisition0(N, i, m); \
    } \
    void *replacement_acquisition1_##N(void *i, void *a, const void *m) { \
        return invoke_acquisition1(N, i, a, m); \
    } \
    void *replacement_acquisition2_##N(void *i, void *a, void *b, const void *m) { \
        return invoke_acquisition2(N, i, a, b, m); \
    }
ACQUISITION_SLOTS(DEFINE_ACQUISITION_WRAPPERS)
#undef DEFINE_ACQUISITION_WRAPPERS
#define ACQUISITION0_ENTRY(N) replacement_acquisition0_##N,
#define ACQUISITION1_ENTRY(N) replacement_acquisition1_##N,
#define ACQUISITION2_ENTRY(N) replacement_acquisition2_##N,
acquisition0_fn const kAcquisition0Replacements[] = {ACQUISITION_SLOTS(ACQUISITION0_ENTRY)};
acquisition1_fn const kAcquisition1Replacements[] = {ACQUISITION_SLOTS(ACQUISITION1_ENTRY)};
acquisition2_fn const kAcquisition2Replacements[] = {ACQUISITION_SLOTS(ACQUISITION2_ENTRY)};
#undef ACQUISITION0_ENTRY
#undef ACQUISITION1_ENTRY
#undef ACQUISITION2_ENTRY
#undef ACQUISITION_SLOTS

bool apply_chinese_material_underlay(void *material, bool force);
void apply_chinese_font_materials();
void apply_chinese_font_materials_for(void *asset);
bool find_tmp_component_state(void *instance, TmpComponentState *state);
void *ensure_translated_tmp_material(void *instance);
void *invoke_object_getter(const void *method_info, void *instance);
void clear_tmp_font_fallback_table(void *asset);
void prepend_tmp_font_fallback(void *asset, void *chinese_font);
bool is_mirror_dungeon_gift_or_shop_name(const std::string &component_name,
                                         const std::string &parent_name);
bool should_preserve_source_material_color(
        void *instance, const TmpComponentState &state,
        const std::string &component_name, const std::string &parent_name);
bool is_battle_winrate_control(
        const std::string &component_name, const std::string &parent_name,
        const std::string &display_text = std::string());
bool is_top_battle_state_control(
        const std::string &component_name, const std::string &parent_name);
bool is_bottom_battle_status_control(
        const std::string &component_name, const std::string &parent_name);
bool is_battle_skill_banner_control(
        const std::string &component_name, const std::string &parent_name);
void refresh_tmp_visual_colors(void *instance);
void restore_tmp_visual_colors(
        void *instance, const TmpComponentState &state);
bool refresh_tmp_source_material_style(
        void *instance, TmpComponentState *state);
void *preferred_chinese_font(const TmpComponentState &state, const std::string &component_name,
                             const std::string &parent_name);

bool pin_managed_font(void *asset, uintptr_t *handle, const char *label) {
    if (asset == nullptr || handle == nullptr || g_gchandle_new == nullptr ||
        g_gchandle_free == nullptr) {
        return false;
    }
    uintptr_t pinned = g_gchandle_new(asset, true);
    if (pinned == 0) {
        LT_LOGW("Unable to pin %s asset=%p; translation font disabled", label, asset);
        return false;
    }
    if (*handle != 0) g_gchandle_free(*handle);
    *handle = pinned;
    LT_LOGI("Pinned %s asset=%p handle=%llu", label, asset,
            static_cast<unsigned long long>(pinned));
    return true;
}

bool ui_font_has_character(void *font, uint16_t codepoint) {
    if (font == nullptr || g_ui_font_has_character_info == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    uint16_t argument = codepoint;
    void *args[] = {&argument};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_ui_font_has_character_info, font, args, &exception);
    if (exception != nullptr || boxed == nullptr) return false;
    const bool *value = static_cast<const bool *>(g_object_unbox(boxed));
    return value != nullptr && *value;
}

std::string ui_font_missing_probe_glyphs(void *font) {
    static const struct {
        uint16_t codepoint;
        const char *label;
    } probes[] = {
            {0x63a2, "探"}, {0x7d22, "索"}, {0x7ed3, "结"}, {0x675f, "束"},
            {0x5956, "奖"}, {0x52b1, "励"}, {0x6bcf, "每"}, {0x5468, "周"},
            {0x52a0, "加"}, {0x6210, "成"}, {0x653e, "放"}, {0x5f03, "弃"},
    };
    if (font == nullptr || g_ui_font_has_character_info == nullptr) {
        return "unavailable";
    }
    std::string missing;
    for (const auto &probe : probes) {
        if (ui_font_has_character(font, probe.codepoint)) continue;
        if (!missing.empty()) missing += ',';
        missing += probe.label;
    }
    return missing.empty() ? "none" : missing;
}

bool ensure_tmp_font() {
    pthread_mutex_lock(&g_lock);
    if (!g_font_attempted) {
        g_font_attempted = true;
        std::string font_base(g_active_pointer);
        size_t separator = font_base.find_last_of('/');
        if (separator != std::string::npos) font_base.resize(separator);
        separator = font_base.find_last_of('/');
        if (separator != std::string::npos) font_base.resize(separator);
        std::string custom_font = font_base + "/runtime-font/CustomChineseFont.ttf";
        std::string bundled_bold_font = font_base + "/runtime-font/ChineseFontBold-a56a06f1.ttf";
        std::string bundled_font = font_base + "/runtime-font/ChineseFont-6541a94a.ttf";
        struct stat bundled_stat = {};
        struct stat bundled_bold_stat = {};
        struct stat custom_stat = {};
        const bool has_custom_font =
                stat(custom_font.c_str(), &custom_stat) == 0 && custom_stat.st_size > 102400;
        const bool has_bundled_bold =
                stat(bundled_bold_font.c_str(), &bundled_bold_stat) == 0 &&
                bundled_bold_stat.st_size > 102400;
        // 描边与字面膨胀已经清零，主字体按“汉化包自定义 > 内置 Sarasa Bold > 内置 Regular”选择，
        // 导入不含字体文件的轻量汉化包时也默认保持接近原版的 Bold 字重。
        std::string font_file = has_custom_font ? custom_font :
                (has_bundled_bold ? bundled_bold_font : bundled_font);
        LT_LOGI("Preparing TMP Chinese font asset from path=%s", font_file.c_str());
        void *font_path = new_managed_string(font_file);
        int32_t face_index = 0;
        int32_t sampling_size = 32;
        int32_t atlas_padding = 9;
        int32_t render_mode = 4169;  // GlyphRenderMode.SDFAA.
        // The bundled Sarasa CJK face has substantially larger glyph contours
        // than the system fallback.  A 1024 atlas fills during the first skill
        // screen and TMP then drops glyphs that were already visible.
        int32_t atlas_width = 4096;
        int32_t atlas_height = 4096;
        int32_t population_mode = 1;  // AtlasPopulationMode.Dynamic.
        uint8_t multi_atlas = 1;
        void *asset_args[] = {
                font_path, &face_index, &sampling_size, &atlas_padding, &render_mode,
                &atlas_width, &atlas_height, &population_mode, &multi_atlas
        };
        void *exception = nullptr;
        if (font_path != nullptr && g_runtime_invoke != nullptr) {
            g_tmp_font_asset = g_runtime_invoke(
                    g_create_tmp_font_info, nullptr, asset_args, &exception);
        }
        if (g_tmp_font_asset == nullptr && font_file != bundled_bold_font && has_bundled_bold) {
            LT_LOGW("Custom TMP Chinese font failed to load; falling back to bundled bold=%s",
                    bundled_bold_font.c_str());
            font_file = bundled_bold_font;
            void *fallback_bold_path = new_managed_string(bundled_bold_font);
            asset_args[0] = fallback_bold_path;
            exception = nullptr;
            if (fallback_bold_path != nullptr && g_runtime_invoke != nullptr) {
                g_tmp_font_asset = g_runtime_invoke(
                        g_create_tmp_font_info, nullptr, asset_args, &exception);
            }
        }
        if (g_tmp_font_asset == nullptr && font_file != bundled_font) {
            LT_LOGW("Primary TMP Chinese font failed to load; falling back to bundled regular=%s",
                    bundled_font.c_str());
            void *fallback_path = new_managed_string(bundled_font);
            asset_args[0] = fallback_path;
            exception = nullptr;
            if (fallback_path != nullptr && g_runtime_invoke != nullptr) {
                g_tmp_font_asset = g_runtime_invoke(
                        g_create_tmp_font_info, nullptr, asset_args, &exception);
            }
        }
        if (g_tmp_font_asset != nullptr &&
            !pin_managed_font(g_tmp_font_asset, &g_tmp_font_handle, "TMP Chinese font")) {
            // The raw runtime-invoke return value is not GC-visible by itself.
            // Never publish an unrooted wrapper to arbitrary TMP components.
            g_tmp_font_asset = nullptr;
        }
        if (g_tmp_font_asset != nullptr) {
            clear_tmp_font_fallback_table(g_tmp_font_asset);
            // 战斗技能与横幅在手机端会被缩到约 20～30px。正文继续使用 Bold，
            // 这类短标题额外加载 Regular，避免粗字重叠加后字腔发黑。
            if (stat(bundled_font.c_str(), &bundled_stat) == 0 &&
                bundled_stat.st_size > 102400) {
                void *regular_path = new_managed_string(bundled_font);
                void *regular_exception = nullptr;
                int32_t regular_atlas_width = 2048;
                int32_t regular_atlas_height = 2048;
                void *regular_args[] = {
                        regular_path, &face_index, &sampling_size, &atlas_padding, &render_mode,
                        &regular_atlas_width, &regular_atlas_height,
                        &population_mode, &multi_atlas
                };
                if (regular_path != nullptr && g_runtime_invoke != nullptr) {
                    g_tmp_regular_font_asset = g_runtime_invoke(
                            g_create_tmp_font_info, nullptr, regular_args, &regular_exception);
                }
                if (g_tmp_regular_font_asset != nullptr &&
                    !pin_managed_font(g_tmp_regular_font_asset, &g_tmp_regular_font_handle,
                                      "TMP Chinese Regular font")) {
                    g_tmp_regular_font_asset = nullptr;
                }
                if (g_tmp_regular_font_asset != nullptr) {
                    clear_tmp_font_fallback_table(g_tmp_regular_font_asset);
                }
                LT_LOGI("Dynamic CJK Regular font path=%s tmpFont=%p exception=%p",
                        bundled_font.c_str(), g_tmp_regular_font_asset, regular_exception);
            }
        }
        // 少数旧界面仍使用 UnityEngine.UI.Text，TMP_FontAsset 无法直接赋给它们。
        // 使用 Android 的 sans-serif-medium 复合字体族，并按字符回退到设备中文字体，
        // 让旧式导航和按钮文字不再比 TMP 正文明显偏细。
        void *ui_exception = nullptr;
        void *ui_font_name = new_managed_string("sans-serif-medium");
        int32_t ui_font_size = 32;
        void *ui_font_args[] = {ui_font_name, &ui_font_size};
        if (ui_font_name != nullptr && g_create_dynamic_font_info != nullptr &&
            g_runtime_invoke != nullptr) {
            g_ui_font = g_runtime_invoke(
                    g_create_dynamic_font_info, nullptr, ui_font_args, &ui_exception);
        }
        if (g_ui_font != nullptr &&
            !pin_managed_font(g_ui_font, &g_ui_font_handle, "UI Chinese font")) {
            g_ui_font = nullptr;
        }
        void *fallback_list = nullptr;
        void *add_exception = nullptr;
        if (g_tmp_font_asset != nullptr && exception == nullptr &&
            g_get_fallback_fonts_info != nullptr && g_class_get_method != nullptr) {
            fallback_list = g_runtime_invoke(
                    g_get_fallback_fonts_info, nullptr, nullptr, &add_exception);
            void *list_class = fallback_list == nullptr ? nullptr :
                    g_object_get_class(fallback_list);
            const void *add_method = list_class == nullptr ? nullptr :
                    g_class_get_method(list_class, "Add", 1);
            // Keep the game's original fallback table. Replacing it with the
            // Chinese fonts changes battle labels that intentionally rely on the
            // Japanese fallback chain, making their SDF materials unreadable.
            // Append the Chinese faces so translated glyphs can still fall back.
            void *add_args[] = {g_tmp_font_asset};
            if (add_method != nullptr) {
                g_runtime_invoke(add_method, fallback_list, add_args, &add_exception);
            }
            if (g_tmp_regular_font_asset != nullptr && add_method != nullptr) {
                void *regular_args[] = {g_tmp_regular_font_asset};
                g_runtime_invoke(add_method, fallback_list, regular_args, &add_exception);
            }
            LT_LOGI("Registered TMP fallback font list=%p add=%p exception=%p",
                    fallback_list, add_method, add_exception);
        }
        LT_LOGI("Dynamic CJK TMP font creation path=%s face=%d tmpFont=%p exception=%p",
                font_file.c_str(), face_index,
                g_tmp_font_asset, exception);
        LT_LOGI("Dynamic CJK UI font creation family=sans-serif-medium size=%d"
                " uiFont=%p exception=%p hasCharacter=%p missingProbeGlyphs=%s",
                ui_font_size, g_ui_font, ui_exception,
                g_ui_font_has_character_info,
                ui_font_missing_probe_glyphs(g_ui_font).c_str());
    }
    bool ready = g_tmp_font_asset != nullptr;
    pthread_mutex_unlock(&g_lock);
    if (ready) {
        apply_chinese_font_materials();
    }
    return ready;
}

bool invoke_float_getter(const void *method_info, void *instance, float *value) {
    if (method_info == nullptr || instance == nullptr || value == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(value, unboxed, sizeof(*value));
    return true;
}

void invoke_float_setter(const void *method_info, void *instance, float value) {
    if (method_info == nullptr || instance == nullptr || g_runtime_invoke == nullptr) return;
    void *args[] = {&value};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

bool invoke_color_getter(const void *method_info, void *instance, float color[4]) {
    if (method_info == nullptr || instance == nullptr || color == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(color, unboxed, sizeof(float) * 4);
    return true;
}

void invoke_color_setter(const void *method_info, void *instance,
                         const float color[4]) {
    if (method_info == nullptr || instance == nullptr || color == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    void *args[] = {const_cast<float *>(color)};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

bool invoke_vertex_gradient_getter(
        const void *method_info, void *instance, float gradient[16]) {
    if (method_info == nullptr || instance == nullptr || gradient == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(gradient, unboxed, sizeof(float) * 16);
    return true;
}

void invoke_vertex_gradient_setter(
        const void *method_info, void *instance, const float gradient[16]) {
    if (method_info == nullptr || instance == nullptr || gradient == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    void *args[] = {const_cast<float *>(gradient)};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

bool invoke_bool_getter(const void *method_info, void *instance, bool *value) {
    if (method_info == nullptr || instance == nullptr || value == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    uint8_t raw = 0;
    memcpy(&raw, unboxed, sizeof(raw));
    *value = raw != 0;
    return true;
}

bool invoke_font_has_character(const void *method_info, void *font, int32_t character) {
    if (method_info == nullptr || font == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *args[] = {&character};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, font, args, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    uint8_t raw = 0;
    memcpy(&raw, unboxed, sizeof(raw));
    return raw != 0;
}

bool is_cjk_display_character(char16_t character) {
    return (character >= 0x3040 && character <= 0x30ff) ||
           (character >= 0x31f0 && character <= 0x31ff) ||
           (character >= 0x3400 && character <= 0x4dbf) ||
           (character >= 0x4e00 && character <= 0x9fff) ||
           (character >= 0xf900 && character <= 0xfaff) ||
           (character >= 0xff66 && character <= 0xff9f);
}

/**
 * Returns true when the original component font would have to use a per-glyph
 * fallback for this CJK display string. This is the signature of a dynamically
 * composed translation that was not present in the exact translated-string
 * registry: shared Han characters stay in the Japanese font while simplified-
 * only characters fall through to the appended Chinese fallback.
 */
bool text_requires_chinese_primary_font(void *font, const std::string &text) {
    if (font == nullptr || g_tmp_font_has_character_info == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    std::u16string utf16;
    if (!utf8_to_utf16(text, &utf16)) return false;
    size_t checked = 0;
    for (char16_t character : utf16) {
        if (!is_cjk_display_character(character)) continue;
        if (!invoke_font_has_character(
                g_tmp_font_has_character_info, font, static_cast<int32_t>(character))) {
            return true;
        }
        // Formatted story text can be very long. A mixed-font CJK run exposes a
        // missing glyph well before this limit in every current UI layout.
        if (++checked >= 128) break;
    }
    return false;
}

bool try_add_font_characters(void *font, const std::string &text) {
    if (font == nullptr) return false;
    if (g_tmp_font_try_add_characters_info != nullptr && g_runtime_invoke != nullptr &&
        g_object_unbox != nullptr) {
        void *managed_text = new_managed_string(text);
        if (managed_text != nullptr) {
            uint8_t include_fallbacks = 0;
            void *args[] = {managed_text, &include_fallbacks};
            void *exception = nullptr;
            void *boxed = g_runtime_invoke(
                    g_tmp_font_try_add_characters_info, font, args, &exception);
            void *result = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
            if (result != nullptr) {
                uint8_t added = 0;
                memcpy(&added, result, sizeof(added));
                if (added != 0) {
                    apply_chinese_font_materials_for(font);
                    return true;
                }
            }
        }
    }
    return false;
}

size_t preload_cjk_glyphs(void *font, const std::string &text) {
    if (font == nullptr || (g_tmp_font_has_character_info == nullptr &&
                            g_tmp_font_try_add_characters_info == nullptr)) return 0;
    if (try_add_font_characters(font, text)) return 0;
    std::u16string utf16;
    if (!utf8_to_utf16(text, &utf16)) return 0;
    size_t checked = 0;
    size_t added = 0;
    for (char16_t character : utf16) {
        if (!is_cjk_display_character(character)) continue;
        bool present = invoke_font_has_character(
                g_tmp_font_has_character_info, font,
                static_cast<int32_t>(character));
        if (!present) ++added;
        if (++checked >= 256) break;
    }
    return added;
}

bool force_tmp_mesh_update(void *instance) {
    if (instance == nullptr || g_tmp_force_mesh_update_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return false;
    }
    void *exception = nullptr;
    if (g_tmp_force_mesh_update_arg_count >= 2) {
        uint8_t ignore_active_state = 1;
        uint8_t force_text_reparsing = 1;
        void *args[] = {&ignore_active_state, &force_text_reparsing};
        g_runtime_invoke(g_tmp_force_mesh_update_info, instance, args, &exception);
    } else if (g_tmp_force_mesh_update_arg_count == 1) {
        uint8_t ignore_active_state = 1;
        void *args[] = {&ignore_active_state};
        g_runtime_invoke(g_tmp_force_mesh_update_info, instance, args, &exception);
    } else {
        g_runtime_invoke(g_tmp_force_mesh_update_info, instance, nullptr, &exception);
    }
    return exception == nullptr;
}

void invoke_bool_setter(const void *method_info, void *instance, bool value) {
    if (method_info == nullptr || instance == nullptr || g_runtime_invoke == nullptr) return;
    uint8_t raw = value ? 1 : 0;
    void *args[] = {&raw};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

bool invoke_int_getter(const void *method_info, void *instance, int32_t *value) {
    if (method_info == nullptr || instance == nullptr || value == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(method_info, instance, nullptr, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(value, unboxed, sizeof(*value));
    return true;
}

void invoke_int_setter(const void *method_info, void *instance, int32_t value) {
    if (method_info == nullptr || instance == nullptr || g_runtime_invoke == nullptr) return;
    void *args[] = {&value};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

void *invoke_object_getter(const void *method_info, void *instance) {
    if (method_info == nullptr || instance == nullptr || g_runtime_invoke == nullptr) return nullptr;
    void *exception = nullptr;
    void *result = g_runtime_invoke(method_info, instance, nullptr, &exception);
    return exception == nullptr ? result : nullptr;
}

void invoke_object_setter(const void *method_info, void *instance, void *value) {
    if (method_info == nullptr || instance == nullptr || g_runtime_invoke == nullptr) return;
    void *args[] = {value};
    void *exception = nullptr;
    g_runtime_invoke(method_info, instance, args, &exception);
}

struct ComponentRect {
    float width = 0.0f;
    float height = 0.0f;
    bool valid = false;
};

ComponentRect read_component_rect(void *instance, const void *get_rect_transform_info) {
    ComponentRect result;
    if (instance == nullptr || get_rect_transform_info == nullptr ||
        g_rect_transform_get_rect_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return result;
    }
    void *rect_transform = invoke_object_getter(get_rect_transform_info, instance);
    if (rect_transform == nullptr) return result;
    void *exception = nullptr;
    void *boxed_rect = g_runtime_invoke(
            g_rect_transform_get_rect_info, rect_transform, nullptr, &exception);
    void *unboxed_rect = exception == nullptr && boxed_rect != nullptr ?
            g_object_unbox(boxed_rect) : nullptr;
    if (unboxed_rect == nullptr) return result;
    // UnityEngine.Rect 的顺序为 x、y、width、height；这里只读取排版需要的后两个值。
    float rect_values[4] = {};
    memcpy(rect_values, unboxed_rect, sizeof(rect_values));
    result.width = rect_values[2];
    result.height = rect_values[3];
    result.valid = result.width > 0.0f && result.height > 0.0f &&
            result.width < 100000.0f && result.height < 100000.0f;
    return result;
}

std::string read_unity_object_name(void *instance) {
    std::string name;
    void *managed_name = invoke_object_getter(g_object_get_name_info, instance);
    if (managed_name == nullptr || g_string_length == nullptr || g_string_chars == nullptr) {
        return name;
    }
    int32_t length = g_string_length(managed_name);
    if (length < 0 || length > 1024 ||
        !utf16_to_utf8(g_string_chars(managed_name), length, &name)) {
        name.clear();
    }
    return name;
}

std::string read_managed_string_value(void *managed_text) {
    std::string value;
    if (managed_text == nullptr || g_string_length == nullptr ||
        g_string_chars == nullptr) {
        return value;
    }
    int32_t length = g_string_length(managed_text);
    if (length < 0 || length > 1024 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &value)) {
        value.clear();
    }
    return value;
}

std::string read_unity_parent_name(void *component) {
    void *transform = invoke_object_getter(g_component_get_transform_info, component);
    void *parent = invoke_object_getter(g_transform_get_parent_info, transform);
    return read_unity_object_name(parent);
}

std::vector<std::string> read_unity_ancestor_names(void *component, int32_t max_depth) {
    std::vector<std::string> names;
    void *current = invoke_object_getter(g_component_get_transform_info, component);
    for (int32_t depth = 0; depth < max_depth && current != nullptr; ++depth) {
        current = invoke_object_getter(g_transform_get_parent_info, current);
        if (current == nullptr) break;
        std::string name = read_unity_object_name(current);
        if (!name.empty()) names.push_back(name);
    }
    return names;
}

void log_short_text_diagnostic(const char *kind, void *instance, void *source_text,
                               void *replacement, bool translated) {
    if (kind == nullptr || instance == nullptr || g_string_length == nullptr ||
        g_string_chars == nullptr) return;
    int32_t source_length = source_text == nullptr ? -1 : g_string_length(source_text);
    int32_t result_length = replacement == nullptr ? -1 : g_string_length(replacement);
    std::string source;
    std::string result;
    if (source_length >= 0 && source_length <= 4096) {
        utf16_to_utf8(g_string_chars(source_text), source_length, &source);
    }
    if (result_length >= 0 && result_length <= 4096) {
        utf16_to_utf8(g_string_chars(replacement), result_length, &result);
    }
    static const char *const navigation_labels[] = {
            "罪人", "玻璃窗", "驾驶席", "放映室", "提取", "自动贩卖机"
    };
    bool navigation_text = std::any_of(
            std::begin(navigation_labels), std::end(navigation_labels),
            [&](const char *label) {
                return source == label || result == label;
            });
    bool empty_result = result_length <= 0;
    bool support_mapping = source == "サポート" || result == "助战" || result == "支援";
    bool wing_mapping = source == "翼" || source == "Wings" ||
            result == "翼" || result == "翅膀";
    if (!navigation_text && !empty_result && !support_mapping && !wing_mapping) return;
    uint64_t hits = g_short_text_diagnostics.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits > 240) return;
    std::string name = read_unity_object_name(instance);
    std::string parent = read_unity_parent_name(instance);
    LT_LOGI("Short text diagnostic %s instance=%p sourceChars=%d resultChars=%d"
            " translated=%d empty=%d support=%d wing=%d name=%s parent=%s source=%s result=%s",
            kind, instance, source_length, result_length, translated ? 1 : 0,
            empty_result ? 1 : 0, support_mapping ? 1 : 0, wing_mapping ? 1 : 0,
            name.c_str(), parent.c_str(),
            source.c_str(), result.c_str());
}

bool is_navigation_managed_text(void *managed_text) {
    if (managed_text == nullptr || g_string_length == nullptr || g_string_chars == nullptr) {
        return false;
    }
    int32_t length = g_string_length(managed_text);
    std::string text;
    if (length < 0 || length > 16 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &text)) {
        return false;
    }
    static const char *const labels[] = {
            "罪人", "玻璃窗", "驾驶席", "放映室", "提取", "自动贩卖机"
    };
    return std::any_of(std::begin(labels), std::end(labels),
                       [&](const char *label) { return text == label; });
}

struct MaterialOutlineStyle {
    float width = 0.0f;
    // 只记录中文材质自身的字面补偿，不读取或复制日文材质的膨胀设置。
    float face_dilate = 0.0f;
    float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool has_width = false;
    bool has_face_dilate = false;
    bool has_color = false;
};

bool read_material_float_property(void *material, const char *property, float *value) {
    if (material == nullptr || property == nullptr || value == nullptr ||
        g_material_get_float_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return false;
    void *args[] = {property_name};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_material_get_float_info, material, args, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(value, unboxed, sizeof(*value));
    return true;
}

void write_material_float_property(void *material, const char *property, float value) {
    if (material == nullptr || property == nullptr ||
        g_material_set_float_info == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return;
    void *args[] = {property_name, &value};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_float_info, material, args, &exception);
}

bool read_material_color_property(void *material, const char *property, float color[4]) {
    if (material == nullptr || property == nullptr || color == nullptr ||
        g_material_get_color_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return false;
    void *args[] = {property_name};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_material_get_color_info, material, args, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(color, unboxed, sizeof(float) * 4);
    return true;
}

void write_material_color_property(void *material, const char *property,
                                   const float color[4]) {
    if (material == nullptr || property == nullptr || color == nullptr ||
        g_material_set_color_info == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return;
    void *args[] = {property_name, const_cast<float *>(color)};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_color_info, material, args, &exception);
}

void *read_material_texture_property(void *material, const char *property) {
    if (material == nullptr || property == nullptr ||
        g_material_get_texture_info == nullptr || g_runtime_invoke == nullptr) {
        return nullptr;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return nullptr;
    void *args[] = {property_name};
    void *exception = nullptr;
    void *texture = g_runtime_invoke(
            g_material_get_texture_info, material, args, &exception);
    return exception == nullptr ? texture : nullptr;
}

void write_material_texture_property(
        void *material, const char *property, void *texture) {
    if (material == nullptr || property == nullptr || texture == nullptr ||
        g_material_set_texture_info == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return;
    void *args[] = {property_name, texture};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_texture_info, material, args, &exception);
}

bool read_material_keyword_property(void *material, const char *keyword, bool *enabled) {
    if (material == nullptr || keyword == nullptr || enabled == nullptr ||
        g_material_is_keyword_enabled_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *keyword_name = new_managed_string(keyword);
    if (keyword_name == nullptr) return false;
    void *args[] = {keyword_name};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_material_is_keyword_enabled_info, material, args, &exception);
    void *unboxed = exception == nullptr && boxed != nullptr ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    uint8_t value = 0;
    memcpy(&value, unboxed, sizeof(value));
    *enabled = value != 0;
    return true;
}

void write_material_keyword_property(void *material, const char *keyword, bool enabled) {
    if (material == nullptr || keyword == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    const void *method_info = enabled ? g_material_enable_keyword_info :
            g_material_disable_keyword_info;
    if (method_info == nullptr) return;
    void *keyword_name = new_managed_string(keyword);
    if (keyword_name == nullptr) return;
    void *args[] = {keyword_name};
    void *exception = nullptr;
    g_runtime_invoke(method_info, material, args, &exception);
}

MaterialVisualStyle read_material_visual_style(void *material) {
    MaterialVisualStyle style;
    if (material == nullptr) return style;
    style.has_face_dilate = read_material_float_property(
            material, "_FaceDilate", &style.face_dilate);
    style.has_outline_width = read_material_float_property(
            material, "_OutlineWidth", &style.outline_width);
    style.has_outline_softness = read_material_float_property(
            material, "_OutlineSoftness", &style.outline_softness);
    style.has_underlay_offset_x = read_material_float_property(
            material, "_UnderlayOffsetX", &style.underlay_offset_x);
    style.has_underlay_offset_y = read_material_float_property(
            material, "_UnderlayOffsetY", &style.underlay_offset_y);
    style.has_underlay_dilate = read_material_float_property(
            material, "_UnderlayDilate", &style.underlay_dilate);
    style.has_underlay_softness = read_material_float_property(
            material, "_UnderlaySoftness", &style.underlay_softness);
    style.has_gradient_scale = read_material_float_property(
            material, "_GradientScale", &style.gradient_scale);
    style.has_scale_ratio_a = read_material_float_property(
            material, "_ScaleRatioA", &style.scale_ratio_a);
    style.has_scale_ratio_b = read_material_float_property(
            material, "_ScaleRatioB", &style.scale_ratio_b);
    style.has_scale_ratio_c = read_material_float_property(
            material, "_ScaleRatioC", &style.scale_ratio_c);
    style.has_texture_width = read_material_float_property(
            material, "_TextureWidth", &style.texture_width);
    style.has_texture_height = read_material_float_property(
            material, "_TextureHeight", &style.texture_height);
    style.has_face_color = read_material_color_property(
            material, "_FaceColor", style.face_color);
    style.has_outline_color = read_material_color_property(
            material, "_OutlineColor", style.outline_color);
    style.has_underlay_color = read_material_color_property(
            material, "_UnderlayColor", style.underlay_color);
    return style;
}

float material_effect_ratio(
        const MaterialVisualStyle &source, const MaterialVisualStyle &target,
        bool underlay) {
    const float source_scale = source.gradient_scale *
            (underlay ? source.scale_ratio_b : source.scale_ratio_a);
    const float target_scale = target.gradient_scale *
            (underlay ? target.scale_ratio_b : target.scale_ratio_a);
    if (!std::isfinite(source_scale) || !std::isfinite(target_scale) ||
        source_scale <= 0.0001f || target_scale <= 0.0001f) {
        return 1.0f;
    }
    return source_scale / target_scale;
}

bool is_info_title_control(const std::string &component, const std::string &parent) {
    return component == "[Text]Name" && parent == "Prefab_UnitInfoPersonalityNameTag";
}

enum class InfoTitleUnderlay { Default, Personality, Ego };

// Unit information can bind its title preset after set_text, then reuse the
// same TMP object for a different preset. Always inspect the live source.
InfoTitleUnderlay info_title_underlay(
        const std::string &component, const std::string &parent,
        void *source, const MaterialVisualStyle &style) {
    if (!is_info_title_control(component, parent) || !source ||
        !style.has_underlay_color || style.underlay_color[3] <= 0.001f) {
        return InfoTitleUnderlay::Default;
    }
    const std::string name = read_unity_object_name(source);
    const bool personality = name == "Corporate-Logo-Bold-ver2 SDF UnderLine" ||
            name == "Corporate-Logo-Bold-ver2 SDF UnderLine (Instance)";
    const bool ego = (name == "Corporate-Logo-Bold-ver2 SDF informationTitlePlayer" ||
                      name == "Corporate-Logo-Bold-ver2 SDF informationTitlePlayer (Instance)") &&
            style.has_face_color && style.face_color[3] > 0.001f &&
            std::max({style.face_color[0], style.face_color[1], style.face_color[2]}) < 0.5f;
    bool enabled = false;
    if ((!personality && !ego) ||
        !read_material_keyword_property(source, "UNDERLAY_ON", &enabled) || !enabled) {
        return InfoTitleUnderlay::Default;
    }
    return personality ? InfoTitleUnderlay::Personality : InfoTitleUnderlay::Ego;
}

// TMP scales underlay displacement by GradientScale * ScaleRatioC. Always
// derive the offset from the source preset, never from a previously styled clone.
float personality_underlay_ratio(const MaterialVisualStyle &style, void *target) {
    float gradient = 0.0f, ratio_c = 0.0f;
    if (!style.has_gradient_scale || !style.has_scale_ratio_c ||
        !read_material_float_property(target, "_GradientScale", &gradient) ||
        !read_material_float_property(target, "_ScaleRatioC", &ratio_c)) return 0.0f;
    const float source_scale = style.gradient_scale * style.scale_ratio_c;
    const float target_scale = gradient * ratio_c;
    if (!std::isfinite(source_scale) || !std::isfinite(target_scale) ||
        source_scale <= 0.0001f || target_scale <= 0.0001f) return 0.0f;
    return source_scale / target_scale;
}

void trace_voice_face(void *material, limbus_voice::Scene scene,
                      limbus_voice::Stage stage, float gain) {
    using namespace limbus_voice;
    static thread_local TraceBudget budget;
    if (!budget.take(scene, stage, monotonic_time_ns())) return;
    float face[4] = {};
    const bool read = read_material_color_property(material, "_FaceColor", face);
    const char *action = stage == Stage::Create ? "create" : stage == Stage::Reuse ? "reuse" : "sync";
    if (scene == Scene::ExtractImpact || scene == Scene::ExtractSubtitle || scene == Scene::Uptie) {
        const char *control = scene == Scene::Uptie ? "uptie" :
                              scene == Scene::ExtractImpact ? "impact" : "subtitle";
        char entry[180];
        snprintf(entry, sizeof(entry), "face %s %s mat=%p gain=%.3f read=%d face=(%.3f,%.3f,%.3f,%.3f)",
                 control, action, material,
                 gain, int(read), face[0], face[1], face[2], face[3]);
        extract366::emit(entry);
        return;
    }
    timespec wall = {};
    clock_gettime(CLOCK_REALTIME, &wall);
    char line[240];
    snprintf(line, sizeof(line),
             "%lld.%03ld pid=%d [Voice365] %s %s gain=%.3f read=%d face=(%.3f,%.3f,%.3f,%.3f)",
             static_cast<long long>(wall.tv_sec), wall.tv_nsec / 1000000L, getpid(),
             scene == Scene::Result ? "result" : scene == Scene::Panel ? "panel" : "viewport",
             action,
             gain, int(read), face[0], face[1], face[2], face[3]);
    LT_LOGI("%s", line);
    limbus_trace::persist(limbus_trace::voice, std::string(line) + "\n");
}

void apply_material_visual_style(
        void *material, const MaterialVisualStyle &style,
        float face_dilate, bool preserve_source_outline, bool exact_source_style,
        InfoTitleUnderlay title_underlay, limbus_voice::Scene voice, limbus_voice::Stage stage) {
    if (material == nullptr) return;
    // Battle state materials are cloned from the source material and keep its
    // complete shader configuration. Only _MainTex is replaced with the
    // Chinese SDF atlas, so source-authored outline and underlay values remain
    // in the same coordinate system as the original Japanese text.
    const float transparent_black[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float outline_ratio = 1.0f;
    float underlay_ratio = 1.0f;
    if (preserve_source_outline) {
        if (!exact_source_style) {
            const MaterialVisualStyle target_style =
                    read_material_visual_style(material);
            outline_ratio = material_effect_ratio(
                    style, target_style, false);
            underlay_ratio = material_effect_ratio(
                    style, target_style, true);
        }
        const float applied_face_dilate = style.has_face_dilate ?
                style.face_dilate * outline_ratio : 0.0f;
        const float applied_outline_width = style.has_outline_width ?
                style.outline_width * outline_ratio : 0.0f;
        write_material_float_property(
                material, "_FaceDilate", applied_face_dilate);
        write_material_float_property(
                material, "_OutlineWidth", applied_outline_width);
        write_material_float_property(
                material, "_OutlineSoftness",
                style.has_outline_softness ? style.outline_softness : 0.0f);
        if (exact_source_style) {
            if (style.has_gradient_scale) {
                write_material_float_property(
                        material, "_GradientScale", style.gradient_scale);
            }
            if (style.has_scale_ratio_a) {
                write_material_float_property(
                        material, "_ScaleRatioA", style.scale_ratio_a);
            }
            if (style.has_scale_ratio_b) {
                write_material_float_property(
                        material, "_ScaleRatioB", style.scale_ratio_b);
            }
            if (style.has_scale_ratio_c) {
                write_material_float_property(
                        material, "_ScaleRatioC", style.scale_ratio_c);
            }
            if (style.has_texture_width) {
                write_material_float_property(
                        material, "_TextureWidth", style.texture_width);
            }
            if (style.has_texture_height) {
                write_material_float_property(
                        material, "_TextureHeight", style.texture_height);
            }
        }
        float outline_color[4];
        std::copy(style.outline_color, style.outline_color + 4, outline_color);
        write_material_color_property(material, "_OutlineColor", outline_color);
        const bool outline_enabled =
                applied_outline_width > 0.001f && style.has_outline_color &&
                style.outline_color[3] > 0.001f;
        write_material_keyword_property(material, "OUTLINE_ON", outline_enabled);
        write_material_keyword_property(material, "OUTLINE_OFF", !outline_enabled);
    } else {
        write_material_float_property(material, "_FaceDilate", face_dilate);
        write_material_float_property(
                material, "_OutlineWidth", limbus_text_layout::kChineseOutlineWidth);
        write_material_float_property(material, "_OutlineSoftness", 0.0f);
        write_material_color_property(material, "_OutlineColor", transparent_black);
        write_material_keyword_property(material, "OUTLINE_ON", false);
        write_material_keyword_property(material, "OUTLINE_OFF", true);
    }
    if (preserve_source_outline) {
        if (style.has_underlay_offset_x) {
            write_material_float_property(
                    material, "_UnderlayOffsetX",
                    style.underlay_offset_x * underlay_ratio);
        }
        if (style.has_underlay_offset_y) {
            write_material_float_property(
                    material, "_UnderlayOffsetY",
                    style.underlay_offset_y * underlay_ratio);
        }
        write_material_float_property(
                material, "_UnderlayDilate",
                style.has_underlay_dilate ?
                        style.underlay_dilate * underlay_ratio :
                        limbus_text_layout::kChineseUnderlayDilate);
        write_material_float_property(
                material, "_UnderlaySoftness",
                style.has_underlay_softness ?
                        style.underlay_softness : 0.0f);
        if (style.has_underlay_color) {
            write_material_color_property(
                    material, "_UnderlayColor", style.underlay_color);
        } else {
            write_material_color_property(material, "_UnderlayColor", transparent_black);
        }
        bool underlay_enabled = style.has_underlay_color &&
                style.underlay_color[3] > 0.001f;
        write_material_keyword_property(material, "UNDERLAY_ON", underlay_enabled);
        write_material_keyword_property(material, "UNDERLAY_OFF", !underlay_enabled);
    } else {
        float offset_x = (style.has_underlay_offset_x &&
                std::abs(style.underlay_offset_x) >= 0.08f) ?
                limbus_text_layout::cjk_underlay_offset(style.underlay_offset_x) :
                limbus_text_layout::kChineseTitleUnderlayOffsetX;
        float offset_y = (style.has_underlay_offset_y &&
                std::abs(style.underlay_offset_y) >= 0.10f) ?
                limbus_text_layout::cjk_underlay_offset(style.underlay_offset_y) :
                limbus_text_layout::kChineseTitleUnderlayOffsetY;
        if (title_underlay == InfoTitleUnderlay::Personality) {
            const float ratio = personality_underlay_ratio(style, material);
            if (ratio > 0.0f && std::isfinite(ratio)) {
                if (style.has_underlay_offset_x && std::isfinite(style.underlay_offset_x))
                    offset_x = limbus_text_layout::cjk_underlay_offset(style.underlay_offset_x * ratio);
                if (style.has_underlay_offset_y && std::isfinite(style.underlay_offset_y))
                    offset_y = limbus_text_layout::cjk_underlay_offset(style.underlay_offset_y * ratio);
            }
        }
        write_material_float_property(material, "_UnderlayOffsetX", offset_x);
        write_material_float_property(material, "_UnderlayOffsetY", offset_y);
        write_material_float_property(
                material, "_UnderlayDilate", limbus_text_layout::kChineseUnderlayDilate);
        write_material_float_property(material, "_UnderlaySoftness", 0.0f);
        const float black_underlay[4] = {
                0.0f, 0.0f, 0.0f, limbus_text_layout::kChineseUnderlayAlpha
        };
        write_material_color_property(material, "_UnderlayColor",
                title_underlay != InfoTitleUnderlay::Default ? style.underlay_color : black_underlay);
        write_material_keyword_property(material, "UNDERLAY_ON", true);
        write_material_keyword_property(material, "UNDERLAY_OFF", false);
    }
    if (voice != limbus_voice::Scene::None) {
        float face[4];
        limbus_voice::corrected_face(style.face_color, face);
        write_material_color_property(material, "_FaceColor", face);
        trace_voice_face(material, voice, stage, style.face_color[0]);
    } else if (style.has_face_color && style.face_color[3] > 0.001f) {
        write_material_color_property(material, "_FaceColor", style.face_color);
    } else if (!preserve_source_outline) {
        float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        write_material_color_property(material, "_FaceColor", white);
    }
}

MaterialOutlineStyle read_material_outline(void *material) {
    MaterialOutlineStyle style;
    if (material == nullptr || g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return style;
    }
    void *width_name = new_managed_string("_OutlineWidth");
    void *dilate_name = new_managed_string("_FaceDilate");
    void *color_name = new_managed_string("_OutlineColor");
    if (width_name != nullptr && g_material_get_float_info != nullptr) {
        void *args[] = {width_name};
        void *exception = nullptr;
        void *boxed = g_runtime_invoke(g_material_get_float_info, material, args, &exception);
        void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
        if (unboxed != nullptr) {
            memcpy(&style.width, unboxed, sizeof(style.width));
            style.has_width = true;
        }
    }
    if (dilate_name != nullptr && g_material_get_float_info != nullptr) {
        void *args[] = {dilate_name};
        void *exception = nullptr;
        void *boxed = g_runtime_invoke(g_material_get_float_info, material, args, &exception);
        void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
        if (unboxed != nullptr) {
            memcpy(&style.face_dilate, unboxed, sizeof(style.face_dilate));
            style.has_face_dilate = true;
        }
    }
    if (color_name != nullptr && g_material_get_color_info != nullptr) {
        void *args[] = {color_name};
        void *exception = nullptr;
        void *boxed = g_runtime_invoke(g_material_get_color_info, material, args, &exception);
        void *unboxed = exception == nullptr && boxed != nullptr ? g_object_unbox(boxed) : nullptr;
        if (unboxed != nullptr) {
            memcpy(style.color, unboxed, sizeof(style.color));
            style.has_color = true;
        }
    }
    return style;
}

void apply_material_outline(void *material, const MaterialOutlineStyle &style) {
    if (material == nullptr || !style.has_width || style.width <= 0.0001f ||
        g_runtime_invoke == nullptr) {
        return;
    }
    void *width_name = new_managed_string("_OutlineWidth");
    void *dilate_name = new_managed_string("_FaceDilate");
    void *color_name = new_managed_string("_OutlineColor");
    if (style.has_face_dilate && dilate_name != nullptr && g_material_set_float_info != nullptr) {
        // TMP 的填充阈值同时受描边宽度和字面膨胀影响；等宽补偿避免细笔画被黑边侵蚀。
        float dilate = style.face_dilate;
        void *args[] = {dilate_name, &dilate};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (width_name != nullptr && g_material_set_float_info != nullptr) {
        float width = style.width;
        void *args[] = {width_name, &width};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (color_name != nullptr && g_material_set_color_info != nullptr) {
        // 保持中文 SDF 自身的材质与图集，只设置黑色描边，不复制日文字体的膨胀参数。
        float black[4] = {0.0f, 0.0f, 0.0f,
                          style.has_color ? std::max(style.color[3], 0.95f) : 1.0f};
        void *args[] = {color_name, black};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_color_info, material, args, &exception);
    }
}

const void *find_inherited_runtime_method(void *instance, const char *name, int arg_count) {
    if (instance == nullptr || name == nullptr || g_object_get_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_method == nullptr) {
        return nullptr;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        const void *method = g_class_get_method(klass, name, arg_count);
        if (method != nullptr) return method;
    }
    return nullptr;
}

bool read_collection_count(void *collection, int32_t *count) {
    if (collection == nullptr || count == nullptr) return false;
    const void *length_method = find_inherited_runtime_method(collection, "get_Length", 0);
    if (length_method == nullptr) {
        length_method = find_inherited_runtime_method(collection, "get_Count", 0);
    }
    return length_method != nullptr && invoke_int_getter(length_method, collection, count) &&
            *count >= 0;
}

void *read_collection_item(void *collection, int32_t index) {
    if (collection == nullptr || index < 0) return nullptr;
    const void *item_method = find_inherited_runtime_method(collection, "GetValue", 1);
    if (item_method == nullptr) {
        item_method = find_inherited_runtime_method(collection, "get_Item", 1);
    }
    void *item = nullptr;
    if (item_method != nullptr && g_runtime_invoke != nullptr) {
        void *args[] = {&index};
        void *exception = nullptr;
        item = g_runtime_invoke(item_method, collection, args, &exception);
        if (exception != nullptr) item = nullptr;
    }
    if (item != nullptr) return item;
    // TMP's fontMaterials getter commonly returns a Material[] whose inherited
    // Array.GetValue wrapper is not always exposed through IL2CPP metadata.
    // Read the object-array vector directly in that case.
    bool array_like = find_inherited_runtime_method(collection, "get_Length", 0) != nullptr;
    if (!array_like) return nullptr;
    void *address = g_array_addr_with_size == nullptr ? nullptr :
            g_array_addr_with_size(
                    collection, static_cast<int32_t>(sizeof(void *)),
                    static_cast<uint32_t>(index));
    if (address == nullptr) {
        // IL2CPP's object-array ABI is stable on this arm64 runtime:
        // klass, monitor, bounds, max_length, vector[]. This fallback is only
        // used after confirming the object exposes Array.get_Length.
        constexpr size_t kIl2CppArrayVectorOffset = sizeof(void *) * 4;
        address = reinterpret_cast<unsigned char *>(collection) +
                kIl2CppArrayVectorOffset + static_cast<size_t>(index) * sizeof(void *);
    }
    if (address == nullptr) return nullptr;
    memcpy(&item, address, sizeof(item));
    return item;
}

void *read_named_object_field(void *instance, const char *const *names, size_t name_count) {
    if (instance == nullptr || names == nullptr || name_count == 0 ||
        g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_value == nullptr) {
        return nullptr;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            if (field_name == nullptr) continue;
            for (size_t index = 0; index < name_count; ++index) {
                if (strcmp(field_name, names[index]) != 0) continue;
                if (g_field_get_type != nullptr && g_class_from_type != nullptr &&
                    g_class_is_valuetype != nullptr) {
                    const void *ftype = g_field_get_type(field);
                    void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                    if (fklass != nullptr && g_class_is_valuetype(fklass)) {
                        return nullptr;
                    }
                }
                uint8_t value_buf[256] = {};
                g_field_get_value(instance, field, value_buf);
                void *value = nullptr;
                memcpy(&value, value_buf, sizeof(value));
                return value;
            }
        }
    }
    return nullptr;
}

void ensure_battle_hint_random_hook(void *list_obj);

bool read_instance_object_field_by_names(
        void *instance, const char *const *names, size_t name_count, void **out_value) {
    if (out_value != nullptr) *out_value = nullptr;
    if (instance == nullptr || names == nullptr || name_count == 0 ||
        g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_value == nullptr) {
        return false;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            const char *field_name = g_field_get_name(field);
            if (field_name == nullptr) continue;
            const std::string canonical = canonical_reflection_field_name(field_name);
            bool matched = false;
            for (size_t i = 0; i < name_count; ++i) {
                if (strcmp(field_name, names[i]) == 0 || canonical == names[i]) {
                    matched = true;
                    break;
                }
            }
            if (!matched) continue;
            if (g_field_get_type != nullptr && g_class_from_type != nullptr &&
                g_class_is_valuetype != nullptr) {
                const void *ftype = g_field_get_type(field);
                void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                if (fklass != nullptr && g_class_is_valuetype(fklass)) continue;
            }
            void *value = nullptr;
            g_field_get_value(instance, field, &value);
            if (out_value != nullptr) *out_value = value;
            return true;
        }
    }
    return false;
}

bool try_translate_battle_hint_item(
        void *item, const std::string &table_name,
        int *replaced_out, int *already_out, int *missed_out) {
    if (item == nullptr || g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_type == nullptr || g_field_get_value == nullptr ||
        g_field_set_value == nullptr || g_type_get_name == nullptr ||
        g_il2cpp_free == nullptr) {
        return false;
    }
    std::string identity = read_object_stable_identity(item);
    if (identity.compare(0, 3, "id=") != 0) {
        return false;
    }
    const std::string item_id = identity.substr(3);
    std::string translated;
    if (!lookup_battle_hint_translation_by_id(table_name, item_id, &translated)) {
        if (missed_out != nullptr) (*missed_out)++;
        return false;
    }
    bool touched = false;
    for (void *klass = g_object_get_class(item); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            const char *raw_name = g_field_get_name(field);
            if (raw_name == nullptr) continue;
            const std::string canonical = canonical_reflection_field_name(raw_name);
            if (canonical != "content" && canonical != "Content" &&
                canonical != "desc" && canonical != "text") {
                continue;
            }
            char *type_name = g_type_get_name(g_field_get_type(field));
            const bool is_string = type_name != nullptr && strcmp(type_name, "System.String") == 0;
            if (type_name != nullptr) g_il2cpp_free(type_name);
            if (!is_string) continue;
            void *current = nullptr;
            g_field_get_value(item, field, &current);
            const std::string current_text =
                    current == nullptr ? std::string() : read_managed_string_value(current);
            if (current_text == translated) {
                register_battle_hint_translated_string(translated);
                if (already_out != nullptr) (*already_out)++;
                touched = true;
                continue;
            }
            void *replacement = new_managed_string(translated);
            if (replacement == nullptr || !remember_translation_owned_string(replacement)) {
                continue;
            }
            g_field_set_value(item, field, replacement);
            register_battle_hint_translated_string(translated);
            if (replaced_out != nullptr) (*replaced_out)++;
            touched = true;
        }
    }
    return touched;
}

void translate_battle_hint_dictionary(
        void *dict_obj, const std::string &table_name,
        int *replaced_out, int *already_out, int *missed_out) {
    if (dict_obj == nullptr || g_object_get_class == nullptr || g_class_get_method == nullptr ||
        g_method_get_param_count == nullptr || g_method_get_param == nullptr ||
        g_type_get_name == nullptr || g_il2cpp_free == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return;
    }
    const void *contains_key = find_inherited_runtime_method(dict_obj, "ContainsKey", 1);
    const void *get_item = find_inherited_runtime_method(dict_obj, "get_Item", 1);
    const void *set_item = find_inherited_runtime_method(dict_obj, "set_Item", 2);
    if (contains_key == nullptr || get_item == nullptr) return;
    char *key_type = g_type_get_name(g_method_get_param(contains_key, 0));
    const bool string_key = key_type != nullptr && strcmp(key_type, "System.String") == 0;
    const bool int_key = key_type != nullptr && strcmp(key_type, "System.Int32") == 0;
    if (key_type != nullptr) g_il2cpp_free(key_type);
    if (!string_key && !int_key) return;
    if (g_method_get_return_type != nullptr && g_class_from_type != nullptr &&
        g_class_is_valuetype != nullptr) {
        const void *val_type = g_method_get_return_type(get_item);
        void *val_klass = val_type == nullptr ? nullptr : g_class_from_type(val_type);
        if (val_klass != nullptr && g_class_is_valuetype(val_klass)) {
            return;
        }
    }
    const std::string prefix = table_name + '\x1f';
    for (const auto &entry : g_battle_hint_index) {
        if (entry.first.compare(0, prefix.size(), prefix) != 0) continue;
        if (!is_usable_display_text(entry.second)) continue;
        const std::string id_str = entry.first.substr(prefix.size());
        void *managed_key = nullptr;
        int32_t int_id = 0;
        if (string_key) {
            managed_key = new_managed_string(id_str);
            if (managed_key == nullptr) continue;
        } else {
            char *endptr = nullptr;
            long parsed = strtol(id_str.c_str(), &endptr, 10);
            if (endptr == id_str.c_str() || *endptr != '\0') continue;
            int_id = static_cast<int32_t>(parsed);
        }
        void *contains_args[] = {string_key ? managed_key : static_cast<void *>(&int_id)};
        void *exception = nullptr;
        void *boxed_has = g_runtime_invoke(contains_key, dict_obj, contains_args, &exception);
        if (exception != nullptr || boxed_has == nullptr) continue;
        const bool exists = *static_cast<uint8_t *>(g_object_unbox(boxed_has)) != 0;
        if (!exists) continue;
        exception = nullptr;
        void *value = g_runtime_invoke(get_item, dict_obj, contains_args, &exception);
        if (exception != nullptr || value == nullptr) continue;
        void *val_klass = g_object_get_class(value);
        const char *val_name =
                (val_klass != nullptr && g_class_get_name != nullptr) ?
                g_class_get_name(val_klass) : nullptr;
        if (val_name != nullptr && strcmp(val_name, "String") == 0) {
            const std::string cur_text = read_managed_string_value(value);
            if (cur_text == entry.second) {
                register_battle_hint_translated_string(entry.second);
                if (already_out != nullptr) (*already_out)++;
                continue;
            }
            if (set_item != nullptr) {
                void *replacement = new_managed_string(entry.second);
                if (replacement != nullptr && remember_translation_owned_string(replacement)) {
                    void *set_args[] = {
                            string_key ? managed_key : static_cast<void *>(&int_id),
                            replacement
                    };
                    exception = nullptr;
                    g_runtime_invoke(set_item, dict_obj, set_args, &exception);
                    if (exception == nullptr) {
                        register_battle_hint_translated_string(entry.second);
                        if (replaced_out != nullptr) (*replaced_out)++;
                    }
                }
            }
        } else {
            try_translate_battle_hint_item(
                    value, table_name, replaced_out, already_out, missed_out);
        }
    }
}

void translate_battle_hint_collection_impl(
        void *node, const std::string &table_name, int depth,
        std::unordered_set<void *> *visited,
        int *items_out, int *replaced_out, int *already_out, int *missed_out) {
    if (node == nullptr || depth > 2 || visited == nullptr || !visited->insert(node).second) {
        return;
    }
    if (g_object_get_class == nullptr) return;
    void *klass = g_object_get_class(node);
    const char *klass_name =
            (klass != nullptr && g_class_get_name != nullptr) ? g_class_get_name(klass) : nullptr;
    if (klass_name != nullptr &&
        (strncmp(klass_name, "Dictionary`", 11) == 0 ||
         strstr(klass_name, "Dictionary") != nullptr)) {
        translate_battle_hint_dictionary(
                node, table_name, replaced_out, already_out, missed_out);
        return;
    }
    bool integer_indexed_sequence = find_inherited_runtime_method(node, "get_Length", 0) != nullptr;
    if (!integer_indexed_sequence && g_method_get_param_count != nullptr &&
        g_method_get_param != nullptr && g_type_get_name != nullptr && g_il2cpp_free != nullptr) {
        const void *get_item = find_inherited_runtime_method(node, "get_Item", 1);
        if (get_item != nullptr && g_method_get_param_count(get_item) == 1) {
            char *param0 = g_type_get_name(g_method_get_param(get_item, 0));
            integer_indexed_sequence = param0 != nullptr && strcmp(param0, "System.Int32") == 0;
            if (param0 != nullptr) g_il2cpp_free(param0);
        }
    }
    int32_t count = 0;
    if (integer_indexed_sequence && read_collection_count(node, &count) &&
        count > 0 && count <= 512) {
        for (int32_t i = 0; i < count; ++i) {
            void *item = read_collection_item(node, i);
            if (item == nullptr) continue;
            if (items_out != nullptr) (*items_out)++;
            try_translate_battle_hint_item(
                    item, table_name, replaced_out, already_out, missed_out);
        }
        return;
    }
    const void *get_data_list = find_inherited_runtime_method(node, "get_DataList", 0);
    if (get_data_list != nullptr && g_runtime_invoke != nullptr) {
        void *exception = nullptr;
        void *data_list = g_runtime_invoke(get_data_list, node, nullptr, &exception);
        if (exception == nullptr && data_list != nullptr) {
            translate_battle_hint_collection_impl(
                    data_list, table_name, depth + 1, visited,
                    items_out, replaced_out, already_out, missed_out);
        }
    }
    if (g_class_get_parent == nullptr || g_class_get_fields == nullptr ||
        g_field_get_name == nullptr || g_field_get_type == nullptr ||
        g_field_get_value == nullptr || g_type_get_name == nullptr ||
        g_il2cpp_free == nullptr) {
        return;
    }
    for (void *cur = klass; cur != nullptr; cur = g_class_get_parent(cur)) {
        const char *cur_name = g_class_get_name == nullptr ? nullptr : g_class_get_name(cur);
        if (cur_name != nullptr && strcmp(cur_name, "Object") == 0) break;
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(cur, &iterator)) != nullptr) {
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            if (g_class_from_type != nullptr && g_class_is_valuetype != nullptr) {
                const void *ftype = g_field_get_type(field);
                void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                if (fklass != nullptr && g_class_is_valuetype(fklass)) continue;
            }
            char *type_name = g_type_get_name(g_field_get_type(field));
            const bool is_string = type_name != nullptr && strcmp(type_name, "System.String") == 0;
            if (type_name != nullptr) g_il2cpp_free(type_name);
            if (is_string) continue;
            void *child = nullptr;
            g_field_get_value(node, field, &child);
            if (child == nullptr) continue;
            translate_battle_hint_collection_impl(
                    child, table_name, depth + 1, visited,
                    items_out, replaced_out, already_out, missed_out);
        }
    }
}

void translate_battle_hint_collection(
        void *list_obj, const std::string &table_name, const char *trigger) {
    if (list_obj == nullptr || table_name.empty() || g_battle_hint_index.empty()) return;
    ensure_battle_hint_random_hook(list_obj);
    std::unordered_set<void *> visited;
    int items = 0;
    int replaced = 0;
    int already = 0;
    int missed = 0;
    translate_battle_hint_collection_impl(
            list_obj, table_name, 0, &visited, &items, &replaced, &already, &missed);
    bool should_log = replaced > 0;
    if (!should_log) {
        char log_key[128] = {};
        snprintf(log_key, sizeof(log_key), "%s@%p:%d", table_name.c_str(), list_obj, items);
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        should_log = g_logged_battle_hint_syncs.insert(log_key).second;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (should_log) {
        LT_LOGI("BattleHint collection synced trigger=%s table=%s obj=%p"
                " items=%d replaced=%d already=%d missed=%d",
                trigger == nullptr ? "-" : trigger, table_name.c_str(), list_obj,
                items, replaced, already, missed);
    }
}

/** 递归遍历罪人自我介绍集合（List / Dictionary / JsonDataList），原地将 TextData_IntroduceCharacter 译为中文。 */
void translate_introduce_character_collection_impl(
        void *node, int depth, std::unordered_set<void *> *visited, int *items_out) {
    if (node == nullptr || depth > 2 || visited == nullptr || !visited->insert(node).second) {
        return;
    }
    if (g_object_get_class == nullptr) return;
    void *klass = g_object_get_class(node);
    const char *klass_name =
            (klass != nullptr && g_class_get_name != nullptr) ? g_class_get_name(klass) : nullptr;
    if (klass_name != nullptr &&
        (strncmp(klass_name, "TextData_IntroduceCharacter", 27) == 0 ||
         strcmp(klass_name, "TextData_Character") == 0)) {
        if (items_out != nullptr) (*items_out)++;
        translate_object_graph(node);
        return;
    }
    if (klass_name != nullptr &&
        (strncmp(klass_name, "Dictionary`", 11) == 0 ||
         strstr(klass_name, "Dictionary") != nullptr)) {
        const void *get_values = find_inherited_runtime_method(node, "get_Values", 0);
        if (get_values != nullptr && g_runtime_invoke != nullptr) {
            void *exception = nullptr;
            void *values = g_runtime_invoke(get_values, node, nullptr, &exception);
            if (exception == nullptr && values != nullptr) {
                const void *get_enum = find_inherited_runtime_method(values, "GetEnumerator", 0);
                if (get_enum != nullptr) {
                    void *enumerator = g_runtime_invoke(get_enum, values, nullptr, &exception);
                    if (exception == nullptr && enumerator != nullptr) {
                        ManagedObjectPin enum_pin(enumerator);
                        const void *move_next =
                                find_inherited_runtime_method(enumerator, "MoveNext", 0);
                        const void *get_current =
                                find_inherited_runtime_method(enumerator, "get_Current", 0);
                        void *enum_klass = g_object_get_class(enumerator);
                        const bool is_valuetype_enum =
                                enum_klass != nullptr && g_class_is_valuetype != nullptr &&
                                g_class_is_valuetype(enum_klass);
                        void *enum_receiver = is_valuetype_enum
                                ? (g_object_unbox == nullptr ? nullptr : g_object_unbox(enumerator))
                                : enumerator;
                        if (enum_pin.alive() && enum_receiver != nullptr &&
                            move_next != nullptr && get_current != nullptr &&
                            g_object_unbox != nullptr) {
                            for (int guard = 0; guard < 128; ++guard) {
                                exception = nullptr;
                                void *boxed_ok = g_runtime_invoke(
                                        move_next, enum_receiver, nullptr, &exception);
                                uint8_t *ok = exception == nullptr && boxed_ok != nullptr ?
                                        static_cast<uint8_t *>(g_object_unbox(boxed_ok)) : nullptr;
                                if (ok == nullptr || *ok == 0) break;
                                exception = nullptr;
                                void *item = g_runtime_invoke(
                                        get_current, enum_receiver, nullptr, &exception);
                                if (exception == nullptr && item != nullptr) {
                                    if (items_out != nullptr) (*items_out)++;
                                    translate_object_graph(item);
                                }
                            }
                            return;
                        }
                    }
                }
            }
        }
    }
    bool integer_indexed_sequence = find_inherited_runtime_method(node, "get_Length", 0) != nullptr;
    if (!integer_indexed_sequence && g_method_get_param_count != nullptr &&
        g_method_get_param != nullptr && g_type_get_name != nullptr && g_il2cpp_free != nullptr) {
        const void *get_item = find_inherited_runtime_method(node, "get_Item", 1);
        if (get_item != nullptr && g_method_get_param_count(get_item) == 1) {
            char *param0 = g_type_get_name(g_method_get_param(get_item, 0));
            integer_indexed_sequence = param0 != nullptr && strcmp(param0, "System.Int32") == 0;
            if (param0 != nullptr) g_il2cpp_free(param0);
        }
    }
    int32_t count = 0;
    if (integer_indexed_sequence && read_collection_count(node, &count) &&
        count > 0 && count <= 256) {
        for (int32_t i = 0; i < count; ++i) {
            void *item = read_collection_item(node, i);
            if (item == nullptr) continue;
            if (items_out != nullptr) (*items_out)++;
            translate_object_graph(item);
        }
        return;
    }
    const void *get_data_list = find_inherited_runtime_method(node, "get_DataList", 0);
    if (get_data_list != nullptr && g_runtime_invoke != nullptr) {
        void *exception = nullptr;
        void *data_list = g_runtime_invoke(get_data_list, node, nullptr, &exception);
        if (exception == nullptr && data_list != nullptr) {
            translate_introduce_character_collection_impl(
                    data_list, depth + 1, visited, items_out);
        }
    }
    if (g_class_get_parent == nullptr || g_class_get_fields == nullptr ||
        g_field_get_name == nullptr || g_field_get_type == nullptr ||
        g_field_get_value == nullptr || g_type_get_name == nullptr ||
        g_il2cpp_free == nullptr) {
        return;
    }
    for (void *cur = klass; cur != nullptr; cur = g_class_get_parent(cur)) {
        const char *cur_name = g_class_get_name == nullptr ? nullptr : g_class_get_name(cur);
        if (cur_name != nullptr && strcmp(cur_name, "Object") == 0) break;
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(cur, &iterator)) != nullptr) {
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            if (g_class_from_type != nullptr && g_class_is_valuetype != nullptr) {
                const void *ftype = g_field_get_type(field);
                void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                if (fklass != nullptr && g_class_is_valuetype(fklass)) continue;
            }
            char *type_name = g_type_get_name(g_field_get_type(field));
            const bool is_string = type_name != nullptr && strcmp(type_name, "System.String") == 0;
            if (type_name != nullptr) g_il2cpp_free(type_name);
            if (is_string) continue;
            void *child = nullptr;
            g_field_get_value(node, field, &child);
            if (child == nullptr) continue;
            translate_introduce_character_collection_impl(
                    child, depth + 1, visited, items_out);
        }
    }
}

void translate_introduce_character_collection(void *list_obj, const char *trigger) {
    if (list_obj == nullptr) return;
    pthread_mutex_lock(&g_battle_hint_sync_lock);
    bool already_synced = g_translated_introduce_collections.find(list_obj) !=
            g_translated_introduce_collections.end();
    pthread_mutex_unlock(&g_battle_hint_sync_lock);
    if (already_synced) return;

    std::unordered_set<void *> visited;
    int items = 0;
    translate_introduce_character_collection_impl(list_obj, 0, &visited, &items);
    if (items > 0) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        if (g_translated_introduce_collections.size() >= 64) {
            g_translated_introduce_collections.clear();
        }
        g_translated_introduce_collections.insert(list_obj);
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
        LT_LOGI("IntroduceCharacter collection synced trigger=%s obj=%p items=%d",
                trigger == nullptr ? "-" : trigger, list_obj, items);
    }
}

void *find_text_data_set_in_manager_instance(void *mgr) {
    if (mgr == nullptr || g_object_get_class == nullptr || g_text_data_set_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_fields == nullptr ||
        g_field_get_type == nullptr || g_field_get_value == nullptr) {
        return nullptr;
    }
    if (g_object_get_class(mgr) == g_text_data_set_class) return mgr;
    for (void *klass = g_object_get_class(mgr); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            if (g_class_from_type != nullptr && g_class_is_valuetype != nullptr) {
                const void *ftype = g_field_get_type(field);
                void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                if (fklass != nullptr && g_class_is_valuetype(fklass)) continue;
            }
            void *val = nullptr;
            g_field_get_value(mgr, field, &val);
            if (val != nullptr && g_object_get_class(val) == g_text_data_set_class) {
                return val;
            }
        }
    }
    return nullptr;
}

void *resolve_text_data_set_from_manager() {
    if (g_text_data_manager_class == nullptr || g_text_data_set_class == nullptr ||
        g_class_get_parent == nullptr || g_class_get_fields == nullptr) {
        return nullptr;
    }
    if (g_field_get_flags != nullptr && g_field_static_get_value != nullptr) {
        for (void *klass = g_text_data_manager_class; klass != nullptr;
             klass = g_class_get_parent(klass)) {
            void *iterator = nullptr;
            const void *field = nullptr;
            while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
                if ((g_field_get_flags(field) & 0x0010) == 0) continue;
                if (g_field_get_type != nullptr && g_class_from_type != nullptr &&
                    g_class_is_valuetype != nullptr) {
                    const void *ftype = g_field_get_type(field);
                    void *fklass = ftype == nullptr ? nullptr : g_class_from_type(ftype);
                    if (fklass != nullptr && g_class_is_valuetype(fklass)) continue;
                }
                void *candidate = nullptr;
                g_field_static_get_value(field, &candidate);
                if (candidate == nullptr) continue;
                void *found = find_text_data_set_in_manager_instance(candidate);
                if (found != nullptr) return found;
            }
        }
    }
    if (g_class_get_method != nullptr && g_runtime_invoke != nullptr) {
        for (void *klass = g_text_data_manager_class; klass != nullptr;
             klass = g_class_get_parent(klass)) {
            const void *get_instance = g_class_get_method(klass, "get_Instance", 0);
            if (get_instance == nullptr) continue;
            void *exception = nullptr;
            void *mgr = g_runtime_invoke(get_instance, nullptr, nullptr, &exception);
            if (exception == nullptr && mgr != nullptr) {
                void *found = find_text_data_set_in_manager_instance(mgr);
                if (found != nullptr) return found;
            }
            break;
        }
    }
    return nullptr;
}

void sync_text_data_set_battle_hints(void *text_data_set, const char *trigger) {
    static thread_local bool in_sync = false;
    if (in_sync) return;
    in_sync = true;
    struct SyncGuard {
        bool *flag;
        ~SyncGuard() { *flag = false; }
    } guard{&in_sync};

    void *dataset = text_data_set;
    if (dataset == nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        dataset = g_last_text_data_set;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (dataset == nullptr) {
        dataset = resolve_text_data_set_from_manager();
    }
    if (dataset != nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        g_last_text_data_set = dataset;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);

        static const char *const kBattleHintFields[] = {"_battleHint", "battleHint", "BattleHint"};
        static const char *const kNormalHintFields[] = {
                "_normalBattleResultHint", "normalBattleResultHint", "NormalBattleResultHint"};
        static const char *const kAbHintFields[] = {
                "_abBattleResultHint", "abBattleResultHint", "AbBattleResultHint"};
        static const char *const kIntroduceFields[] = {
                "_introduceCharacter", "introduceCharacter", "IntroduceCharacter"};
        auto resolve_list = [&](const char *const *names, size_t n,
                                il2cpp_obj_method0_fn orig_getter, const void *getter_info) -> void * {
            void *list_obj = nullptr;
            if (read_instance_object_field_by_names(dataset, names, n, &list_obj) &&
                list_obj != nullptr) {
                return list_obj;
            }
            if (orig_getter != nullptr && getter_info != nullptr) {
                return orig_getter(dataset, getter_info);
            }
            if (getter_info != nullptr && g_runtime_invoke != nullptr) {
                void *exception = nullptr;
                return g_runtime_invoke(getter_info, dataset, nullptr, &exception);
            }
            return nullptr;
        };

        void *battle_hint = resolve_list(
                kBattleHintFields, 3, g_original_text_data_set_get_battle_hint,
                g_text_data_set_get_battle_hint_info);
        void *normal_hint = resolve_list(
                kNormalHintFields, 3, g_original_text_data_set_get_normal_battle_hint,
                g_text_data_set_get_normal_hint_info);
        void *ab_hint = resolve_list(
                kAbHintFields, 3, g_original_text_data_set_get_ab_battle_hint,
                g_text_data_set_get_ab_hint_info);
        void *introduce_list = resolve_list(
                kIntroduceFields, 3, g_original_text_data_set_get_introduce_character,
                g_text_data_set_get_introduce_character_info);

        pthread_mutex_lock(&g_battle_hint_sync_lock);
        if (battle_hint != nullptr) g_battle_hint_list_instance = battle_hint;
        if (normal_hint != nullptr) g_normal_battle_hint_list_instance = normal_hint;
        if (ab_hint != nullptr) g_ab_battle_hint_list_instance = ab_hint;
        if (introduce_list != nullptr) g_introduce_character_list_instance = introduce_list;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);

        if (battle_hint != nullptr) {
            translate_battle_hint_collection(battle_hint, "BattleHint", trigger);
        }
        if (normal_hint != nullptr) {
            translate_battle_hint_collection(normal_hint, "BattleHint_NormalBattle", trigger);
        }
        if (ab_hint != nullptr) {
            translate_battle_hint_collection(ab_hint, "BattleHint_AbnorBattle", trigger);
        }
        if (introduce_list != nullptr) {
            translate_introduce_character_collection(introduce_list, trigger);
        }
        return;
    }

    pthread_mutex_lock(&g_battle_hint_sync_lock);
    void *cached_battle = g_battle_hint_list_instance;
    void *cached_normal = g_normal_battle_hint_list_instance;
    void *cached_ab = g_ab_battle_hint_list_instance;
    void *cached_introduce = g_introduce_character_list_instance;
    pthread_mutex_unlock(&g_battle_hint_sync_lock);
    if (cached_battle != nullptr) {
        translate_battle_hint_collection(cached_battle, "BattleHint", trigger);
    }
    if (cached_normal != nullptr) {
        translate_battle_hint_collection(cached_normal, "BattleHint_NormalBattle", trigger);
    }
    if (cached_ab != nullptr) {
        translate_battle_hint_collection(cached_ab, "BattleHint_AbnorBattle", trigger);
    }
    if (cached_introduce != nullptr) {
        translate_introduce_character_collection(cached_introduce, trigger);
    }
}

// ============================================================================
// Reflection & Special Material Helpers
// ============================================================================
std::string ascii_lower_copy(std::string value) {
    for (char &ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

bool read_named_scalar_field(
        void *instance, const char *name, void *out_buf, size_t buf_size,
        std::string *out_type = nullptr) {
    if (instance == nullptr || name == nullptr || out_buf == nullptr ||
        g_object_get_class == nullptr || g_class_get_parent == nullptr ||
        g_class_get_fields == nullptr || g_field_get_name == nullptr ||
        g_field_get_value == nullptr) {
        return false;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        void *iterator = nullptr;
        const void *field = nullptr;
        while ((field = g_class_get_fields(klass, &iterator)) != nullptr) {
            const char *field_name = g_field_get_name(field);
            if (field_name == nullptr || strcmp(field_name, name) != 0) continue;
            if (g_field_get_flags != nullptr &&
                (g_field_get_flags(field) & 0x0010) != 0) {
                continue;
            }
            if (out_type != nullptr && g_field_get_type != nullptr &&
                g_type_get_name != nullptr) {
                char *tn = g_type_get_name(g_field_get_type(field));
                if (tn != nullptr) {
                    *out_type = tn;
                    if (g_il2cpp_free != nullptr) g_il2cpp_free(tn);
                }
            }
            uint8_t safe_buf[256] = {};
            g_field_get_value(instance, field, safe_buf);
            const size_t copy_len = std::min(buf_size, sizeof(safe_buf));
            memset(out_buf, 0, buf_size);
            memcpy(out_buf, safe_buf, copy_len);
            return true;
        }
    }
    return false;
}

void *read_material_shader(void *material) {
    if (material == nullptr || g_material_get_shader_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return nullptr;
    }
    void *exception = nullptr;
    void *shader = g_runtime_invoke(
            g_material_get_shader_info, material, nullptr, &exception);
    return exception == nullptr ? shader : nullptr;
}

bool read_material_has_property(void *material, const char *property) {
    if (material == nullptr || property == nullptr ||
        g_material_has_property_info == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *prop_str = new_managed_string(property);
    if (prop_str == nullptr) return false;
    void *args[] = {prop_str};
    void *exception = nullptr;
    void *boxed = g_runtime_invoke(
            g_material_has_property_info, material, args, &exception);
    void *unboxed = (exception == nullptr && boxed != nullptr) ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    uint8_t value = 0;
    memcpy(&value, unboxed, sizeof(value));
    return value != 0;
}

// ============================================================================
// Battle Lyrics & Special Shader Material Calibration System
// ============================================================================
pthread_mutex_t g_special_material_lock = PTHREAD_MUTEX_INITIALIZER;
thread_local bool g_in_battle_lyrics_init = false;
thread_local bool g_in_internal_material_sync = false;

struct InternalMaterialSyncGuard {
    bool prev = false;
    InternalMaterialSyncGuard() : prev(g_in_internal_material_sync) {
        g_in_internal_material_sync = true;
    }
    ~InternalMaterialSyncGuard() {
        g_in_internal_material_sync = prev;
    }
};

struct SpecialMaterialCloneEntry {
    uint64_t revision = 0;
    bool font_current = true;
    void *source = nullptr;
    uintptr_t source_weak = 0;
    void *font = nullptr;
    uintptr_t font_weak = 0;
    void *clone = nullptr;
    uintptr_t clone_weak = 0;
    uintptr_t clone_pin = 0;
    void *main_tex = nullptr;
};

struct LyricPresetSpec {
    const char *zh_name;
    const char *paths[3];
};

static const LyricPresetSpec kLyricStylePresetSpecs[4] = {
        {
                "ZH_Lyrics_RedDarkGlow",
                {
                        "JP/title)corporate logo(bold)/Corporate-Logo-Bold-ver2 SDF RedDarkGlow",
                        "KR/p)SCDream(light)/SCDream5 RedDarkGlow",
                        "EN/title)mikodacs/Mikodacs SDF RedDarkGlow"
                }
        },
        {
                "ZH_Lyrics_RedDarkGlow_CP6_1",
                {
                        "JP/title)corporate logo(bold)/Corporate-Logo-Bold-ver2 SDF RedDarkGlow_CP6_1",
                        "KR/p)SCDream(light)/SCDream5 RedDarkGlow_CP6_1",
                        "EN/title)mikodacs/Mikodacs SDF RedDarkGlow_CP6_1"
                }
        },
        {
                "ZH_Lyrics_RedDarkGlow_CP6_2",
                {
                        "JP/title)corporate logo(bold)/Corporate-Logo-Bold-ver2 SDF RedDarkGlow_CP6_2",
                        "KR/p)SCDream(light)/SCDream5 RedDarkGlow_CP6_2",
                        "EN/title)mikodacs/Mikodacs SDF RedDarkGlow_CP6_2"
                }
        },
        {
                "ZH_Lyrics_Araya_CP9",
                {
                        "JP/title)corporate logo(bold)/Corporate-Logo-Bold-ver2 SDF Araya_CP9",
                        "KR/p)SCDream(light)/SCDream5 Araya_CP9",
                        "EN/title)mikodacs/Mikodacs SDF Araya_CP9"
                }
        },
};

struct LyricPresetRuntimeEntry {
    void *clone = nullptr;
    uintptr_t clone_weak = 0;
    uintptr_t clone_pin = 0;
};

std::unordered_map<void *, uintptr_t> g_battle_lyric_tmps;
std::unordered_map<void *, SpecialMaterialCloneEntry> g_special_material_clones;

// Only accessed under g_special_material_lock. Versions survive same-key
// replacement and full sweeps, even if the allocator reuses both addresses.
uint64_t g_special_clone_revision = 0;
struct SpecialCloneStats {
    uint64_t accesses = 0, hits = 0, invalid = 0, stale = 0, failed = 0;
    uint64_t replacements = 0, sweeps = 0, other_thread = 0;
    int first_tid = 0;

    void record(bool event = false) {
        static thread_local const int tid = gettid();
        if (!first_tid) first_tid = tid;
        if (tid != first_tid && ++other_thread == 1) event = true;
        ++accesses;
        if (!event && accesses != 1 && accesses % 1024 != 0) return;
        LT_LOGI("Special clone cache accesses=%llu hits=%llu invalid=%llu staleWrite=%llu"
                " handleFailed=%llu replaced=%llu sweeps=%llu otherThread=%llu"
                " firstTid=%d entries=%zu",
                static_cast<unsigned long long>(accesses), static_cast<unsigned long long>(hits),
                static_cast<unsigned long long>(invalid), static_cast<unsigned long long>(stale),
                static_cast<unsigned long long>(failed), static_cast<unsigned long long>(replacements),
                static_cast<unsigned long long>(sweeps), static_cast<unsigned long long>(other_thread),
                first_tid, g_special_material_clones.size());
    }
};
SpecialCloneStats g_special_clone_stats;

// No borrowed GC handle may escape the lookup. This snapshot does not pin objects.
struct SpecialCloneSnapshot {
    uint64_t revision = 0;
    void *clone = nullptr;
    void *font = nullptr;
    void *main_tex = nullptr;
};

SpecialCloneSnapshot read_special_clone(void *source) {
    SpecialCloneSnapshot result;
    pthread_mutex_lock(&g_special_material_lock);
    auto it = g_special_material_clones.find(source);
    auto &stats = g_special_clone_stats;
    bool event = false;
    if (it != g_special_material_clones.end()) {
        const auto &entry = it->second;
        if (resolve_live_object(entry.source_weak, entry.source) == source &&
            resolve_live_object(entry.clone_weak, entry.clone)) {
            result.revision = entry.revision;
            result.clone = entry.clone;
            result.font = entry.font_current ?
                    resolve_live_object(entry.font_weak, entry.font) : nullptr;
            result.main_tex = entry.main_tex;
            event = ++stats.hits == 1;
            if (entry.font_current && !result.font && ++stats.invalid == 1) event = true;
        } else {
            event = ++stats.invalid == 1;
        }
    }
    stats.record(event);
    pthread_mutex_unlock(&g_special_material_lock);
    return result;
}

// Engine calls stay outside the lock. A nested or concurrent update can
// supersede the snapshot even if it keeps the same clone and source.
void commit_special_clone(void *source, const SpecialCloneSnapshot &snapshot,
                          void *atlas, void *font) {
    uintptr_t new_weak = font != snapshot.font ? create_weak_object_handle(font) : 0;
    pthread_mutex_lock(&g_special_material_lock);
    auto it = g_special_material_clones.find(source);
    auto &stats = g_special_clone_stats;
    bool event = false;
    if (it == g_special_material_clones.end() ||
        it->second.revision != snapshot.revision || it->second.clone != snapshot.clone ||
        resolve_live_object(it->second.source_weak, it->second.source) != source ||
        !resolve_live_object(it->second.clone_weak, it->second.clone)) {
        event = ++stats.stale == 1;
    } else {
        auto &entry = it->second;
        entry.revision = ++g_special_clone_revision;
        const bool changed = font != snapshot.font;
        if (!resolve_live_object(changed ? new_weak : entry.font_weak, font)) {
            // Calibration already ran. Keep ownership of the old handle, but
            // never reuse that font/atlas pair until a successful refresh.
            entry.font_current = false;
            entry.main_tex = nullptr;
            event = ++stats.failed == 1;
        } else {
            if (changed) {
                release_object_handle(entry.font_weak);
                entry.font = font;
                entry.font_weak = new_weak;
                new_weak = 0;
            }
            entry.font_current = true;
            entry.main_tex = atlas;
        }
    }
    stats.record(event);
    pthread_mutex_unlock(&g_special_material_lock);
    release_object_handle(new_weak);
}

// Access only under g_special_material_lock. A clone can remain bound after
// cache eviction. Dot instances need identity even without a [ZH] name.
class SpecialMaterialRegistry {
    struct Identity {
        void *material;
        uintptr_t weak;
    };
    std::list<Identity> pending;
    std::unordered_map<void *, std::list<Identity>::iterator> index;
    uint64_t checks = 0, hits = 0, registered = 0, stale = 0, swept = 0, weak_failed = 0;

    void report() const {
        LT_LOGI("Special material identity checks=%llu hits=%llu registered=%llu"
                " stale=%llu swept=%llu weakFailed=%llu entries=%zu",
                static_cast<unsigned long long>(checks), static_cast<unsigned long long>(hits),
                static_cast<unsigned long long>(registered), static_cast<unsigned long long>(stale),
                static_cast<unsigned long long>(swept), static_cast<unsigned long long>(weak_failed),
                index.size());
    }

    void remove(std::list<Identity>::iterator item) {
        index.erase(item->material);
        release_object_handle(item->weak);
        pending.erase(item);
    }

    bool matches(void *material) {
        auto found = index.find(material);
        if (found == index.end()) return false;
        auto item = found->second;
        if (resolve_live_object(item->weak, material)) return true;
        remove(item);
        if (++stale == 1) report();
        return false;
    }

    void sweep(size_t budget) {
        // List iterators survive both rotation and hash table rehashing.
        const size_t count = std::min(budget, pending.size());
        for (size_t i = 0; i < count; ++i) {
            auto item = pending.begin();
            if (resolve_live_object(item->weak, item->material)) {
                pending.splice(pending.end(), pending, item);
            } else {
                remove(item);
                if (++swept == 1) report();
            }
        }
    }

public:
    bool contains(void *material) {
        const bool hit = matches(material);
        if (hit) ++hits;
        if (++checks % 4096 == 0) {
            sweep(8);
            report();
        } else if (hit && hits == 1) {
            report();
        }
        return hit;
    }

    // Consume a fresh handle, never one owned by the clone or lyric caches.
    void remember(void *material, uintptr_t weak) {
        if (matches(material)) {
            release_object_handle(weak);
            return;
        }
        if (!resolve_live_object(weak, material)) {
            release_object_handle(weak);
            if (++weak_failed == 1 || weak_failed % 64 == 0) report();
            return;
        }
        auto item = pending.insert(pending.end(), {material, weak});
        index.emplace(material, item);
        if (++registered % 16 == 0) sweep(32);
        if (registered == 1 || registered % 64 == 0) report();
    }
};
SpecialMaterialRegistry g_chinese_special_materials;

uintptr_t new_special_material_identity(void *material) {
    if (!g_gchandle_get_target || !g_gchandle_free) return 0;
    return create_weak_object_handle(material);
}
LyricPresetRuntimeEntry g_lyric_preset_clones[4] = {};
void *g_last_mat_ref_manager = nullptr;
uintptr_t g_last_mat_ref_manager_weak = 0;
void *g_lyrics_base_fallback_clone = nullptr;
uintptr_t g_lyrics_base_fallback_weak = 0;
uintptr_t g_lyrics_base_fallback_pin = 0;

std::unordered_map<int32_t, std::string> g_shader_prop_id_names;
std::unordered_set<int32_t> g_protected_atlas_prop_ids;
std::atomic<bool> g_shader_prop_ids_initialized{false};

bool method_is_static(const void *method_info) {
    if (method_info == nullptr || g_method_get_flags == nullptr) return true;
    constexpr uint32_t kMethodAttributeStatic = 0x0010;
    return (g_method_get_flags(method_info, nullptr) & kMethodAttributeStatic) != 0;
}

void write_material_vector_property(
        void *material, const char *property, const float vec[4]) {
    if (material == nullptr || property == nullptr || vec == nullptr ||
        g_material_set_vector_info == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    void *property_name = new_managed_string(property);
    if (property_name == nullptr) return;
    InternalMaterialSyncGuard guard;
    void *args[] = {property_name, const_cast<float *>(vec)};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_vector_info, material, args, &exception);
}

void write_material_float_by_id(void *material, int32_t prop_id, float value) {
    if (material == nullptr || g_material_set_float_id_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    InternalMaterialSyncGuard guard;
    void *args[] = {&prop_id, &value};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_float_id_info, material, args, &exception);
}

void write_material_color_by_id(
        void *material, int32_t prop_id, const RuntimeColor &color) {
    if (material == nullptr || g_material_set_color_id_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    InternalMaterialSyncGuard guard;
    void *args[] = {&prop_id, const_cast<RuntimeColor *>(&color)};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_color_id_info, material, args, &exception);
}

void write_material_vector_by_id(
        void *material, int32_t prop_id, const RuntimeVector4 &vec) {
    if (material == nullptr || g_material_set_vector_id_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    InternalMaterialSyncGuard guard;
    void *args[] = {&prop_id, const_cast<RuntimeVector4 *>(&vec)};
    void *exception = nullptr;
    g_runtime_invoke(g_material_set_vector_id_info, material, args, &exception);
}

bool resolve_shader_property_id(const char *name, int32_t *out_id) {
    if (name == nullptr || out_id == nullptr || g_shader_property_to_id_info == nullptr ||
        g_runtime_invoke == nullptr || g_object_unbox == nullptr) {
        return false;
    }
    void *managed = new_managed_string(name);
    if (managed == nullptr) return false;
    void *args[] = {managed};
    void *exc = nullptr;
    void *boxed = g_runtime_invoke(
            g_shader_property_to_id_info, nullptr, args, &exc);
    void *unboxed = (exc == nullptr && boxed != nullptr) ?
            g_object_unbox(boxed) : nullptr;
    if (unboxed == nullptr) return false;
    memcpy(out_id, unboxed, sizeof(*out_id));
    return true;
}

void ensure_shader_property_ids_initialized() {
    if (g_shader_prop_ids_initialized.load(std::memory_order_acquire)) return;
    if (g_shader_property_to_id_info == nullptr) return;
    static const char *const kKnownTrackedProps[] = {
            "_FaceColor", "_OutlineColor", "_UnderlayColor", "_GlowColor", "_SpecColor",
            "_FaceDilate", "_OutlineWidth", "_OutlineSoftness",
            "_GlowOffset", "_GlowInner", "_GlowOuter", "_GlowPower",
            "_UnderlayOffsetX", "_UnderlayOffsetY", "_UnderlayDilate", "_UnderlaySoftness",
            "_DotTexels", "_DotCrisp", "_DotScale", "_DotPhase", "_Fade", "_Alpha"
    };
    static const char *const kProtectedAtlasProps[] = {
            "_MainTex", "_MainTex_ST", "_MainTex_TexelSize",
            "_TextureWidth", "_TextureHeight", "_GradientScale",
            "_ScaleRatioA", "_ScaleRatioB", "_ScaleRatioC"
    };
    std::vector<std::pair<int32_t, std::string>> resolved_tracked;
    std::vector<int32_t> resolved_protected;
    for (const char *name : kKnownTrackedProps) {
        int32_t id = 0;
        if (resolve_shader_property_id(name, &id)) {
            resolved_tracked.emplace_back(id, name);
        }
    }
    for (const char *name : kProtectedAtlasProps) {
        int32_t id = 0;
        if (resolve_shader_property_id(name, &id)) {
            resolved_protected.push_back(id);
        }
    }
    pthread_mutex_lock(&g_special_material_lock);
    if (!g_shader_prop_ids_initialized.load(std::memory_order_relaxed)) {
        for (const auto &entry : resolved_tracked) {
            g_shader_prop_id_names[entry.first] = entry.second;
        }
        for (int32_t id : resolved_protected) {
            g_protected_atlas_prop_ids.insert(id);
        }
        g_shader_prop_ids_initialized.store(true, std::memory_order_release);
    }
    pthread_mutex_unlock(&g_special_material_lock);
}

bool is_protected_atlas_property(const std::string &prop) {
    return prop == "_MainTex" || prop == "_MainTex_ST" ||
           prop == "_MainTex_TexelSize" || prop == "_TextureWidth" ||
           prop == "_TextureHeight" || prop == "_GradientScale" ||
           prop == "_ScaleRatioA" || prop == "_ScaleRatioB" ||
           prop == "_ScaleRatioC";
}

bool is_protected_atlas_property_id(int32_t prop_id) {
    ensure_shader_property_ids_initialized();
    pthread_mutex_lock(&g_special_material_lock);
    const bool protected_id = g_protected_atlas_prop_ids.find(prop_id) !=
            g_protected_atlas_prop_ids.end();
    pthread_mutex_unlock(&g_special_material_lock);
    return protected_id;
}

std::string lookup_shader_property_name(int32_t prop_id) {
    ensure_shader_property_ids_initialized();
    pthread_mutex_lock(&g_special_material_lock);
    auto found = g_shader_prop_id_names.find(prop_id);
    std::string name = found != g_shader_prop_id_names.end() ?
            found->second : std::string();
    pthread_mutex_unlock(&g_special_material_lock);
    return name;
}

void register_battle_lyric_tmp(void *tmp) {
    if (tmp == nullptr || !is_unity_object_alive(tmp)) return;
    uintptr_t weak = create_weak_object_handle(tmp);
    if (weak == 0) return;
    pthread_mutex_lock(&g_special_material_lock);
    auto existing = g_battle_lyric_tmps.find(tmp);
    if (existing != g_battle_lyric_tmps.end()) {
        if (resolve_live_object(existing->second, tmp) == tmp) {
            pthread_mutex_unlock(&g_special_material_lock);
            release_object_handle(weak);
            return;
        }
        release_object_handle(existing->second);
        g_battle_lyric_tmps.erase(existing);
    }
    if (g_battle_lyric_tmps.size() >= 256) {
        for (const auto &kv : g_battle_lyric_tmps) {
            release_object_handle(kv.second);
        }
        g_battle_lyric_tmps.clear();
    }
    g_battle_lyric_tmps[tmp] = weak;
    pthread_mutex_unlock(&g_special_material_lock);
}

bool is_battle_lyric_tmp(void *tmp) {
    if (tmp == nullptr) return false;
    uintptr_t weak = 0;
    pthread_mutex_lock(&g_special_material_lock);
    auto found = g_battle_lyric_tmps.find(tmp);
    if (found != g_battle_lyric_tmps.end()) {
        weak = found->second;
    }
    pthread_mutex_unlock(&g_special_material_lock);
    if (weak == 0) return false;
    if (resolve_live_object(weak, tmp) == tmp) {
        return true;
    }
    pthread_mutex_lock(&g_special_material_lock);
    auto erase_it = g_battle_lyric_tmps.find(tmp);
    if (erase_it != g_battle_lyric_tmps.end() && erase_it->second == weak) {
        release_object_handle(erase_it->second);
        g_battle_lyric_tmps.erase(erase_it);
    }
    pthread_mutex_unlock(&g_special_material_lock);
    return false;
}

bool is_chinese_special_material(void *material) {
    if (material == nullptr) return false;
    pthread_mutex_lock(&g_special_material_lock);
    const bool hit = g_chinese_special_materials.contains(material);
    pthread_mutex_unlock(&g_special_material_lock);
    if (hit) return true;
    if (!is_unity_object_alive(material)) return false;

    // 游戏 TextMeshProMaterialSetter.CloneFontMaterial 会基于我方 "[ZH]" 材质再
    // 拷贝出后缀为 " (Instance)" 的可变动态材质；必须排除这些二次副本，避免将
    // 游戏刚刚覆写成新配色的动态实例误当作我方静态克隆而忽略同步。
    const std::string mat_name = read_unity_object_name(material);
    static const char kZhSuffix[] = " [ZH]";
    const size_t suffix_len = sizeof(kZhSuffix) - 1;
    const bool ends_with_zh = mat_name.size() >= suffix_len &&
            mat_name.compare(mat_name.size() - suffix_len, suffix_len, kZhSuffix) == 0;
    if (ends_with_zh || mat_name.compare(0, 10, "ZH_Lyrics_") == 0) {
        return true;
    }
    return false;
}

std::unordered_map<void *, uintptr_t> g_battle_effect_dialog_tmps;

void register_battle_dialog_tmp(void *tmp) {
    if (tmp == nullptr || !is_unity_object_alive(tmp)) return;
    uintptr_t weak = create_weak_object_handle(tmp);
    if (weak == 0) return;
    pthread_mutex_lock(&g_special_material_lock);
    auto existing = g_battle_effect_dialog_tmps.find(tmp);
    if (existing != g_battle_effect_dialog_tmps.end()) {
        if (resolve_live_object(existing->second, tmp) == tmp) {
            pthread_mutex_unlock(&g_special_material_lock);
            release_object_handle(weak);
            return;
        }
        release_object_handle(existing->second);
        g_battle_effect_dialog_tmps.erase(existing);
    }
    if (g_battle_effect_dialog_tmps.size() >= 64) {
        for (const auto &kv : g_battle_effect_dialog_tmps) {
            release_object_handle(kv.second);
        }
        g_battle_effect_dialog_tmps.clear();
    }
    g_battle_effect_dialog_tmps[tmp] = weak;
    pthread_mutex_unlock(&g_special_material_lock);
}

bool is_battle_dialog_tmp(void *tmp) {
    if (tmp == nullptr) return false;
    uintptr_t weak = 0;
    pthread_mutex_lock(&g_special_material_lock);
    auto found = g_battle_effect_dialog_tmps.find(tmp);
    if (found != g_battle_effect_dialog_tmps.end()) {
        weak = found->second;
    }
    pthread_mutex_unlock(&g_special_material_lock);
    if (weak == 0) return false;
    if (resolve_live_object(weak, tmp) == tmp) {
        return true;
    }
    pthread_mutex_lock(&g_special_material_lock);
    auto erase_it = g_battle_effect_dialog_tmps.find(tmp);
    if (erase_it != g_battle_effect_dialog_tmps.end() && erase_it->second == weak) {
        release_object_handle(erase_it->second);
        g_battle_effect_dialog_tmps.erase(erase_it);
    }
    pthread_mutex_unlock(&g_special_material_lock);
    return false;
}

bool has_effective_glow_on_material(void *material) {
    if (material == nullptr || !is_unity_object_alive(material)) return false;
    bool glow_enabled = false;
    if (!read_material_keyword_property(material, "GLOW_ON", &glow_enabled) ||
        !glow_enabled) {
        return false;
    }
    float glow_color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    if (read_material_color_property(material, "_GlowColor", glow_color) &&
        glow_color[3] <= 0.01f) {
        return false;
    }
    return true;
}

bool is_special_effect_tmp_material(void *material) {
    if (material == nullptr || !is_unity_object_alive(material)) return false;
    void *shader = read_material_shader(material);
    const std::string shader_name =
            shader == nullptr ? std::string() : read_unity_object_name(shader);
    if (shader_name.find("Distance Field Dot") != std::string::npos ||
        read_material_has_property(material, "_DotTexels")) {
        return true;
    }
    // 严格限定主对话使用的 TextMeshPro/Distance Field 着色器，避免误伤战斗面板的 Mobile 发光预设。
    if (shader_name == "TextMeshPro/Distance Field" &&
        has_effective_glow_on_material(material)) {
        return true;
    }
    const std::string lower_name = ascii_lower_copy(read_unity_object_name(material));
    if (lower_name.find("zh_lyrics_") != std::string::npos ||
        lower_name.find("reddarkglow") != std::string::npos ||
        lower_name.find("araya_cp9") != std::string::npos ||
        lower_name.find("tmp_sdf_dot") != std::string::npos ||
        lower_name.find("subtitledot") != std::string::npos ||
        lower_name.find("lyrics") != std::string::npos) {
        return true;
    }
    return false;
}

bool is_custom_colored_instance_material(void *material) {
    if (material == nullptr || !is_unity_object_alive(material) ||
        is_chinese_special_material(material)) {
        return false;
    }
    const std::string mat_name = read_unity_object_name(material);
    if (mat_name.find("(Instance)") == std::string::npos &&
        mat_name.find("(Clone)") == std::string::npos) {
        return false;
    }
    float face_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (!read_material_color_property(material, "_FaceColor", face_color)) {
        return false;
    }
    if (face_color[3] <= 0.01f) return false;
    const float max_rgb = std::max(
            face_color[0], std::max(face_color[1], face_color[2]));
    const float min_rgb = std::min(
            face_color[0], std::min(face_color[1], face_color[2]));
    const float chroma = max_rgb - min_rgb;
    return max_rgb > 1.05f || chroma > 0.12f;
}

bool is_skill_voice_control(const std::string &name, const std::string &parent) {
    return name == "SkillViewText" && parent == "[Image]Shadow";
}

// E.G.O voice lines can outlive their dynamic-dialog registration. In the
// captured materials the halo is a broad colored UNDERLAY even with GLOW_OFF.
// Never infer it from face tint, a previous line, or a Chinese material.
bool has_skill_voice_halo(void *material) {
    if (!is_unity_object_alive(material) || is_chinese_special_material(material)) {
        return false;
    }
    if (has_effective_glow_on_material(material)) return true;
    bool enabled = false;
    float color[4] = {}, softness = 0.0f;
    return read_material_keyword_property(material, "UNDERLAY_ON", &enabled) && enabled &&
           read_material_has_property(material, "_UnderlayColor") &&
           read_material_color_property(material, "_UnderlayColor", color) &&
           color[3] > 0.01f && std::max(color[0], std::max(color[1], color[2])) > 0.05f &&
           read_material_has_property(material, "_UnderlaySoftness") &&
           read_material_float_property(material, "_UnderlaySoftness", &softness) &&
           softness > 0.01f;
}

bool should_preserve_dynamic_dialog_material(
        void *instance, void *material,
        const TmpComponentState *state = nullptr) {
    if (instance == nullptr || material == nullptr ||
        !is_unity_object_alive(material) || is_battle_lyric_tmp(instance)) {
        return false;
    }
    // Only the exact voice control may qualify without registration.
    const bool registered = is_battle_dialog_tmp(instance);
    if (!registered && (!state || !state->skill_voice)) return false;
    const std::string component_name = read_unity_object_name(instance);
    const std::string parent_name = read_unity_parent_name(instance);
    if (is_skill_voice_control(component_name, parent_name) && has_skill_voice_halo(material)) {
        return true;
    }
    if (!registered) return false;
    const std::string winrate_text = state == nullptr ?
            std::string() : state->battle_winrate_text;
    if (is_battle_winrate_control(component_name, parent_name, winrate_text) ||
        is_battle_skill_banner_control(component_name, parent_name) ||
        is_mirror_dungeon_reward_control(component_name, parent_name) ||
        is_top_battle_state_control(component_name, parent_name) ||
        is_bottom_battle_status_control(component_name, parent_name)) {
        return false;
    }
    return has_effective_glow_on_material(material) ||
           is_custom_colored_instance_material(material);
}

bool is_instantiated_dot_presentation_material(void *material) {
    if (material == nullptr || !is_unity_object_alive(material)) return false;
    void *shader = read_material_shader(material);
    const std::string shader_name =
            shader == nullptr ? std::string() : read_unity_object_name(shader);
    if (shader_name.find("Distance Field Dot") == std::string::npos &&
        !read_material_has_property(material, "_DotTexels")) {
        return false;
    }
    const std::string mat_name = read_unity_object_name(material);
    return mat_name.find("(Clone)") != std::string::npos ||
           mat_name.find("(Instance)") != std::string::npos;
}

void *resources_load_material(const std::string &path) {
    if (path.empty() || g_resources_load_info == nullptr ||
        g_material_type_object == nullptr || g_runtime_invoke == nullptr) {
        return nullptr;
    }
    void *managed_path = new_managed_string(path);
    if (managed_path == nullptr) return nullptr;
    void *args[] = {managed_path, g_material_type_object};
    void *exc = nullptr;
    void *result = g_runtime_invoke(g_resources_load_info, nullptr, args, &exc);
    if (exc != nullptr || result == nullptr || !is_unity_object_alive(result)) {
        return nullptr;
    }
    return result;
}

void set_unity_object_name(void *obj, const std::string &name) {
    if (obj == nullptr || name.empty() || g_object_set_name_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    void *managed = new_managed_string(name);
    if (managed == nullptr) return;
    void *args[] = {managed};
    void *exc = nullptr;
    g_runtime_invoke(g_object_set_name_info, obj, args, &exc);
}

void update_tmp_shader_ratios(void *material) {
    if (material == nullptr || g_shader_utilities_update_ratios_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    InternalMaterialSyncGuard guard;
    void *args[] = {material};
    void *exc = nullptr;
    void *target = method_is_static(g_shader_utilities_update_ratios_info) ?
            nullptr : material;
    g_runtime_invoke(g_shader_utilities_update_ratios_info, target, args, &exc);
}

void copy_special_material_visual_fields(void *target_mat, void *source_mat) {
    if (target_mat == nullptr || source_mat == nullptr || target_mat == source_mat) {
        return;
    }
    static const char *const kColorProps[] = {
            "_FaceColor", "_OutlineColor", "_UnderlayColor", "_GlowColor", "_SpecColor"
    };
    static const char *const kFloatProps[] = {
            "_FaceDilate", "_OutlineWidth", "_OutlineSoftness",
            "_UnderlayOffsetX", "_UnderlayOffsetY", "_UnderlayDilate", "_UnderlaySoftness",
            "_GlowOffset", "_GlowInner", "_GlowOuter", "_GlowPower"
    };
    InternalMaterialSyncGuard guard;
    for (const char *prop : kColorProps) {
        float color[4] = {};
        if (read_material_color_property(source_mat, prop, color)) {
            write_material_color_property(target_mat, prop, color);
        }
    }
    for (const char *prop : kFloatProps) {
        float value = 0.0f;
        if (read_material_float_property(source_mat, prop, &value)) {
            write_material_float_property(target_mat, prop, value);
        }
    }
    bool keyword_on = false;
    if (read_material_keyword_property(source_mat, "OUTLINE_ON", &keyword_on)) {
        write_material_keyword_property(target_mat, "OUTLINE_ON", keyword_on);
        write_material_keyword_property(target_mat, "OUTLINE_OFF", !keyword_on);
    }
    if (read_material_keyword_property(source_mat, "UNDERLAY_ON", &keyword_on)) {
        write_material_keyword_property(target_mat, "UNDERLAY_ON", keyword_on);
        write_material_keyword_property(target_mat, "UNDERLAY_OFF", !keyword_on);
    }
    if (read_material_keyword_property(source_mat, "GLOW_ON", &keyword_on)) {
        write_material_keyword_property(target_mat, "GLOW_ON", keyword_on);
    }
}

bool calibrate_chinese_material_atlas(
        void *target_mat, void *source_mat, void *chinese_font,
        bool scale_spread_params, void **out_atlas_tex = nullptr) {
    if (target_mat == nullptr || chinese_font == nullptr ||
        !is_unity_object_alive(target_mat) ||
        !is_unity_object_alive(chinese_font)) {
        return false;
    }
    void *cn_base_mat = invoke_object_getter(g_tmp_font_get_material_info, chinese_font);
    if (cn_base_mat == nullptr || !is_unity_object_alive(cn_base_mat)) {
        return false;
    }
    void *cn_atlas = read_material_texture_property(cn_base_mat, "_MainTex");
    if (cn_atlas == nullptr || !is_unity_object_alive(cn_atlas)) {
        return false;
    }

    float cn_w = 4096.0f, cn_h = 4096.0f, cn_gs = 10.0f;
    read_material_float_property(cn_base_mat, "_TextureWidth", &cn_w);
    read_material_float_property(cn_base_mat, "_TextureHeight", &cn_h);
    read_material_float_property(cn_base_mat, "_GradientScale", &cn_gs);

    float src_gs = cn_gs, src_ratio_a = 0.90f;
    void *param_ref_mat = (source_mat != nullptr && is_unity_object_alive(source_mat)) ?
            source_mat : target_mat;
    const bool source_already_cn_atlas =
            param_ref_mat != target_mat &&
            read_material_texture_property(param_ref_mat, "_MainTex") == cn_atlas;
    if (param_ref_mat != target_mat) {
        // 先将源材质最新颜色、关键字与未缩放原始 SDF 参数覆写到克隆，再基于源参数做单次幂等缩放。
        copy_special_material_visual_fields(target_mat, param_ref_mat);
    }
    read_material_float_property(param_ref_mat, "_GradientScale", &src_gs);
    read_material_float_property(param_ref_mat, "_ScaleRatioA", &src_ratio_a);

    float face_dilate = 0.0f, outline_width = 0.0f, outline_softness = 0.0f;
    float underlay_x = 0.0f, underlay_y = 0.0f, underlay_dilate = 0.0f;
    float glow_offset = 0.0f, glow_inner = 0.0f, glow_outer = 0.0f, glow_power = 0.0f;
    const bool has_dilate = read_material_float_property(param_ref_mat, "_FaceDilate", &face_dilate);
    const bool has_outline = read_material_float_property(param_ref_mat, "_OutlineWidth", &outline_width);
    const bool has_softness = read_material_float_property(param_ref_mat, "_OutlineSoftness", &outline_softness);
    const bool has_ux = read_material_float_property(param_ref_mat, "_UnderlayOffsetX", &underlay_x);
    const bool has_uy = read_material_float_property(param_ref_mat, "_UnderlayOffsetY", &underlay_y);
    const bool has_ud = read_material_float_property(param_ref_mat, "_UnderlayDilate", &underlay_dilate);
    const bool has_glow_off = read_material_float_property(param_ref_mat, "_GlowOffset", &glow_offset);
    const bool has_glow_in = read_material_float_property(param_ref_mat, "_GlowInner", &glow_inner);
    const bool has_glow_out = read_material_float_property(param_ref_mat, "_GlowOuter", &glow_outer);
    const bool has_glow_pow = read_material_float_property(param_ref_mat, "_GlowPower", &glow_power);
    bool glow_enabled = false;
    read_material_keyword_property(param_ref_mat, "GLOW_ON", &glow_enabled);

    {
        InternalMaterialSyncGuard guard;
        write_material_texture_property(target_mat, "_MainTex", cn_atlas);
        write_material_float_property(target_mat, "_TextureWidth", cn_w);
        write_material_float_property(target_mat, "_TextureHeight", cn_h);
        write_material_float_property(target_mat, "_GradientScale", cn_gs);
    }
    update_tmp_shader_ratios(target_mat);

    if (scale_spread_params && !source_already_cn_atlas) {
        float dst_ratio_a = 0.90f;
        read_material_float_property(target_mat, "_ScaleRatioA", &dst_ratio_a);
        float spread_ratio = 1.0f;
        if (src_gs > 0.1f && src_ratio_a > 0.01f &&
            cn_gs > 0.1f && dst_ratio_a > 0.01f) {
            const float raw_ratio = (src_gs * src_ratio_a) / (cn_gs * dst_ratio_a);
            spread_ratio = std::max(0.35f, std::min(1.0f, raw_ratio));
        }
        bool adjusted_shader_params = false;
        if (std::fabs(spread_ratio - 1.0f) > 0.02f) {
            InternalMaterialSyncGuard guard;
            if (has_dilate) {
                float new_dilate = face_dilate * spread_ratio;
                // 汉字笔画密度远高于假名：正膨胀封顶避免堵死字腔，无描边辉光负缩细下限对齐原版字重占比。
                if (glow_enabled) {
                    if (new_dilate > 0.20f) new_dilate = 0.20f;
                    if (outline_width <= 0.0001f && new_dilate < -0.05f) new_dilate = -0.05f;
                }
                write_material_float_property(target_mat, "_FaceDilate", new_dilate);
                adjusted_shader_params = true;
            }
            if (has_outline && outline_width > 0.0001f) {
                write_material_float_property(
                        target_mat, "_OutlineWidth", outline_width * spread_ratio);
                adjusted_shader_params = true;
            }
            if (has_softness && outline_softness > 0.0001f) {
                // ChineseBold 仅 32px 采样却带 9px padding；原版大字号柔边参数直接沿用会让笔画明显发虚。
                const float new_softness = std::min(outline_softness * spread_ratio * 0.22f, 0.035f);
                write_material_float_property(target_mat, "_OutlineSoftness", new_softness);
                adjusted_shader_params = true;
            }
            if (has_ux && std::fabs(underlay_x) > 0.0001f) {
                write_material_float_property(
                        target_mat, "_UnderlayOffsetX", underlay_x * spread_ratio);
                adjusted_shader_params = true;
            }
            if (has_uy && std::fabs(underlay_y) > 0.0001f) {
                write_material_float_property(
                        target_mat, "_UnderlayOffsetY", underlay_y * spread_ratio);
                adjusted_shader_params = true;
            }
            if (has_ud && std::fabs(underlay_dilate) > 0.0001f) {
                write_material_float_property(
                        target_mat, "_UnderlayDilate", underlay_dilate * spread_ratio);
                adjusted_shader_params = true;
            }
        }
        if (glow_enabled && (has_glow_out || has_glow_in || has_glow_pow)) {
            // 收紧外发光半径并陡化衰减指数，避免 9/32 高 padding 占比导致汉字间光晕糊成一体。
            const float glow_radius_scale = std::max(0.26f, std::min(0.40f, spread_ratio * 0.58f));
            float new_glow_in = glow_inner;
            {
                InternalMaterialSyncGuard guard;
                if (has_glow_off && std::fabs(glow_offset) > 0.0001f) {
                    write_material_float_property(
                            target_mat, "_GlowOffset", glow_offset * glow_radius_scale);
                }
                if (has_glow_in && glow_inner > 0.0001f) {
                    new_glow_in = std::max(0.025f, std::min(glow_inner * glow_radius_scale, 0.14f));
                    write_material_float_property(target_mat, "_GlowInner", new_glow_in);
                }
                if (has_glow_out && glow_outer > 0.0001f) {
                    float new_glow_out = std::max(0.20f, std::min(glow_outer * glow_radius_scale, 0.34f));
                    if (has_glow_in && new_glow_out < new_glow_in + 0.08f) {
                        new_glow_out = std::min(0.38f, new_glow_in + 0.08f);
                    }
                    write_material_float_property(target_mat, "_GlowOuter", new_glow_out);
                }
                if (has_glow_pow && glow_power > 0.55f) {
                    const float new_glow_pow = std::max(0.36f, std::min(0.42f, glow_power * 0.38f));
                    write_material_float_property(target_mat, "_GlowPower", new_glow_pow);
                }
            }
            adjusted_shader_params = true;
        }
        if (adjusted_shader_params) {
            update_tmp_shader_ratios(target_mat);
        }
        if (glow_enabled) {
            static std::atomic<uint64_t> glow_cal_logs{0};
            const uint64_t n = glow_cal_logs.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 12) {
                float fd = 0.0f, soft = 0.0f, goff = 0.0f, gin = 0.0f, gout = 0.0f, gpow = 0.0f, rb = 0.0f;
                read_material_float_property(target_mat, "_FaceDilate", &fd);
                read_material_float_property(target_mat, "_OutlineSoftness", &soft);
                read_material_float_property(target_mat, "_GlowOffset", &goff);
                read_material_float_property(target_mat, "_GlowInner", &gin);
                read_material_float_property(target_mat, "_GlowOuter", &gout);
                read_material_float_property(target_mat, "_GlowPower", &gpow);
                read_material_float_property(target_mat, "_ScaleRatioB", &rb);
                LT_LOGI("Calibrated glow material n=%llu name=\"%s\" spread=%.3f fd=%.3f->%.3f soft=%.3f->%.3f glow=(%.3f,%.3f,%.3f,pow=%.3f)->(%.3f,%.3f,%.3f,pow=%.3f) ratioB=%.3f",
                        static_cast<unsigned long long>(n),
                        read_unity_object_name(target_mat).c_str(),
                        spread_ratio, face_dilate, fd, outline_softness, soft,
                        glow_offset, glow_inner, glow_outer, glow_power,
                        goff, gin, gout, gpow, rb);
            }
        }
    }
    if (out_atlas_tex != nullptr) *out_atlas_tex = cn_atlas;
    return true;
}

void *get_or_create_special_chinese_material(
        void *source_material, void *chinese_font, bool refresh_voice = false) {
    if (source_material == nullptr || !is_unity_object_alive(source_material)) {
        return nullptr;
    }
    if (chinese_font == nullptr) {
        if (!ensure_tmp_font()) return nullptr;
        chinese_font = g_tmp_font_asset;
    }
    if (chinese_font == nullptr || !is_unity_object_alive(chinese_font)) {
        return nullptr;
    }
    void *cn_base_mat = invoke_object_getter(g_tmp_font_get_material_info, chinese_font);
    void *current_atlas = cn_base_mat == nullptr ? nullptr :
            read_material_texture_property(cn_base_mat, "_MainTex");

    if (is_chinese_special_material(source_material)) {
        if (current_atlas != nullptr &&
            read_material_texture_property(source_material, "_MainTex") != current_atlas) {
            calibrate_chinese_material_atlas(
                    source_material, source_material, chinese_font, false);
        }
        return source_material;
    }

    if (is_instantiated_dot_presentation_material(source_material)) {
        void *synced_atlas = nullptr;
        calibrate_chinese_material_atlas(
                source_material, source_material, chinese_font, true, &synced_atlas);
        uintptr_t identity = new_special_material_identity(source_material);
        pthread_mutex_lock(&g_special_material_lock);
        g_chinese_special_materials.remember(source_material, identity);
        pthread_mutex_unlock(&g_special_material_lock);
        return source_material;
    }

    const auto cached = read_special_clone(source_material);
    if (cached.clone && cached.font == chinese_font) {
        // A voice setter may recolor the same source between two lines.
        if (refresh_voice && !calibrate_chinese_material_atlas(
                cached.clone, source_material, chinese_font, true)) {
            return nullptr;
        }
        if (current_atlas != nullptr && cached.main_tex != current_atlas) {
            InternalMaterialSyncGuard guard;
            write_material_texture_property(cached.clone, "_MainTex", current_atlas);
            commit_special_clone(source_material, cached, current_atlas, chinese_font);
        }
        return cached.clone;
    }

    if (g_unity_object_instantiate_info == nullptr || g_runtime_invoke == nullptr) {
        return nullptr;
    }
    ManagedObjectPin src_pin(source_material);
    ManagedObjectPin font_pin(chinese_font);
    if (!src_pin.alive() || !font_pin.alive()) return nullptr;

    void *args[] = {source_material};
    void *exc = nullptr;
    void *clone = g_runtime_invoke(
            g_unity_object_instantiate_info, nullptr, args, &exc);
    if (exc != nullptr || clone == nullptr || !is_unity_object_alive(clone)) {
        return nullptr;
    }
    ManagedObjectPin clone_guard(clone);
    if (!clone_guard.alive()) return nullptr;

    const std::string src_name = read_unity_object_name(source_material);
    if (!src_name.empty()) {
        set_unity_object_name(clone, src_name + " [ZH]");
    }
    void *synced_atlas = nullptr;
    if (!calibrate_chinese_material_atlas(
            clone, source_material, chinese_font, true, &synced_atlas)) {
        return nullptr;
    }

    SpecialMaterialCloneEntry entry;
    entry.source = source_material;
    entry.source_weak = create_weak_object_handle(source_material);
    entry.font = chinese_font;
    entry.font_weak = create_weak_object_handle(chinese_font);
    entry.clone = clone;
    entry.clone_weak = create_weak_object_handle(clone);
    entry.clone_pin = g_gchandle_new != nullptr ? g_gchandle_new(clone, false) : 0;
    entry.main_tex = synced_atlas;
    uintptr_t identity = new_special_material_identity(clone);

    pthread_mutex_lock(&g_special_material_lock);
    // A full sweep already releases the old entry on same-key replacement.
    const auto release_handles = [](const SpecialMaterialCloneEntry &item) {
        release_object_handle(item.source_weak);
        release_object_handle(item.font_weak);
        release_object_handle(item.clone_weak);
        release_object_handle(item.clone_pin);
    };
    auto &stats = g_special_clone_stats;
    bool event = false;
    if (!entry.source_weak || !entry.clone_weak || !entry.font_weak || !entry.clone_pin) {
        release_handles(entry);
        event = ++stats.failed == 1;
    } else {
        if (g_special_material_clones.size() >= 512) {
            for (const auto &kv : g_special_material_clones) release_handles(kv.second);
            g_special_material_clones.clear();
            event = ++stats.sweeps == 1;
        } else {
            auto old = g_special_material_clones.find(source_material);
            if (old != g_special_material_clones.end()) {
                release_handles(old->second);
                event = ++stats.replacements == 1;
            }
        }
        entry.revision = ++g_special_clone_revision;
        g_special_material_clones[source_material] = entry;
    }
    stats.record(event);
    g_chinese_special_materials.remember(clone, identity);
    pthread_mutex_unlock(&g_special_material_lock);

    LT_LOGI("Created special Chinese material clone=%p source=%p(\"%s\") font=%p",
            clone, source_material, src_name.c_str(), chinese_font);
    return clone;
}

bool sync_special_chinese_material_from_source(
        void *source_material, void *chinese_font) {
    if (source_material == nullptr || !is_unity_object_alive(source_material)) {
        return false;
    }
    const auto cached = read_special_clone(source_material);
    if (!cached.clone) return false;
    void *target_font = (chinese_font != nullptr && is_unity_object_alive(chinese_font)) ?
            chinese_font : cached.font;
    if (target_font == nullptr || !is_unity_object_alive(target_font)) {
        if (!ensure_tmp_font()) return false;
        target_font = g_tmp_font_asset;
    }
    if (target_font == nullptr || !is_unity_object_alive(target_font)) {
        return false;
    }
    void *synced_atlas = nullptr;
    if (!calibrate_chinese_material_atlas(
            cached.clone, source_material, target_font, true, &synced_atlas)) {
        return false;
    }
    commit_special_clone(source_material, cached, synced_atlas, target_font);
    return true;
}

std::vector<std::string> build_tmp_font_resource_prefixes() {
    std::vector<std::string> prefixes;
    if (g_tmp_get_default_font_asset_path_info != nullptr &&
        g_runtime_invoke != nullptr) {
        void *exc = nullptr;
        void *path_obj = g_runtime_invoke(
                g_tmp_get_default_font_asset_path_info, nullptr, nullptr, &exc);
        if (exc == nullptr && path_obj != nullptr) {
            std::string base = read_managed_string_value(path_obj);
            if (!base.empty()) {
                if (base.back() != '/') base.push_back('/');
                prefixes.push_back(base);
            }
        }
    }
    auto add_unique = [&](const char *p) {
        for (const std::string &existing : prefixes) {
            if (existing == p) return;
        }
        prefixes.emplace_back(p);
    };
    add_unique("Font/");
    add_unique("Fonts & Materials/");
    add_unique("");
    return prefixes;
}

void *find_lyrics_base_fallback_material(void *chinese_font) {
    if (chinese_font == nullptr) return nullptr;
    void *cached = nullptr;
    uintptr_t cached_weak = 0;
    pthread_mutex_lock(&g_special_material_lock);
    cached = g_lyrics_base_fallback_clone;
    cached_weak = g_lyrics_base_fallback_weak;
    pthread_mutex_unlock(&g_special_material_lock);
    if (cached != nullptr && resolve_live_object(cached_weak, cached) == cached) {
        return get_or_create_special_chinese_material(cached, chinese_font);
    }

    static const char *const kLyricsBasePaths[] = {
            "JP/title)corporate logo(bold)/Corporate-Logo-Bold-ver2 SDF Lyrics",
            "KR/p)SCDream(light)/SCDream5 Lyrics",
            "EN/title)mikodacs/Mikodacs SDF Lyrics"
    };
    const std::vector<std::string> prefixes = build_tmp_font_resource_prefixes();
    void *loaded = nullptr;
    for (const char *rel : kLyricsBasePaths) {
        for (const std::string &pref : prefixes) {
            loaded = resources_load_material(pref + rel);
            if (loaded != nullptr) break;
        }
        if (loaded != nullptr) break;
    }
    if (loaded == nullptr) return nullptr;
    void *clone = get_or_create_special_chinese_material(loaded, chinese_font);
    if (clone != nullptr) {
        pthread_mutex_lock(&g_special_material_lock);
        release_object_handle(g_lyrics_base_fallback_weak);
        release_object_handle(g_lyrics_base_fallback_pin);
        g_lyrics_base_fallback_clone = clone;
        g_lyrics_base_fallback_weak = create_weak_object_handle(clone);
        g_lyrics_base_fallback_pin = g_gchandle_new != nullptr ?
                g_gchandle_new(clone, false) : 0;
        pthread_mutex_unlock(&g_special_material_lock);
    }
    return clone;
}

bool compute_tmp_string_hashes(const char *name, std::vector<int32_t> *out_hashes) {
    if (name == nullptr || out_hashes == nullptr || g_runtime_invoke == nullptr ||
        g_object_unbox == nullptr) {
        return false;
    }
    void *managed_name = new_managed_string(name);
    if (managed_name == nullptr) return false;

    const void *hash_fns[] = {
            g_tmp_get_simple_hash_code_info,
            g_tmp_get_hash_case_insensitive_info,
            g_tmp_get_simple_hash_lower_info,
    };
    out_hashes->clear();
    for (const void *fn : hash_fns) {
        if (fn == nullptr) continue;
        void *args[] = {managed_name};
        void *exc = nullptr;
        void *boxed = g_runtime_invoke(fn, nullptr, args, &exc);
        void *unboxed = (exc == nullptr && boxed != nullptr) ?
                g_object_unbox(boxed) : nullptr;
        if (unboxed == nullptr) continue;
        int32_t h = 0;
        memcpy(&h, unboxed, sizeof(h));
        if (std::find(out_hashes->begin(), out_hashes->end(), h) ==
            out_hashes->end()) {
            out_hashes->push_back(h);
        }
    }
    return !out_hashes->empty();
}

int32_t register_material_in_ref_manager(
        void *ref_mgr, const char *name, void *material) {
    if (ref_mgr == nullptr || name == nullptr || material == nullptr ||
        g_material_ref_mgr_add_font_mat_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return 0;
    }
    std::vector<int32_t> hashes;
    if (!compute_tmp_string_hashes(name, &hashes)) return 0;

    static const char *const kLookupFields[] = {"m_FontMaterialReferenceLookup"};
    void *lookup_dict = read_named_object_field(ref_mgr, kLookupFields, 1);
    const void *dict_set_item = nullptr;
    if (lookup_dict != nullptr && g_object_get_class != nullptr &&
        g_class_get_method != nullptr) {
        dict_set_item = g_class_get_method(
                g_object_get_class(lookup_dict), "set_Item", 2);
    }

    int32_t written = 0;
    void *add_target = method_is_static(g_material_ref_mgr_add_font_mat_info) ?
            nullptr : ref_mgr;
    for (int32_t hash_code : hashes) {
        bool ok = false;
        if (lookup_dict != nullptr && dict_set_item != nullptr) {
            void *set_args[] = {&hash_code, material};
            void *set_exc = nullptr;
            g_runtime_invoke(dict_set_item, lookup_dict, set_args, &set_exc);
            if (set_exc == nullptr) ok = true;
        }
        if (add_target != nullptr ||
            method_is_static(g_material_ref_mgr_add_font_mat_info)) {
            void *add_args[] = {&hash_code, material};
            void *add_exc = nullptr;
            g_runtime_invoke(
                    g_material_ref_mgr_add_font_mat_info, add_target,
                    add_args, &add_exc);
            if (add_exc == nullptr) ok = true;
        }
        if (ok) ++written;
    }
    return written;
}

bool ensure_lyrics_style_presets_registered() {
    if (!ensure_tmp_font() || g_tmp_font_asset == nullptr ||
        g_material_ref_mgr_get_instance_info == nullptr ||
        g_material_ref_mgr_add_font_mat_info == nullptr ||
        g_tmp_get_simple_hash_code_info == nullptr ||
        g_unity_object_instantiate_info == nullptr ||
        g_runtime_invoke == nullptr) {
        return false;
    }
    void *exc_mgr = nullptr;
    void *ref_mgr = g_runtime_invoke(
            g_material_ref_mgr_get_instance_info, nullptr, nullptr, &exc_mgr);
    if (exc_mgr != nullptr || ref_mgr == nullptr) return false;

    bool all_ready = false;
    pthread_mutex_lock(&g_special_material_lock);
    if (g_last_mat_ref_manager == ref_mgr &&
        (g_last_mat_ref_manager_weak == 0 ||
         resolve_live_object(g_last_mat_ref_manager_weak, ref_mgr) == ref_mgr)) {
        all_ready = true;
        for (size_t i = 0; i < 4; ++i) {
            if (g_lyric_preset_clones[i].clone == nullptr ||
                resolve_live_object(
                        g_lyric_preset_clones[i].clone_weak,
                        g_lyric_preset_clones[i].clone) != g_lyric_preset_clones[i].clone) {
                all_ready = false;
                break;
            }
        }
    }
    pthread_mutex_unlock(&g_special_material_lock);
    if (all_ready) return true;

    const std::vector<std::string> prefixes = build_tmp_font_resource_prefixes();
    int32_t ready_clones = 0;
    int32_t entries_written = 0;
    for (size_t i = 0; i < 4; ++i) {
        const LyricPresetSpec &spec = kLyricStylePresetSpecs[i];
        void *live_clone = nullptr;
        pthread_mutex_lock(&g_special_material_lock);
        if (g_lyric_preset_clones[i].clone != nullptr) {
            live_clone = resolve_live_object(
                    g_lyric_preset_clones[i].clone_weak,
                    g_lyric_preset_clones[i].clone);
        }
        pthread_mutex_unlock(&g_special_material_lock);

        if (live_clone != nullptr) {
            calibrate_chinese_material_atlas(
                    live_clone, live_clone, g_tmp_font_asset, false);
        } else {
            void *src_mat = nullptr;
            for (const char *rel : spec.paths) {
                for (const std::string &pref : prefixes) {
                    src_mat = resources_load_material(pref + rel);
                    if (src_mat != nullptr) break;
                }
                if (src_mat != nullptr) break;
            }
            if (src_mat == nullptr) {
                LT_LOGW("Lyrics preset source not found key=%s", spec.zh_name);
                continue;
            }
            ManagedObjectPin src_pin(src_mat);
            void *args[] = {src_mat};
            void *exc = nullptr;
            live_clone = g_runtime_invoke(
                    g_unity_object_instantiate_info, nullptr, args, &exc);
            if (exc != nullptr || live_clone == nullptr ||
                !is_unity_object_alive(live_clone)) {
                continue;
            }
            ManagedObjectPin clone_pin(live_clone);
            set_unity_object_name(live_clone, spec.zh_name);
            if (!calibrate_chinese_material_atlas(
                    live_clone, src_mat, g_tmp_font_asset, true)) {
                continue;
            }
            uintptr_t weak = create_weak_object_handle(live_clone);
            uintptr_t pin = g_gchandle_new != nullptr ?
                    g_gchandle_new(live_clone, false) : 0;
            uintptr_t identity = new_special_material_identity(live_clone);
            pthread_mutex_lock(&g_special_material_lock);
            release_object_handle(g_lyric_preset_clones[i].clone_weak);
            release_object_handle(g_lyric_preset_clones[i].clone_pin);
            g_lyric_preset_clones[i].clone = live_clone;
            g_lyric_preset_clones[i].clone_weak = weak;
            g_lyric_preset_clones[i].clone_pin = pin;
            g_chinese_special_materials.remember(live_clone, identity);
            pthread_mutex_unlock(&g_special_material_lock);
        }

        ++ready_clones;
        entries_written += register_material_in_ref_manager(
                ref_mgr, spec.zh_name, live_clone);
        for (const char *official_path : spec.paths) {
            entries_written += register_material_in_ref_manager(
                    ref_mgr, official_path, live_clone);
        }
    }

    pthread_mutex_lock(&g_special_material_lock);
    if (g_last_mat_ref_manager != ref_mgr) {
        release_object_handle(g_last_mat_ref_manager_weak);
        g_last_mat_ref_manager = ref_mgr;
        g_last_mat_ref_manager_weak = create_weak_object_handle(ref_mgr);
    }
    pthread_mutex_unlock(&g_special_material_lock);
    LT_LOGI("Registered official+ZH lyric presets clones=%d/4 refMgr=%p entries=%d",
            ready_clones, ref_mgr, entries_written);
    return ready_clones > 0;
}

std::string strip_tmp_tags_for_glyph_preload(const std::string &text) {
    std::string plain;
    plain.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        size_t lt = text.find('<', i);
        if (lt == std::string::npos) {
            plain.append(text, i, std::string::npos);
            break;
        }
        plain.append(text, i, lt - i);
        size_t gt = text.find('>', lt + 1);
        if (gt == std::string::npos) {
            plain.append(text, lt, std::string::npos);
            break;
        }
        i = gt + 1;
    }
    return plain;
}

bool contains_non_ascii_utf8(const std::string &text) {
    for (unsigned char ch : text) {
        if ((ch & 0x80) != 0) return true;
    }
    return false;
}

std::unordered_set<uint32_t> g_preloaded_lyric_codepoints;
void *g_preloaded_lyric_font = nullptr;

void preload_lyric_cjk_glyphs_cached(void *font, const std::string &plain_text) {
    if (font == nullptr || plain_text.empty()) return;
    std::unordered_set<uint32_t> pending;
    size_t offset = 0;
    uint32_t cp = 0;
    while (decode_next_utf8_codepoint(plain_text, &offset, &cp)) {
        if (cp >= 0x80) pending.insert(cp);
    }
    if (pending.empty()) return;
    pthread_mutex_lock(&g_special_material_lock);
    if (g_preloaded_lyric_font != font) {
        g_preloaded_lyric_codepoints.clear();
        g_preloaded_lyric_font = font;
    }
    for (auto it = pending.begin(); it != pending.end();) {
        if (g_preloaded_lyric_codepoints.count(*it)) it = pending.erase(it);
        else ++it;
    }
    pthread_mutex_unlock(&g_special_material_lock);
    if (pending.empty()) return;

    // A failed batch may still add some glyphs. Only cache verified results.
    // A one-argument HasCharacter overload may take a 16-bit character.
    if (!try_add_font_characters(font, plain_text)) {
        for (auto it = pending.begin(); it != pending.end();) {
            if (*it > 0xffff || !invoke_font_has_character(
                    g_tmp_font_has_character_info, font, static_cast<int32_t>(*it))) {
                it = pending.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (pending.empty()) return;
    pthread_mutex_lock(&g_special_material_lock);
    if (g_preloaded_lyric_font == font) {
        if (g_preloaded_lyric_codepoints.size() >= 8192) {
            g_preloaded_lyric_codepoints.clear();
        }
        g_preloaded_lyric_codepoints.insert(pending.begin(), pending.end());
    }
    pthread_mutex_unlock(&g_special_material_lock);
}

void *find_special_clone_for_source(void *source_material) {
    if (source_material == nullptr) return nullptr;
    // Validate both ends before releasing the lock. A replacement may recycle the handles.
    void *result = nullptr;
    pthread_mutex_lock(&g_special_material_lock);
    auto it = g_special_material_clones.find(source_material);
    if (it != g_special_material_clones.end()) {
        const auto &entry = it->second;
        if (resolve_live_object(entry.source_weak, entry.source) == source_material) {
            result = resolve_live_object(entry.clone_weak, entry.clone);
        }
        if (!result) {
            release_object_handle(entry.source_weak);
            release_object_handle(entry.font_weak);
            release_object_handle(entry.clone_weak);
            release_object_handle(entry.clone_pin);
            g_special_material_clones.erase(it);
        }
        auto &stats = g_special_clone_stats;
        stats.record(!result && ++stats.invalid == 1);
    }
    pthread_mutex_unlock(&g_special_material_lock);
    return result;
}

std::string strip_outer_style_tag(
        const std::string &text, std::string *out_open_tag,
        std::string *out_close_tag) {
    if (text.empty()) return text;
    std::string trimmed = text;
    std::string open_tag;
    std::string close_tag;
    if (trimmed.front() == '<') {
        size_t gt = trimmed.find('>');
        if (gt != std::string::npos) {
            std::string inner_l = ascii_lower_copy(trimmed.substr(1, gt - 1));
            if (inner_l.compare(0, 6, "style=") == 0) {
                open_tag = trimmed.substr(0, gt + 1);
                trimmed.erase(0, gt + 1);
            }
        }
    }
    if (!open_tag.empty()) {
        const std::string lower_tail = ascii_lower_copy(trimmed);
        if (lower_tail.size() >= 8 &&
            lower_tail.compare(lower_tail.size() - 8, 8, "</style>") == 0) {
            close_tag = trimmed.substr(trimmed.size() - 8);
            trimmed.resize(trimmed.size() - 8);
        } else if (lower_tail.size() >= 7 &&
                   lower_tail.compare(lower_tail.size() - 7, 7, "</font>") == 0) {
            close_tag = trimmed.substr(trimmed.size() - 7);
            trimmed.resize(trimmed.size() - 7);
        }
    }
    if (out_open_tag != nullptr) *out_open_tag = open_tag;
    if (out_close_tag != nullptr) *out_close_tag = close_tag;
    return trimmed;
}

void *translate_lyrics_managed_string(void *managed_text) {
    if (managed_text == nullptr || g_string_length == nullptr ||
        g_string_chars == nullptr || g_string_new_utf16 == nullptr) {
        return managed_text;
    }
    const std::string orig_utf8 = read_managed_string_value(managed_text);
    if (orig_utf8.empty()) return managed_text;

    if (is_translated_managed_string(managed_text) &&
        contains_non_ascii_utf8(orig_utf8) &&
        !contains_japanese_kana(orig_utf8)) {
        ensure_lyrics_style_presets_registered();
        return managed_text;
    }

    void *translated_obj = translate_managed_string(managed_text);
    std::string utf8_result = read_managed_string_value(translated_obj);

    if (translated_obj == managed_text &&
        !is_translated_managed_string(managed_text)) {
        // Fallback 1: vocal=1 9xx duplicate line missing <style> prefix in pack
        std::string open_tag, close_tag;
        const std::string body = strip_outer_style_tag(
                orig_utf8, &open_tag, &close_tag);
        if (open_tag.empty()) {
            static const char *const kStylePrefixes[] = {
                    "<style=\"djp_CP6_2\">",
                    "<style=\"djp_CP6_1\">",
                    "<style=\"djp\">",
                    "<style=\"DJP_CP9_1\">"
            };
            for (const char *pref : kStylePrefixes) {
                for (int mode = 0; mode < 2; ++mode) {
                    const std::string candidate = mode == 0 ?
                            (std::string(pref) + orig_utf8) :
                            (std::string(pref) + orig_utf8 + "</style>");
                    const std::string *matched_tr = nullptr;
                    auto h1 = g_index.find(candidate);
                    if (h1 != g_index.end()) {
                        matched_tr = &h1->second;
                    } else {
                        auto h2 = g_fallback_index.find(candidate);
                        if (h2 != g_fallback_index.end()) {
                            matched_tr = &h2->second;
                        }
                    }
                    if (matched_tr != nullptr) {
                        std::string stripped = strip_outer_style_tag(
                                *matched_tr, nullptr, nullptr);
                        if (!stripped.empty()) {
                            utf8_result = stripped;
                            break;
                        }
                    }
                }
                if (utf8_result != orig_utf8) break;
            }
        } else if (!body.empty() && body != orig_utf8) {
            // Fallback 2: source wrapped in <style=...>, try translating inner body
            void *body_managed = new_managed_string(body);
            if (body_managed != nullptr) {
                void *body_tr = translate_managed_string(body_managed);
                if (body_tr != body_managed) {
                    utf8_result = open_tag + read_managed_string_value(body_tr) +
                            close_tag;
                }
            }
        }
    }

    if (utf8_result.find("<style") != std::string::npos ||
        utf8_result.find("<STYLE") != std::string::npos) {
        ensure_lyrics_style_presets_registered();
    }

    if (utf8_result == orig_utf8 && translated_obj != managed_text) {
        return translated_obj;
    }
    if (utf8_result == orig_utf8) {
        return managed_text;
    }

    void *final_obj = new_managed_string(utf8_result);
    if (final_obj == nullptr) return translated_obj;
    remember_translation_owned_string(final_obj);
    if (contains_non_ascii_utf8(utf8_result)) {
        pthread_mutex_lock(&g_font_state_lock);
        g_translated_managed_texts.insert(utf8_result);
        pthread_mutex_unlock(&g_font_state_lock);
    }
    return final_obj;
}

void clear_tmp_font_fallback_table(void *asset) {
    if (asset == nullptr || g_object_get_class == nullptr ||
        g_class_get_method == nullptr || g_runtime_invoke == nullptr) {
        return;
    }
    static const char *const fields[] = {
            "m_FallbackFontAssetTable", "fallbackFontAssetTable"
    };
    void *fallbacks = read_named_object_field(
            asset, fields, sizeof(fields) / sizeof(fields[0]));
    if (fallbacks == nullptr) return;
    const void *clear_method = g_class_get_method(
            g_object_get_class(fallbacks), "Clear", 0);
    if (clear_method != nullptr) {
        void *exception = nullptr;
        g_runtime_invoke(clear_method, fallbacks, nullptr, &exception);
        LT_LOGI("Cleared TMP font asset fallback table asset=%p exception=%p",
                asset, exception);
    }
}

void prepend_tmp_font_fallback(void *asset, void *chinese_font) {
    if (asset == nullptr || chinese_font == nullptr ||
        asset == g_tmp_font_asset || asset == g_tmp_regular_font_asset ||
        g_object_get_class == nullptr || g_class_get_method == nullptr ||
        g_runtime_invoke == nullptr) {
        return;
    }
    static const char *const fields[] = {
            "m_FallbackFontAssetTable", "fallbackFontAssetTable"
    };
    void *fallbacks = read_named_object_field(
            asset, fields, sizeof(fields) / sizeof(fields[0]));
    if (fallbacks == nullptr) return;
    ManagedObjectPin fallbacks_pin(fallbacks);
    if (!fallbacks_pin.alive()) return;
    int32_t count = 0;
    if (read_collection_count(fallbacks, &count) && count > 0) {
        void *first = read_collection_item(fallbacks, 0);
        if (first == chinese_font) return;
    }
    std::vector<void *> existing;
    int32_t bounded_count = std::min(std::max(count, 0), 16);
    existing.reserve(static_cast<size_t>(bounded_count));
    for (int32_t i = 0; i < bounded_count; ++i) {
        void *item = read_collection_item(fallbacks, i);
        if (item != nullptr && item != chinese_font &&
            item != g_tmp_font_asset && item != g_tmp_regular_font_asset) {
            existing.push_back(item);
        }
    }
    void *list_class = g_object_get_class(fallbacks);
    const void *clear_method = list_class == nullptr ? nullptr :
            g_class_get_method(list_class, "Clear", 0);
    const void *add_method = list_class == nullptr ? nullptr :
            g_class_get_method(list_class, "Add", 1);
    if (clear_method == nullptr || add_method == nullptr) return;
    void *exception = nullptr;
    g_runtime_invoke(clear_method, fallbacks, nullptr, &exception);
    if (exception != nullptr) return;
    void *primary_args[] = {chinese_font};
    g_runtime_invoke(add_method, fallbacks, primary_args, &exception);
    if (g_tmp_regular_font_asset != nullptr && g_tmp_regular_font_asset != chinese_font) {
        void *regular_args[] = {g_tmp_regular_font_asset};
        void *reg_exception = nullptr;
        g_runtime_invoke(add_method, fallbacks, regular_args, &reg_exception);
    }
    for (void *item : existing) {
        void *item_args[] = {item};
        void *item_exception = nullptr;
        g_runtime_invoke(add_method, fallbacks, item_args, &item_exception);
    }
    LT_LOGI("Prepended Chinese TMP fallback to source font=%p (%s) previousCount=%d",
            asset, read_unity_object_name(asset).c_str(), count);
}

void *read_font_material_collection(void *asset) {
    void *materials = invoke_object_getter(
            g_tmp_font_get_materials_info, asset);
    if (materials != nullptr) return materials;
    static const char *const fields[] = {
            "m_MaterialArray", "m_Materials", "m_materialArray"
    };
    return read_named_object_field(
            asset, fields, sizeof(fields) / sizeof(fields[0]));
}

void *read_tmp_material_collection(void *instance) {
    void *published = invoke_object_getter(g_tmp_get_font_materials_info, instance);
    int32_t published_count = 0;
    if (published != nullptr && read_collection_count(published, &published_count) &&
        published_count > 0) {
        return published;
    }
    // The public getter can briefly return an empty view while the mesh is
    // rebuilding. In that window, inspect TMP's actual per-submesh backing list.
    static const char *const fields[] = {
            "m_fontMaterials", "m_fontSharedMaterials", "m_FontMaterials"
    };
    void *materials = read_named_object_field(
            instance, fields, sizeof(fields) / sizeof(fields[0]));
    int32_t material_count = 0;
    if (materials != nullptr && read_collection_count(materials, &material_count) &&
        material_count > 0) {
        return materials;
    }
    return published != nullptr ? published : materials;
}

bool apply_chinese_material_underlay(void *material, bool force) {
    if (material == nullptr || !is_unity_object_alive(material) ||
        g_runtime_invoke == nullptr) {
        return false;
    }
    ManagedObjectPin material_pin(material);
    if (!material_pin.alive()) {
        uint64_t failures = g_material_pin_failures.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (failures <= 12 || failures % 250 == 0) {
            LT_LOGW("Skipped invalid TMP material instance=%p failures=%llu",
                    material, static_cast<unsigned long long>(failures));
        }
        return false;
    }
    pthread_mutex_lock(&g_font_state_lock);
    auto styled = g_styled_chinese_materials.find(material);
    bool already_styled = false;
    if (styled != g_styled_chinese_materials.end()) {
        void *live_target = g_gchandle_get_target == nullptr ? nullptr :
                g_gchandle_get_target(styled->second);
        already_styled = live_target == material;
        if (!already_styled) {
            if (g_gchandle_free != nullptr && styled->second != 0) {
                g_gchandle_free(styled->second);
            }
            g_styled_chinese_materials.erase(styled);
        } else if (force) {
            if (g_gchandle_free != nullptr && styled->second != 0) {
                g_gchandle_free(styled->second);
            }
            g_styled_chinese_materials.erase(styled);
            already_styled = false;
        }
    }
    if (already_styled && !force) {
        pthread_mutex_unlock(&g_font_state_lock);
        return false;
    }
    uintptr_t weak_handle = create_weak_object_handle(material);
    if (weak_handle != 0) {
        if (g_styled_chinese_materials.size() >= 4096) {
            if (g_gchandle_free != nullptr) {
                for (const auto &entry : g_styled_chinese_materials) {
                    if (entry.second != 0) g_gchandle_free(entry.second);
                }
            }
            g_styled_chinese_materials.clear();
        }
        g_styled_chinese_materials[material] = weak_handle;
    }
    pthread_mutex_unlock(&g_font_state_lock);

    void *width_name = new_managed_string("_OutlineWidth");
    void *dilate_name = new_managed_string("_FaceDilate");
    void *softness_name = new_managed_string("_OutlineSoftness");
    void *outline_color_name = new_managed_string("_OutlineColor");
    void *underlay_color_name = new_managed_string("_UnderlayColor");
    void *underlay_offset_x_name = new_managed_string("_UnderlayOffsetX");
    void *underlay_offset_y_name = new_managed_string("_UnderlayOffsetY");
    void *underlay_dilate_name = new_managed_string("_UnderlayDilate");
    void *underlay_softness_name = new_managed_string("_UnderlaySoftness");
    // 战斗文本采用 PC 版的白字黑托底。Outline 会向内侵蚀笔画并在小字号下
    // 把相邻字符粘在一起，因此这里明确归零，只修改 Underlay。
    const float outline_width = limbus_text_layout::kChineseOutlineWidth;
    const float face_dilate = limbus_text_layout::kChineseFaceDilate;
    float zero = 0.0f;
    if (dilate_name != nullptr && g_material_set_float_info != nullptr) {
        float value = face_dilate;
        void *args[] = {dilate_name, &value};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (width_name != nullptr && g_material_set_float_info != nullptr) {
        float value = outline_width;
        void *args[] = {width_name, &value};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (softness_name != nullptr && g_material_set_float_info != nullptr) {
        void *args[] = {softness_name, &zero};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (outline_color_name != nullptr && g_material_set_color_info != nullptr) {
        float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        void *args[] = {outline_color_name, black};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_color_info, material, args, &exception);
    }
    // Underlay 绘制在填充层后方，不会改变字形内部的白色笔画。
    if (underlay_color_name != nullptr && g_material_set_color_info != nullptr) {
        float black[4] = {0.0f, 0.0f, 0.0f,
                          limbus_text_layout::kChineseUnderlayAlpha};
        void *args[] = {underlay_color_name, black};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_color_info, material, args, &exception);
    }
    const float underlay_offset_x = limbus_text_layout::kChineseTitleUnderlayOffsetX;
    const float underlay_offset_y = limbus_text_layout::kChineseTitleUnderlayOffsetY;
    const float underlay_dilate = limbus_text_layout::kChineseUnderlayDilate;
    if (underlay_offset_x_name != nullptr && g_material_set_float_info != nullptr) {
        float value = underlay_offset_x;
        void *args[] = {underlay_offset_x_name, &value};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (underlay_offset_y_name != nullptr && g_material_set_float_info != nullptr) {
        float value = underlay_offset_y;
        void *args[] = {underlay_offset_y_name, &value};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (underlay_dilate_name != nullptr && g_material_set_float_info != nullptr) {
        float value = underlay_dilate;
        void *args[] = {underlay_dilate_name, &value};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    if (underlay_softness_name != nullptr && g_material_set_float_info != nullptr) {
        void *args[] = {underlay_softness_name, &zero};
        void *exception = nullptr;
        g_runtime_invoke(g_material_set_float_info, material, args, &exception);
    }
    write_material_keyword_property(material, "UNDERLAY_ON", true);
    write_material_keyword_property(material, "UNDERLAY_OFF", false);
    MaterialOutlineStyle applied = read_material_outline(material);
    LT_LOGI("Chinese SDF underlay material=%p width=%.3f faceDilate=%.3f "
            "underlayOffset=(%.3f,%.3f) dilate=%.3f",
            material, applied.width, applied.face_dilate,
            underlay_offset_x, underlay_offset_y, underlay_dilate);
    return true;
}

int32_t apply_chinese_material_collection(void *collection, bool force) {
    int32_t count = 0;
    if (!read_collection_count(collection, &count)) return 0;
    count = std::min(count, 64);
    int32_t styled = 0;
    for (int32_t index = 0; index < count; ++index) {
        void *material = read_collection_item(collection, index);
        if (material == nullptr) continue;
        if (apply_chinese_material_underlay(material, force)) ++styled;
    }
    return styled;
}

void apply_chinese_font_materials_for(void *asset) {
    if (asset == nullptr || g_runtime_invoke == nullptr) return;
    ManagedObjectPin asset_pin(asset);
    if (!asset_pin.alive()) return;
    void *base_material = invoke_object_getter(g_tmp_font_get_material_info, asset);
    if (base_material != nullptr) {
        apply_chinese_material_underlay(base_material, false);
    }
    void *materials = read_font_material_collection(asset);
    if (materials == nullptr) return;
    ManagedObjectPin materials_pin(materials);
    if (!materials_pin.alive()) return;
    int32_t count = 0;
    if (!read_collection_count(materials, &count)) return;
    count = std::min(count, 64);
    int32_t styled = apply_chinese_material_collection(materials, false);
    LT_LOGI("Chinese SDF font materials asset=%p count=%d styled=%d",
            asset, count, styled);
}

void apply_chinese_font_materials() {
    apply_chinese_font_materials_for(g_tmp_font_asset);
    apply_chinese_font_materials_for(g_tmp_regular_font_asset);
}

void sync_material_owners_after_mutation(
        void *material, bool full_resync_existing_clone);

bool revalidate_tmp_special_effect_state(
        void *instance, TmpComponentState *state) {
    if (instance == nullptr || state == nullptr || !state->preserve_special_effect) {
        return false;
    }
    if (is_battle_lyric_tmp(instance)) return true;
    void *live_source_mat = resolve_live_object(
            state->source_material_weak_handle, state->source_material);
    if (live_source_mat == nullptr) {
        live_source_mat = resolve_live_object(
                state->shared_material_weak_handle, state->shared_material);
    }
    if (live_source_mat == nullptr || !is_unity_object_alive(live_source_mat) ||
        is_chinese_special_material(live_source_mat)) {
        return true;
    }
    if (is_special_effect_tmp_material(live_source_mat) ||
        should_preserve_dynamic_dialog_material(instance, live_source_mat, state)) {
        return true;
    }
    sync_special_chinese_material_from_source(live_source_mat, nullptr);
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        saved->second.preserve_special_effect = false;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    state->preserve_special_effect = false;
    LT_LOGI("Cleared stale TMP special/custom-color state instance=%p name=%s source=%p(\"%s\")",
            instance, read_unity_object_name(instance).c_str(),
            live_source_mat, read_unity_object_name(live_source_mat).c_str());
    return false;
}

std::vector<void *> collect_source_material_owners(void *material) {
    std::vector<void *> result;
    if (material == nullptr) return result;
    pthread_mutex_lock(&g_font_state_lock);
    auto registered = g_source_material_owners.find(material);
    if (registered != g_source_material_owners.end()) {
        for (const auto &owner : registered->second) {
            auto saved = g_original_tmp_states.find(owner.instance);
            if (saved == g_original_tmp_states.end()) continue;
            const auto &state = saved->second;
            if (state.owner_generation != owner.generation ||
                !resolve_live_object(state.instance_weak_handle, owner.instance)) continue;
            // An instance preset and its shared preset may both drive a control.
            if ((state.source_material == material &&
                 resolve_live_object(state.source_material_weak_handle, material)) ||
                (state.shared_material == material &&
                 resolve_live_object(state.shared_material_weak_handle, material))) {
                result.push_back(owner.instance);
            }
        }
    }
    pthread_mutex_unlock(&g_font_state_lock);
    return result;
}

// Decide after the special-material branches, using the live preset, never a
// remembered line or the last speaker. Preserve the unmodified source style
// for material routing and restoration.
limbus_voice::Scene voice_face_target(void *instance, const TmpComponentState &state,
                                      const std::string &name, const std::string &parent,
                                      void *source) {
    using limbus_voice::Scene;
    const auto &style = state.source_material_style;
    if (!style.has_face_color || state.preserve_special_effect || state.skill_voice ||
        !source || source != state.source_material) return Scene::None;
    const auto scene = limbus_voice::identify(name, parent, [instance] {
        return read_unity_ancestor_names(instance, 5);
    });
    if (scene == Scene::None || !limbus_voice::neutral_gain(style.face_color) ||
        !is_unity_object_alive(source) ||
        !limbus_voice::common_glow(read_unity_object_name(source)) ||
        has_effective_glow_on_material(source)) return Scene::None;
    return scene;
}

void sync_translated_tmp_materials(void *instance, bool force = false) {
    (void)force;
    if (instance == nullptr) return;
    if (is_battle_lyric_tmp(instance)) {
        ensure_translated_tmp_material(instance);
        return;
    }
    TmpComponentState state;
    if (!find_tmp_component_state(instance, &state)) return;
    if (revalidate_tmp_special_effect_state(instance, &state)) {
        ensure_translated_tmp_material(instance);
        return;
    }
    refresh_tmp_source_material_style(instance, &state);
    void *live_source_mat = resolve_live_object(
            state.source_material_weak_handle, state.source_material);
    if (live_source_mat != nullptr &&
        (is_special_effect_tmp_material(live_source_mat) ||
         should_preserve_dynamic_dialog_material(
                 instance, live_source_mat, &state))) {
        pthread_mutex_lock(&g_font_state_lock);
        auto saved = g_original_tmp_states.find(instance);
        if (saved != g_original_tmp_states.end()) {
            saved->second.preserve_special_effect = true;
        }
        pthread_mutex_unlock(&g_font_state_lock);
        ensure_translated_tmp_material(instance);
        return;
    }
    const std::string component_name = read_unity_object_name(instance);
    const std::string parent_name = read_unity_parent_name(instance);
    const bool top_status =
            is_top_battle_state_control(component_name, parent_name);
    const bool bottom_status =
            is_bottom_battle_status_control(component_name, parent_name);
    const bool preserve_source_color = should_preserve_source_material_color(
            instance, state, component_name, parent_name);
    if (top_status) {
        restore_tmp_visual_colors(instance, state);
    }
    ensure_translated_tmp_material(instance);
    const bool mirror_reward_sync = is_mirror_dungeon_reward_control(component_name, parent_name);
    if (mirror_reward_sync) {
        return;
    }
    const auto title_underlay = info_title_underlay(
            component_name, parent_name, live_source_mat, state.source_material_style);
    const auto voice = voice_face_target(instance, state, component_name, parent_name, live_source_mat);
    const bool is_battle_control_sync = top_status || bottom_status ||
            title_underlay != InfoTitleUnderlay::Default ||
            is_battle_skill_banner_control(component_name, parent_name) ||
            is_battle_winrate_control(component_name, parent_name) ||
            state.preserve_source_outline || state.use_regular_title_font ||
            state.identity_detail_title || preserve_source_color ||
            voice != limbus_voice::Scene::None;
    void *materials = read_tmp_material_collection(instance);
    if (materials != nullptr) {
        ManagedObjectPin materials_pin(materials);
        if (!materials_pin.alive()) return;
        // TMP's fontMaterials property exposes the component-local material
        // instances for every generated submesh, including later fallback or
        // atlas materials. Apply to the full list so one translated string
        // cannot end up with underlay on only the first material.
        int32_t count = 0;
        if (!read_collection_count(materials, &count)) return;
        count = std::min(count, 64);
        int32_t styled = 0;
        void *active_asset = g_tmp_get_font == nullptr ? nullptr :
                g_tmp_get_font(instance, g_tmp_get_font_info);
        const bool protect_base = title_underlay == InfoTitleUnderlay::Personality ||
                                  voice != limbus_voice::Scene::None;
        void *base = protect_base && active_asset ?
                invoke_object_getter(g_tmp_font_get_material_info, active_asset) : nullptr;
        const float face_dilate = limbus_text_layout::translated_face_dilate(
                active_asset != nullptr && active_asset == g_tmp_regular_font_asset,
                state.loading_hint.active);
        for (int32_t index = 0; index < count; ++index) {
            void *material = read_collection_item(materials, index);
            if (material == nullptr) continue;
            if (protect_base && (material == base || material == live_source_mat)) continue;
            ManagedObjectPin material_pin(material);
            if (!material_pin.alive()) continue;
            if (voice != limbus_voice::Scene::None) {
                // The collection fallback may still contain shared font assets.
                const auto target_name = read_unity_object_name(material);
                if ((target_name.find("(Instance)") == std::string::npos &&
                     target_name.find("(Clone)") == std::string::npos) ||
                    is_chinese_special_material(material)) continue;
            }
            if (is_battle_control_sync) {
                apply_material_visual_style(
                        material, state.source_material_style, face_dilate,
                        state.preserve_source_outline, bottom_status, title_underlay,
                        voice, limbus_voice::Stage::Sync);
            } else {
                apply_chinese_material_underlay(material, false);
            }
            ++styled;
        }
        uint64_t syncs = g_tmp_material_syncs.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (syncs <= 12 || syncs % 500 == 0) {
            LT_LOGI("TMP translated text materials instance=%p count=%d styled=%d sync=%llu",
                    instance, count, styled,
                    static_cast<unsigned long long>(syncs));
        }
    }
}

bool mirror_source_material_color(
        void *material, const std::string &property, const RuntimeColor &color) {
    if (material == nullptr ||
        (property != "_FaceColor" && property != "_OutlineColor" &&
         property != "_UnderlayColor" && property != "_GlowColor")) {
        return false;
    }
    const std::vector<void *> owners = collect_source_material_owners(material);
    if (owners.empty()) return false;
    size_t winrate_count = 0;
    for (void *instance : owners) {
        bool updated = false;
        pthread_mutex_lock(&g_font_state_lock);
        auto saved = g_original_tmp_states.find(instance);
        if (saved != g_original_tmp_states.end() &&
            (!saved->second.skill_voice || saved->second.source_material == material)) {
            if (property != "_GlowColor") {
                float *target = property == "_FaceColor" ?
                        saved->second.source_material_style.face_color :
                        (property == "_OutlineColor" ?
                                saved->second.source_material_style.outline_color :
                                saved->second.source_material_style.underlay_color);
                target[0] = color.r;
                target[1] = color.g;
                target[2] = color.b;
                target[3] = color.a;
                if (property == "_FaceColor") {
                    saved->second.source_material_style.has_face_color = true;
                } else if (property == "_OutlineColor") {
                    saved->second.source_material_style.has_outline_color = true;
                } else {
                    saved->second.source_material_style.has_underlay_color = true;
                }
            }
            updated = true;
        }
        pthread_mutex_unlock(&g_font_state_lock);
        if (updated) {
            const std::string component_name = read_unity_object_name(instance);
            const std::string parent_name = read_unity_parent_name(instance);
            if (is_battle_winrate_control(component_name, parent_name)) {
                ++winrate_count;
            }
        }
    }
    sync_material_owners_after_mutation(material, false);
    if (winrate_count > 0) {
        uint64_t mutations = g_battle_status_material_set_diagnostics.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (mutations <= 240) {
            LT_LOGI("Battle status material color mutation material=%s property=%s"
                    " color=(%.3f,%.3f,%.3f,%.3f) owners=%zu",
                    read_unity_object_name(material).c_str(), property.c_str(),
                    color.r, color.g, color.b, color.a, winrate_count);
        }
    }
    return true;
}

bool mirror_source_material_float(
        void *material, const std::string &property, float value) {
    if (material == nullptr ||
        (property != "_FaceDilate" && property != "_OutlineWidth" &&
         property != "_OutlineSoftness" && property != "_UnderlayOffsetX" &&
         property != "_UnderlayOffsetY" && property != "_UnderlayDilate" &&
         property != "_UnderlaySoftness" && property != "_GradientScale" &&
         property != "_ScaleRatioA" && property != "_ScaleRatioB" &&
         property != "_ScaleRatioC" && property != "_TextureWidth" &&
         property != "_TextureHeight" && property != "_GlowOffset" &&
         property != "_GlowInner" && property != "_GlowOuter" &&
         property != "_GlowPower")) {
        return false;
    }
    const std::vector<void *> owners = collect_source_material_owners(material);
    if (owners.empty()) return false;
    size_t winrate_count = 0;
    for (void *instance : owners) {
        bool updated = false;
        pthread_mutex_lock(&g_font_state_lock);
        auto saved = g_original_tmp_states.find(instance);
        if (saved != g_original_tmp_states.end() &&
            (!saved->second.skill_voice || saved->second.source_material == material)) {
            MaterialVisualStyle &style = saved->second.source_material_style;
            if (property == "_FaceDilate") {
                style.face_dilate = value;
                style.has_face_dilate = true;
            } else if (property == "_OutlineWidth") {
                style.outline_width = value;
                style.has_outline_width = true;
            } else if (property == "_OutlineSoftness") {
                style.outline_softness = value;
                style.has_outline_softness = true;
            } else if (property == "_UnderlayOffsetX") {
                style.underlay_offset_x = value;
                style.has_underlay_offset_x = true;
            } else if (property == "_UnderlayOffsetY") {
                style.underlay_offset_y = value;
                style.has_underlay_offset_y = true;
            } else if (property == "_UnderlayDilate") {
                style.underlay_dilate = value;
                style.has_underlay_dilate = true;
            } else if (property == "_UnderlaySoftness") {
                style.underlay_softness = value;
                style.has_underlay_softness = true;
            } else if (property == "_GradientScale") {
                style.gradient_scale = value;
                style.has_gradient_scale = true;
            } else if (property == "_ScaleRatioA") {
                style.scale_ratio_a = value;
                style.has_scale_ratio_a = true;
            } else if (property == "_ScaleRatioB") {
                style.scale_ratio_b = value;
                style.has_scale_ratio_b = true;
            } else if (property == "_ScaleRatioC") {
                style.scale_ratio_c = value;
                style.has_scale_ratio_c = true;
            } else if (property == "_TextureWidth") {
                style.texture_width = value;
                style.has_texture_width = true;
            } else if (property == "_TextureHeight") {
                style.texture_height = value;
                style.has_texture_height = true;
            }
            updated = true;
        }
        pthread_mutex_unlock(&g_font_state_lock);
        if (updated) {
            const std::string component_name = read_unity_object_name(instance);
            const std::string parent_name = read_unity_parent_name(instance);
            if (is_battle_winrate_control(component_name, parent_name)) {
                ++winrate_count;
            }
        }
    }
    sync_material_owners_after_mutation(material, false);
    if (winrate_count > 0) {
        uint64_t mutations = g_battle_status_material_set_diagnostics.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (mutations <= 240) {
            LT_LOGI("Battle status material float mutation material=%s"
                    " property=%s value=%.4f owners=%zu",
                    read_unity_object_name(material).c_str(), property.c_str(),
                    value, winrate_count);
        }
    }
    return true;
}

void *read_tmp_font_material_field(void *instance) {
    if (instance == nullptr || !is_unity_object_alive(instance)) return nullptr;
    static const char *const kFontMatFields[] = {"m_fontMaterial"};
    return read_named_object_field(instance, kFontMatFields, 1);
}

// Temporary WinRate diagnostics. Address keys only correlate log records on
// this thread. Never dereference an address from the diagnostic history.
namespace winrate_diagnostics {
enum class Kind { Status, Binding, Vertex, Transition, Anomaly, Count };
static thread_local bool sampling = false;

bool allow(Kind kind) {
    constexpr int limits[] = {6, 18, 64, 96, 48};
    static_assert(sizeof(limits) / sizeof(*limits) == static_cast<size_t>(Kind::Count), "trace budgets");
    static thread_local int64_t second = -1;
    static thread_local int counts[static_cast<size_t>(Kind::Count)] = {};
    if (sampling || g_gchandle_free == nullptr) return false;
    const int64_t now = monotonic_time_ns() / 1000000000LL;
    if (second != now) {
        second = now;
        for (int &c : counts) c = 0;
    }
    const auto index = static_cast<size_t>(kind);
    if (counts[index] >= limits[index]) return false;
    ++counts[index];
    return true;
}

struct Sample {
    Sample() { sampling = true; }
    ~Sample() { sampling = false; }
};

std::string describe(void *mat, const ManagedObjectPin &pin) {
    if (!pin.alive()) return "-";
    float face[4] = {}, glow[4] = {}, power = 0;
    bool enabled = false;
    const bool f = read_material_has_property(mat, "_FaceColor") &&
            read_material_color_property(mat, "_FaceColor", face);
    const bool g = read_material_has_property(mat, "_GlowColor") &&
            read_material_color_property(mat, "_GlowColor", glow);
    const bool p = read_material_has_property(mat, "_GlowPower") &&
            read_material_float_property(mat, "_GlowPower", &power);
    const bool k = read_material_keyword_property(mat, "GLOW_ON", &enabled);
    char buf[224];
    snprintf(buf, sizeof(buf), "%p/F%d(%.3f,%.3f,%.3f,%.3f)/G%d:%d(%.3f,%.3f,%.3f,%.3f)/P%d:%.3f",
             mat, f, face[0], face[1], face[2], face[3], k ? int(enabled) : -1, g,
             glow[0], glow[1], glow[2], glow[3], p, power);
    return buf;
}

struct Track {
    void *tmp = nullptr;
    int64_t until = 0;
    bool changed = false;
    std::string previous, current;
};
static thread_local Track tracks[32];
static thread_local size_t next_track = 0;

Track *lookup(void *tmp, bool create = false) {
    if (!tmp || sampling || (!create && !next_track)) return nullptr;
    for (auto &t : tracks) {
        if (t.tmp != tmp) continue;
        if (t.until >= monotonic_time_ns()) return &t;
        t = {};
        break;
    }
    if (!create) return nullptr;
    auto &t = tracks[next_track++ % 32];
    t = {};
    t.tmp = tmp;
    return &t;
}

std::string gradient(void *tmp) {
    bool enabled = false;
    float v[16] = {};
    const bool known = invoke_bool_getter(g_tmp_get_enable_vertex_gradient_info, tmp, &enabled);
    const bool read = invoke_vertex_gradient_getter(g_tmp_get_text_color_gradient_info, tmp, v);
    std::string result = known ? (enabled ? "on" : "off") : "?";
    if (!read) return result + "/unread";
    for (int i = 0; i < 16; i += 4) {
        char rgba[80];
        snprintf(rgba, sizeof(rgba), "(%.2f,%.2f,%.2f,%.2f)", v[i], v[i+1], v[i+2], v[i+3]);
        result += rgba;
    }
    return result;
}

// Never call get_fontMaterial: the getter itself may allocate a new instance.
void trace(Kind kind, const char *event, void *tmp, void *incoming = nullptr,
           void *origin = nullptr) {
    if (!tmp || !allow(kind) || !is_unity_object_alive(tmp)) return;
    const auto *track = lookup(tmp);
    Sample guard;
    ManagedObjectPin tmp_pin(tmp);
    if (!tmp_pin.alive()) return;
    ManagedObjectPin incoming_pin(incoming);
    void *source = nullptr, *clone = nullptr;
    bool special = false;
    std::string label;
    pthread_mutex_lock(&g_font_state_lock);
    auto it = g_original_tmp_states.find(tmp);
    if (it != g_original_tmp_states.end()) {
        const auto &s = it->second;
        source = resolve_live_object(s.source_material_weak_handle, s.source_material);
        clone = resolve_live_object(s.translated_material_weak_handle, s.translated_material);
        special = s.preserve_special_effect;
        label = s.battle_winrate_text;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    ManagedObjectPin source_pin(source), clone_pin(clone);
    void *shared = invoke_object_getter(g_tmp_get_shared_material_info, tmp);
    ManagedObjectPin shared_pin(shared);
    void *local = read_tmp_font_material_field(tmp);
    ManagedObjectPin local_pin(local);
    float vertex[4] = {};
    const bool has_vertex = invoke_color_getter(g_tmp_get_text_color_info, tmp, vertex);
    const auto src_info = describe(source, source_pin);
    const auto clone_info = clone == source ? src_info : describe(clone, clone_pin);
    const auto shared_info = shared == clone ? clone_info :
            shared == source ? src_info : describe(shared, shared_pin);
    const auto local_info = local == shared ? shared_info :
            local == clone ? clone_info : describe(local, local_pin);
    const auto incoming_info = incoming == source ? src_info : describe(incoming, incoming_pin);
    LT_LOGI("[Battle324/WinRate] %s tmp=%p name=%.96s parent=%.96s"
            " prev=%.48s next=%.48s saved=%.48s special=%d vertex=%d(%.3f,%.3f,%.3f,%.3f)"
            " grad=%s origin=%p incoming=%s src=%s clone=%s shared=%s local=%s",
            event, tmp, read_unity_object_name(tmp).c_str(), read_unity_parent_name(tmp).c_str(),
            track ? track->previous.c_str() : "-", track ? track->current.c_str() : "-",
            label.c_str(), special, has_vertex, vertex[0], vertex[1], vertex[2], vertex[3],
            gradient(tmp).c_str(), origin, incoming_info.c_str(),
            src_info.c_str(), clone_info.c_str(), shared_info.c_str(), local_info.c_str());
}

void text(void *tmp, const std::string &value, bool bottom, bool before) {
    if (!bottom) return;
    auto *t = lookup(tmp, true);
    if (!t) return;
    t->until = monotonic_time_ns() + 180000000000LL;
    if (before) {
        trace(Kind::Binding, "before", tmp);
        return;
    }
    const std::string label = value.substr(0, 48);
    t->changed = t->current != label;
    t->previous = t->current;
    t->current = label;
    trace(t->changed ? Kind::Transition : Kind::Status,
          t->changed ? "transition" : "repeat", tmp);
}

void submission(void *tmp, const char *event) {
    if (auto *t = lookup(tmp)) {
        trace(t->changed ? Kind::Transition : Kind::Status, event, tmp);
    }
}

void bound(void *tmp, void *requested, const char *event) {
    if (lookup(tmp)) trace(Kind::Binding, event, tmp, nullptr, requested);
}

void owner(void *tmp, void *mat, bool mismatch, bool bottom) {
    if (bottom) {
        trace(mismatch ? Kind::Anomaly : Kind::Status,
              mismatch ? "owner-mismatch" : "owner-update", tmp, mat);
    }
}
} // namespace winrate_diagnostics

// Temporary passive probe. It observes the existing paths, never asks TMP
// for fontMaterial(s) or materialForRendering (these can create instances).
namespace ego_probe {
struct Effect {
    int glow = -1, under = -1;
    float face[4] = {}, halo[4] = {}, shadow[4] = {};
    float power = -1, softness = -1, dilate = -1;
    bool colored = false, black = false, luminous = false;
};

Effect inspect(void *mat, std::string &description) {
    Effect e;
    ManagedObjectPin pin(mat);
    if (!pin.alive()) return e;
    auto color = [&](const char *name, float *out) {
        return read_material_has_property(mat, name) &&
               read_material_color_property(mat, name, out);
    };
    auto scalar = [&](const char *name, float *out) {
        if (read_material_has_property(mat, name)) read_material_float_property(mat, name, out);
    };
    bool on = false;
    if (read_material_keyword_property(mat, "GLOW_ON", &on)) e.glow = on;
    if (read_material_keyword_property(mat, "UNDERLAY_ON", &on)) e.under = on;
    const bool f = color("_FaceColor", e.face);
    const bool g = color("_GlowColor", e.halo);
    const bool u = color("_UnderlayColor", e.shadow);
    scalar("_GlowPower", &e.power);
    scalar("_UnderlaySoftness", &e.softness);
    scalar("_UnderlayDilate", &e.dilate);
    const auto peak = [](float *c) { return std::max(c[0], std::max(c[1], c[2])); };
    const float min_face = std::min(e.face[0], std::min(e.face[1], e.face[2]));
    e.colored = f && e.face[3] > .01f &&
            (peak(e.face) > 1.05f || peak(e.face) - min_face > .12f);
    const bool under = u && e.under == 1 && e.shadow[3] > .01f;
    e.black = under && peak(e.shadow) < .05f;
    e.luminous = (under && peak(e.shadow) > .15f) ||
            (e.glow == 1 && g && e.halo[3] > .01f && peak(e.halo) > .05f);
    char buf[320];
    snprintf(buf, sizeof(buf),
             " F%d(%.3f,%.3f,%.3f,%.3f) G%d/%d(%.3f,%.3f,%.3f,%.3f)p%.3f"
             " U%d/%d(%.3f,%.3f,%.3f,%.3f)s%.3fd%.3f",
             f, e.face[0], e.face[1], e.face[2], e.face[3],
             e.glow, g, e.halo[0], e.halo[1], e.halo[2], e.halo[3], e.power,
             e.under, u, e.shadow[0], e.shadow[1], e.shadow[2], e.shadow[3],
             e.softness, e.dilate);
    description += buf;
    return e;
}

// Graphic already keeps the renderer in a field. GetMaterial(0) only reads
// the last submitted canvas slot. During SetText this can still be the old line.
void *canvas_slot(void *tmp) {
    static const char *const names[] = {"m_CanvasRenderer"};
    void *renderer = read_named_object_field(tmp, names, 1);
    ManagedObjectPin pin(renderer);
    if (!pin.alive() || !g_runtime_invoke) return nullptr;
    int32_t count = 0;
    if (!invoke_int_getter(find_inherited_runtime_method(renderer, "get_materialCount", 0),
                           renderer, &count) || count <= 0) return nullptr;
    const void *get = find_inherited_runtime_method(renderer, "GetMaterial", 1);
    if (!get) return nullptr;
    int32_t index = 0;
    void *args[] = {&index};
    void *exception = nullptr;
    void *mat = g_runtime_invoke(get, renderer, args, &exception);
    return exception ? nullptr : mat;
}

struct Track {
    void *tmp = nullptr; // identity only, never used to fetch a managed object
    uint32_t line = 0;
    int64_t until = 0, due = 0, last = 0, started = 0;
    int probes = 0;
    bool was_special = false, was_luminous = false;
    const char *route = "-";
};
static thread_local Track tracks[4];
static thread_local bool busy = false;
static thread_local int64_t next_poll = 0;

Track *lookup(void *tmp) {
    if (!tmp || busy) return nullptr;
    for (auto &t : tracks) {
        if (t.tmp == tmp && t.until > monotonic_time_ns()) return &t;
    }
    return nullptr;
}

// Flags describe candidates, not proof of a visible failure. A game-authored
// change can also legitimately disable an effect.
constexpr unsigned flags(bool previous_special, bool special, bool ordinary,
                         bool luminous, bool black, bool glow_lost, bool mismatch) {
    return (previous_special && !special ? 1u : 0u) |
           (ordinary ? 2u : 0u) | (luminous && black ? 4u : 0u) |
           (glow_lost ? 8u : 0u) | (mismatch ? 16u : 0u);
}

void sample(Track &t, void *tmp, const char *event, bool settled = false,
            bool delayed = false, void *request = nullptr) {
    if (busy || !tmp) return;
    const int64_t now = monotonic_time_ns();
    static thread_local int64_t window = 0;
    static thread_local unsigned samples = 0;
    if (now - window >= 1000000000LL) { window = now; samples = 0; }
    if (samples >= 20 || (!settled && now - t.last < 20000000LL &&
                          strcmp(event, "restored") != 0)) return;
    ++samples;
    t.last = now;
    busy = true;
    void *src = nullptr, *clone = nullptr;
    bool state = false, special = false, registered = false, cached = false;
    // Do not use the normal lookups here: those helpers can evict stale entries.
    pthread_mutex_lock(&g_font_state_lock);
    auto it = g_original_tmp_states.find(tmp);
    if (it != g_original_tmp_states.end() &&
        resolve_live_object(it->second.instance_weak_handle, tmp)) {
        const auto &s = it->second;
        state = true;
        special = s.preserve_special_effect;
        src = resolve_live_object(s.source_material_weak_handle, s.source_material);
        clone = resolve_live_object(s.translated_material_weak_handle, s.translated_material);
    }
    pthread_mutex_unlock(&g_font_state_lock);
    ManagedObjectPin src_pin(src), clone_pin(clone);
    pthread_mutex_lock(&g_special_material_lock);
    auto dialog = g_battle_effect_dialog_tmps.find(tmp);
    registered = dialog != g_battle_effect_dialog_tmps.end() &&
            resolve_live_object(dialog->second, tmp) != nullptr;
    auto pair = g_special_material_clones.find(src);
    cached = clone && pair != g_special_material_clones.end() && pair->second.clone == clone;
    pthread_mutex_unlock(&g_special_material_lock);
    void *shared = invoke_object_getter(g_tmp_get_shared_material_info, tmp);
    ManagedObjectPin shared_pin(shared);
    void *local = read_tmp_font_material_field(tmp);
    ManagedObjectPin local_pin(local);
    void *canvas = canvas_slot(tmp);
    ManagedObjectPin canvas_pin(canvas);
    void *materials[] = {src, clone, shared, local, canvas};
    const char *roles[] = {"src", "clone", "shared", "local", "canvas"};
    Effect effects[5];
    std::string detail;
    for (int i = 0; i < 5; ++i) {
        char tag[48];
        snprintf(tag, sizeof(tag), " %s=%p", roles[i], materials[i]);
        detail += tag;
        if (!materials[i]) continue;
        int j = 0;
        while (j < i && materials[j] != materials[i]) ++j;
        effects[i] = j == i ? inspect(materials[i], detail) : effects[j];
    }
    const auto &source = effects[0];
    const auto &bound = effects[delayed && canvas ? 4 : shared ? 2 : 3];
    const bool ordinary = strcmp(t.route, "ordinary") == 0 || strcmp(t.route, "base") == 0;
    const unsigned alert = !settled || !t.line ? 0 : flags(
            t.was_special, special, ordinary && !special,
            source.luminous || t.was_luminous, bound.black,
            source.glow == 1 && bound.glow == 0,
            (special && clone && shared && clone != shared) ||
            (source.colored && bound.black && !special) ||
            (delayed && canvas && effects[2].luminous && bound.black));
    if (settled && t.line) {
        t.was_special = special;
        t.was_luminous = bound.luminous || source.luminous;
    }
    float vertex[4] = {};
    bool v = invoke_color_getter(g_tmp_get_text_color_info, tmp, vertex);
    timespec wall = {};
    clock_gettime(CLOCK_REALTIME, &wall);
    char head[416];
    snprintf(head, sizeof(head),
             "%lld.%03ld pid=%d [Ego337] %s tmp=%p line=%08x dt=%lld state=%d reg=%d"
             " special=%d route=%s cached=%d request=%p alert=%u V%d(%.2f,%.2f,%.2f,%.2f)",
             static_cast<long long>(wall.tv_sec), wall.tv_nsec / 1000000L, getpid(),
             event, tmp, t.line, static_cast<long long>((now - t.started) / 1000000LL),
             state, registered, special, t.route, cached, request, alert,
             v, vertex[0], vertex[1], vertex[2], vertex[3]);
    if (alert || delayed || (settled && t.line)) LT_LOGI("%s%s", head, detail.c_str());
    limbus_trace::persist(limbus_trace::ego, std::string(head) + detail + "\n");
    busy = false;
}

void begin(void *tmp, const std::string &text) {
    if (busy) return;
    const int64_t now = monotonic_time_ns();
    Track *t = lookup(tmp);
    if (!t) {
        t = &tracks[0];
        for (auto &item : tracks) if (item.until < t->until) t = &item;
        *t = Track{};
        t->tmp = tmp;
    } else if (t->line && now - t->started > 80000000LL) {
        sample(*t, tmp, "before-change", true, true);
    }
    // Correlate lines without writing dialogue or a free-form string to disk.
    uint32_t key = 2166136261u;
    for (unsigned char ch : text) key = (key ^ ch) * 16777619u;
    t->line = text.empty() ? 0 : (key ? key : 1);
    t->started = now;
    t->until = now + 20000000000LL;
    t->last = 0;
    t->due = 0;
    t->route = "-";
    sample(*t, tmp, t->line ? "input" : "clear");
}

void route(void *tmp, const char *path) {
    if (auto *t = lookup(tmp)) {
        if (strcmp(t->route, path) != 0) t->last = 0;
        t->route = path;
        sample(*t, tmp, path);
    }
}

void binding(void *tmp, const char *event, void *request = nullptr) {
    if (auto *t = lookup(tmp)) sample(*t, tmp, event, false, false, request);
}

void submitted(void *tmp) {
    auto *t = lookup(tmp);
    if (!t) return;
    sample(*t, tmp, "submitted", true);
    if (!t->line) return;
    t->probes = 0;
    t->due = monotonic_time_ns() + 100000000LL;
    if (!next_poll || next_poll > t->due) next_poll = t->due;
}

// Piggyback on subsequent TMP callbacks on the same thread. No timers call
// Unity and no extra frame or mesh update is requested.
void poll() {
    if (busy || !next_poll) return;
    const auto now = monotonic_time_ns();
    if (now < next_poll) return;
    next_poll = 0;
    for (auto &t : tracks) {
        if (!t.due || now >= t.until) continue;
        if (now >= t.due) {
            t.due = 0;
            pthread_mutex_lock(&g_font_state_lock);
            auto it = g_original_tmp_states.find(t.tmp);
            void *live = it == g_original_tmp_states.end() ? nullptr :
                    resolve_live_object(it->second.instance_weak_handle, t.tmp);
            pthread_mutex_unlock(&g_font_state_lock);
            ManagedObjectPin pin(live);
            if (!pin.alive() || read_unity_object_name(live) != "SkillViewText" ||
                read_unity_parent_name(live) != "[Image]Shadow") continue;
            sample(t, live, "later", true, true);
            if (++t.probes < 4) t.due = now + (t.probes == 1 ? 400000000LL : 1500000000LL);
        }
        if (t.due && (!next_poll || t.due < next_poll)) next_poll = t.due;
    }
}
} // namespace ego_probe

// Read-only acquisition and uptie probes. All Unity inspection stays on the
// thread of the existing UI callbacks. No hooks into video or PlayableGraph.
namespace extract366 {
struct Track {
    void *key = nullptr;
    uintptr_t weak = 0;
    std::string id;
    int64_t start = 0, due = 0, last_change = 0, last_input = 0;
    std::string last_later;
    bool uptie_source_logged = false;
    unsigned step = 0;
    uint32_t serial = 0;
    bool empty = false;
};
static thread_local Track slots[4];
static thread_local ClearHistory clears;
static thread_local Budget events, samples;
static thread_local uint32_t sequence = 0;
static thread_local bool busy = false;
static thread_local int64_t next_poll = 0;
struct Guard {
    Guard() { busy = true; }
    ~Guard() { busy = false; }
};

void drop(Track &t) {
    release_object_handle(t.weak);
    t = Track{};
}

Track *find(void *tmp, int64_t now) {
    if (!tmp || busy) return nullptr;
    for (auto &t : slots) {
        if (t.key != tmp) continue;
        if (now - t.start < 30000 * ms && resolve_live_object(t.weak, tmp)) return &t;
        drop(t);
    }
    return nullptr;
}

std::string safe_name(void *obj) {
    if (!obj || !is_unity_object_alive(obj)) return "-";
    auto name = read_unity_object_name(obj).substr(0, 80);
    for (char &c : name) if (static_cast<unsigned char>(c) < 32) c = '_';
    return name;
}

// Record the bound face rather than re-inspecting every shader property and
// the global material registry on each delayed sample. Never create a local
// material through TMP's lazy getter here.
void details(std::string &out, void *tmp, void *requested) {
    void *shared = invoke_object_getter(g_tmp_get_shared_material_info, tmp);
    ManagedObjectPin shared_pin(shared);
    void *local = read_tmp_font_material_field(tmp);
    char buf[96];
    snprintf(buf, sizeof(buf), " shared=%p local=%p", shared, local);
    out += buf;
    if (requested) {
        snprintf(buf, sizeof(buf), " request=%p", requested);
        out += buf;
    }
    auto face = [&](const char *key, void *mat) {
        float rgba[4] = {};
        if (!read_material_has_property(mat, "_FaceColor") ||
            !read_material_color_property(mat, "_FaceColor", rgba)) return;
        snprintf(buf, sizeof(buf), " %s=(%.3f,%.3f,%.3f,%.3f)", key,
                 rgba[0], rgba[1], rgba[2], rgba[3]);
        out += buf;
    };
    if (shared_pin.alive()) face("sharedFace", shared);
    if (local && local != shared) {
        ManagedObjectPin local_pin(local);
        if (local_pin.alive()) face("localFace", local);
    }
}

// The bound face is already in details(). Keep just one source summary to
// diagnose a different mobile preset or a protected effect without mutating it.
void uptie_details(std::string &out, Track &t, void *tmp, const char *event, bool active) {
    if (t.uptie_source_logged || t.empty || !is_uptie(t.id)) return;
    if (strcmp(event, "final") && strcmp(event, "array-final") &&
        !(active && !strcmp(event, "later"))) return;

    void *source = nullptr;
    int special = -1;
    pthread_mutex_lock(&g_font_state_lock);
    auto it = g_original_tmp_states.find(tmp);
    if (it != g_original_tmp_states.end() &&
        resolve_live_object(it->second.instance_weak_handle, tmp)) {
        const auto &state = it->second;
        source = resolve_live_object(state.source_material_weak_handle, state.source_material);
        special = int(state.preserve_special_effect);
    }
    pthread_mutex_unlock(&g_font_state_lock);
    ManagedObjectPin source_pin(source);
    if (!source_pin.alive()) return;
    t.uptie_source_logged = true;
    float face[4] = {};
    const bool read = read_material_has_property(source, "_FaceColor") &&
                      read_material_color_property(source, "_FaceColor", face);
    char tag[160];
    snprintf(tag, sizeof(tag), " uptie special=%d glow=%d srcFace%d=(%.3f,%.3f,%.3f,%.3f) src=",
             special, int(has_effective_glow_on_material(source)), int(read),
             face[0], face[1], face[2], face[3]);
    out += tag;
    out += safe_name(source);
}

void *field(void *obj, const char *key) {
    return read_named_object_field(obj, &key, 1);
}

void sample(Track &t, void *tmp, const char *event, bool full, void *requested = nullptr) {
    const auto now = monotonic_time_ns();
    if (busy || !tmp || !samples.take(now, 20)) return;
    Guard guard;
    ManagedObjectPin tmp_pin(tmp);
    if (!tmp_pin.alive()) return;
    // Raw fields avoid lazy TMP getters that can create a mesh or material.
    int max_visible = -1, first = -1, chars = -1, vertices = -1, stored = -1;
    read_named_scalar_field(tmp, "m_maxVisibleCharacters", &max_visible, sizeof(max_visible));
    read_named_scalar_field(tmp, "m_firstVisibleCharacter", &first, sizeof(first));
    read_named_scalar_field(tmp, "m_characterCount", &chars, sizeof(chars));
    void *text = field(tmp, "m_text");
    if (text && g_object_get_class && g_class_get_name && g_string_length) {
        auto cls = g_object_get_class(text);
        const char *type = cls ? g_class_get_name(cls) : nullptr;
        if (type && !strcmp(type, "String")) stored = g_string_length(text);
    }
    void *mesh = field(tmp, "m_mesh");
    ManagedObjectPin mesh_pin(mesh);
    if (mesh_pin.alive()) invoke_int_getter(
            find_inherited_runtime_method(mesh, "get_vertexCount", 0), mesh, &vertices);
    float alpha = -1.f, inherited = -1.f, color[4] = {}, tint[4] = {};
    invoke_float_getter(g_tmp_get_alpha_info, tmp, &alpha);
    const bool vertex = invoke_color_getter(g_tmp_get_text_color_info, tmp, color);
    bool enabled = false, cull = false;
    const bool enabled_known = invoke_bool_getter(
            find_inherited_runtime_method(tmp, "get_isActiveAndEnabled", 0), tmp, &enabled);
    void *renderer = field(tmp, "m_CanvasRenderer");
    ManagedObjectPin renderer_pin(renderer);
    bool has_tint = false, has_cull = false;
    if (renderer_pin.alive()) {
        has_tint = invoke_color_getter(find_inherited_runtime_method(renderer, "GetColor", 0),
                                       renderer, tint);
        has_cull = invoke_bool_getter(find_inherited_runtime_method(renderer, "get_cull", 0),
                                      renderer, &cull);
        invoke_float_getter(find_inherited_runtime_method(renderer, "GetInheritedAlpha", 0),
                            renderer, &inherited);
    }
    char record[384];
    snprintf(record, sizeof(record),
             " stored=%d chars=%d first=%d max=%d vertices=%d"
             " active=%d alpha=%.3f V%d(%.3f,%.3f,%.3f,%.3f) inherited=%.3f"
             " cull=%d tint%d(%.3f,%.3f,%.3f,%.3f)",
             stored, chars, first, max_visible, vertices, enabled_known ? int(enabled) : -1,
             alpha, int(vertex), color[0], color[1], color[2], color[3], inherited,
             has_cull ? int(cull) : -1, int(has_tint), tint[0], tint[1], tint[2], tint[3]);
    std::string message(record);
    if (full) details(message, tmp, requested);
    if (!strcmp(event, "later")) {
        if (message == t.last_later) return;
        t.last_later = message;
    } else {
        t.last_later.clear();
    }
    if (full) uptie_details(message, t, tmp, event, enabled_known && enabled);
    snprintf(record, sizeof(record), "%s id=%s seq=%u tmp=%p dt=%lld",
             event, t.id.c_str(), t.serial, tmp, static_cast<long long>((now - t.start) / ms));
    emit(std::string(record) + message);
}

void arm(Track &t, int64_t when) {
    t.due = when;
    if (!next_poll || when < next_poll) next_poll = when;
}

void poll() {
    if (busy || !next_poll) return;
    const auto now = monotonic_time_ns();
    if (now < next_poll) return;
    next_poll = 0;
    for (auto &t : slots) {
        if (!t.key) continue;
        if (now - t.start >= 30000 * ms || !t.weak) { drop(t); continue; }
        if (now >= t.due) {
            void *live = resolve_live_object(t.weak, t.key);
            if (!live) { drop(t); continue; }
            sample(t, live, "later", true);
            ++t.step;
            t.due = now + (t.step < 4 ? 210 : t.step < 8 ? 500 : 1800) * ms;
        }
        arm(t, t.due);
    }
}

void change(void *tmp, const char *event, void *request = nullptr) {
    if (busy || !next_poll) return;
    const auto now = monotonic_time_ns();
    auto *t = find(tmp, now);
    if (t && now - t->last_change >= 100 * ms) {
        t->last_change = now;
        sample(*t, tmp, event, true, request);
    }
}

// One stack-local probe per setter, including nested submissions. A clear can
// remove the ordinary font owner, so delayed reads use a separate weak handle.
struct Submission {
    void *tmp;
    const char *api;
    Track *track = nullptr;
    uint32_t serial = 0;
    int size = -1;
    bool reporting = false;
    Submission(void *obj, const char *path) : tmp(obj), api(path) {}
    bool current() const {
        return !busy && reporting && track && track->serial == serial && track->key == tmp;
    }
    void note(const char *kind, int length) {
        if (!current()) return;
        const int64_t now = monotonic_time_ns();
        char data[320];
        snprintf(data, sizeof(data),
                 "%s id=%s seq=%u tmp=%p api=%s dt=%lld input=%d bytes=%d prevClearHintMs=%lld",
                 kind, track->id.c_str(), serial, tmp, api,
                 static_cast<long long>((now - track->start) / ms), size, length,
                 static_cast<long long>(clears.age_ms(tmp, now)));
        emit(data);
    }
    void start(const std::string &text, bool result = false) {
        if (!tmp || busy) return;
        if (!result) size = static_cast<int>(text.size());
        const auto id = catalog.match(text);
        if (id.empty() && !next_poll && !text.empty()) return;
        const int64_t now = monotonic_time_ns();
        if (!result && text.empty()) clears.remember(tmp, now);
        Track *t = find(tmp, now);
        if (!t && id.empty()) return;
        const bool fresh = !id.empty() && (!t || t->id != id);
        if (fresh) {
            if (!t) {
                t = &slots[0];
                for (auto &s : slots) if (!s.key || s.start < t->start) t = &s;
            }
            drop(*t);
            t->key = tmp;
            if (g_gchandle_free && g_gchandle_get_target)
                t->weak = create_weak_object_handle(tmp);
            t->start = now;
            t->id = id;
            t->serial = ++sequence;
            arm(*t, now + 90 * ms);
        }
        track = t;
        serial = t->serial;
        const bool changed = t->empty != text.empty();
        t->empty = text.empty();
        if (!fresh && !changed && now - t->last_input < 125 * ms) return;
        t->last_input = now;
        reporting = events.take(now, 12);
        if (!reporting) return;
        note(text.empty() ? "clear" : fresh ? (result ? "translated-match" : "input") :
             id.empty() ? "other-input" : "rewrite", static_cast<int>(text.size()));
        if (fresh) {
            Guard guard;
            std::string path = safe_name(tmp);
            for (auto name : read_unity_ancestor_names(tmp, is_uptie(id) ? 8 : 5)) {
                for (char &c : name) if (static_cast<unsigned char>(c) < 32) c = '_';
                path += "/" + name.substr(0, 72);
            }
            char data[148];
            snprintf(data, sizeof(data), "control seq=%u weak=%d keys=%zu path=",
                     serial, t->weak != 0, catalog.exact.size());
            emit(std::string(data) + path);
        }
        sample(*t, tmp, "before", fresh || changed);
    }
    void translated(const std::string &text) {
        if (!track) start(text, true);
        note("prepared", static_cast<int>(text.size()));
    }
    void snapshot(const char *stage, bool full = false) {
        if (current()) sample(*track, tmp, stage, full);
    }
};

// If an extraction uses another text component, record the renderer without
// ever querying TMP-only fields on it.
void alternate(void *obj, const char *renderer, void *in, void *out) {
    if (!obj || busy) return;
    const auto dst = read_managed_string_value(out);
    auto id = catalog.match(dst);
    if (id.empty() && in != out) id = catalog.match(read_managed_string_value(in));
    if (id.empty() || !events.take(monotonic_time_ns(), 12)) return;
    Guard guard;
    emit(std::string("alternate id=") + id + " api=" + renderer + " name=" + safe_name(obj) +
         " bytes=" + std::to_string(dst.size()));
}
} // namespace extract366

TmpComponentState capture_tmp_component_state(
        void *instance, void *font, size_t source_visible_codepoints, bool skill_voice = false) {
    TmpComponentState candidate;
    candidate.skill_voice = skill_voice;
    candidate.instance_weak_handle = create_weak_object_handle(instance);
    candidate.font = font;
    candidate.font_weak_handle = create_weak_object_handle(font);
    candidate.font_name = read_unity_object_name(font);
    candidate.shared_material = invoke_object_getter(g_tmp_get_shared_material_info, instance);
    candidate.shared_material_weak_handle =
            create_weak_object_handle(candidate.shared_material);
    void *raw_font_mat = read_tmp_font_material_field(instance);
    if (raw_font_mat == nullptr && candidate.shared_material == nullptr) {
        raw_font_mat = invoke_object_getter(g_tmp_get_font_material_info, instance);
    }
    candidate.source_material = candidate.shared_material != nullptr ?
            candidate.shared_material : raw_font_mat;
    // 动态对话框（受 OutterGradiantEffectController / TextMeshProMaterialSetter 管理）
    // 由 setter 写入 _fontMaterialInstance / sharedMaterial，m_fontMaterial 字段可能仍残
    // 留上句旧实例，因此仅对非动态对话框允许特殊 m_fontMaterial 覆盖 sharedMaterial。
    if (candidate.source_material != nullptr && raw_font_mat != nullptr &&
        raw_font_mat != candidate.source_material &&
        !skill_voice && !is_battle_dialog_tmp(instance) &&
        !is_special_effect_tmp_material(candidate.source_material) &&
        is_special_effect_tmp_material(raw_font_mat)) {
        candidate.source_material = raw_font_mat;
    }
    candidate.source_material_weak_handle =
            create_weak_object_handle(candidate.source_material);
    candidate.preserve_special_effect =
            is_special_effect_tmp_material(candidate.source_material) ||
            should_preserve_dynamic_dialog_material(
                    instance, candidate.source_material, &candidate);
    candidate.source_material_style = read_material_visual_style(candidate.source_material);
    candidate.source_visible_codepoints = source_visible_codepoints;
    candidate.has_line_spacing = invoke_float_getter(
            g_tmp_get_line_spacing_info, instance, &candidate.line_spacing);
    candidate.has_font_size = invoke_float_getter(
            g_tmp_get_font_size_info, instance, &candidate.font_size);
    candidate.has_font_size_min = invoke_float_getter(
            g_tmp_get_font_size_min_info, instance, &candidate.font_size_min);
    candidate.has_font_size_max = invoke_float_getter(
            g_tmp_get_font_size_max_info, instance, &candidate.font_size_max);
    candidate.has_auto_sizing = invoke_bool_getter(
            g_tmp_get_auto_sizing_info, instance, &candidate.auto_sizing);
    if (candidate.has_font_size) {
        candidate.font_size = limbus_text_layout::configured_font_size(
                candidate.font_size, candidate.has_auto_sizing && candidate.auto_sizing,
                candidate.has_font_size_max, candidate.font_size_max);
    }
    candidate.has_word_wrapping = invoke_bool_getter(
            g_tmp_get_word_wrapping_info, instance, &candidate.word_wrapping);
    candidate.has_overflow_mode = invoke_int_getter(
            g_tmp_get_overflow_mode_info, instance, &candidate.overflow_mode);
    candidate.has_font_style = invoke_int_getter(
            g_tmp_get_font_style_info, instance, &candidate.font_style);
    candidate.has_text_color = invoke_color_getter(
            g_tmp_get_text_color_info, instance, candidate.text_color);
    candidate.has_text_color_gradient = invoke_vertex_gradient_getter(
            g_tmp_get_text_color_gradient_info, instance,
            candidate.text_color_gradient);
    candidate.has_enable_vertex_gradient = invoke_bool_getter(
            g_tmp_get_enable_vertex_gradient_info, instance,
            &candidate.enable_vertex_gradient);
    pthread_mutex_lock(&g_font_state_lock);
    prune_dead_tmp_component_states_locked();
    auto existing = g_original_tmp_states.find(instance);
    if (existing != g_original_tmp_states.end()) {
        unregister_source_material_owner_locked(existing->second);
        release_object_handle(existing->second.instance_weak_handle);
        release_object_handle(existing->second.font_weak_handle);
        release_object_handle(existing->second.shared_material_weak_handle);
        release_object_handle(existing->second.source_material_weak_handle);
        release_object_handle(existing->second.translated_material_weak_handle);
        release_object_handle(existing->second.translated_material_font_weak_handle);
        g_original_tmp_states.erase(existing);
    }
    candidate.owner_generation = ++g_next_owner_generation;
    auto inserted = g_original_tmp_states.emplace(instance, candidate);
    TmpComponentState state = inserted.first->second;
    register_source_material_owner_locked(state.source_material, instance, state);
    if (state.shared_material != state.source_material) {
        register_source_material_owner_locked(state.shared_material, instance, state);
    }
    pthread_mutex_unlock(&g_font_state_lock);
    return state;
}

void refresh_tmp_visual_colors(void *instance) {
    if (instance == nullptr) return;
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float gradient[16] = {
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool gradient_enabled = false;
    const bool has_color = invoke_color_getter(
            g_tmp_get_text_color_info, instance, color);
    const bool has_gradient = invoke_vertex_gradient_getter(
            g_tmp_get_text_color_gradient_info, instance, gradient);
    const bool has_gradient_enabled = invoke_bool_getter(
            g_tmp_get_enable_vertex_gradient_info, instance, &gradient_enabled);
    if (!has_color && !has_gradient && !has_gradient_enabled) return;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        if (has_color) {
            std::copy(color, color + 4, saved->second.text_color);
            saved->second.has_text_color = true;
        }
        if (has_gradient) {
            std::copy(gradient, gradient + 16,
                      saved->second.text_color_gradient);
            saved->second.has_text_color_gradient = true;
        }
        if (has_gradient_enabled) {
            saved->second.enable_vertex_gradient = gradient_enabled;
            saved->second.has_enable_vertex_gradient = true;
        }
    }
    pthread_mutex_unlock(&g_font_state_lock);
}

void restore_tmp_visual_colors(
        void *instance, const TmpComponentState &state) {
    if (instance == nullptr) return;
    if (state.has_text_color) {
        invoke_color_setter(
                g_tmp_set_text_color_info, instance, state.text_color);
    }
    if (state.has_text_color_gradient) {
        invoke_vertex_gradient_setter(
                g_tmp_set_text_color_gradient_info, instance,
                state.text_color_gradient);
    }
    if (state.has_enable_vertex_gradient) {
        invoke_bool_setter(
                g_tmp_set_enable_vertex_gradient_info, instance,
                state.enable_vertex_gradient);
    }
}

bool refresh_tmp_source_material_style(
        void *instance, TmpComponentState *state) {
    if (instance == nullptr || state == nullptr) return false;
    void *source_material = resolve_live_object(
            state->source_material_weak_handle, state->source_material);
    if (source_material == nullptr) return false;
    const MaterialVisualStyle current =
            read_material_visual_style(source_material);
    state->source_material_style = current;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        saved->second.source_material_style = current;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    return true;
}

void log_battle_status_style_snapshot(
        void *instance, const TmpComponentState &state,
        const std::string &source, const std::string &result,
        const std::string &component_name, const std::string &parent_name) {
    uint64_t diagnostics =
            g_battle_status_style_diagnostics.fetch_add(
                    1, std::memory_order_relaxed) + 1;
    if (diagnostics > 160) return;
    const MaterialVisualStyle &style = state.source_material_style;
    std::string material_name = read_unity_object_name(state.source_material);
    LT_LOGI("Battle status style instance=%p name=%s parent=%s source=%s result=%s"
            " font=%s color=%d(%.3f,%.3f,%.3f,%.3f)"
            " gradient=%d/%d material=%s"
            " face=(%.3f,%.3f,%.3f,%.3f) outline=(%.3f,%.3f,%.3f,%.3f)"
            " sdf=(%.3f,%.3f,%.3f;%.3f,%.3f,%.3f,%.3f)"
            " underlay=(%.3f,%.3f,%.3f,%.3f)",
            instance, component_name.c_str(), parent_name.c_str(),
            source.c_str(), result.c_str(), state.font_name.c_str(),
            state.has_text_color ? 1 : 0,
            state.text_color[0], state.text_color[1],
            state.text_color[2], state.text_color[3],
            state.has_text_color_gradient ? 1 : 0,
            state.has_enable_vertex_gradient ?
                    (state.enable_vertex_gradient ? 1 : 0) : -1,
            material_name.c_str(),
            style.face_color[0], style.face_color[1],
            style.face_color[2], style.face_color[3],
            style.outline_color[0], style.outline_color[1],
            style.outline_color[2], style.outline_color[3],
            style.face_dilate, style.outline_width, style.outline_softness,
            style.gradient_scale, style.scale_ratio_a,
            style.scale_ratio_b, style.scale_ratio_c,
            style.underlay_color[0], style.underlay_color[1],
            style.underlay_color[2], style.underlay_color[3]);
}

bool is_mirror_dungeon_gift_or_shop_name(const std::string &component_name,
                                         const std::string &parent_name) {
    if (component_name == "tmp_egogiftName") return true;
    if (parent_name.find("DungeonShop_ProductItem") != std::string::npos &&
        (component_name == "[Text]Name" || component_name == "Name")) {
        return true;
    }
    if (parent_name.find("EgoGift") != std::string::npos &&
        (component_name == "[Text]Name" || component_name == "Name")) {
        return true;
    }
    return false;
}

bool should_preserve_source_material_color(
        void *instance, const TmpComponentState &state,
        const std::string &component_name, const std::string &parent_name) {
    const MaterialVisualStyle &style = state.source_material_style;
    if (!style.has_face_color || style.face_color[3] <= 0.001f) return false;
    const float max_rgb = std::max(
            style.face_color[0],
            std::max(style.face_color[1], style.face_color[2]));
    if (max_rgb <= 0.01f) return false;
    const bool non_white =
            std::abs(style.face_color[0] - 1.0f) > 0.02f ||
            std::abs(style.face_color[1] - 1.0f) > 0.02f ||
            std::abs(style.face_color[2] - 1.0f) > 0.02f ||
            max_rgb > 1.01f;
    if (!non_white) return false;

    if (!is_unity_object_alive(instance)) return false;
    if (is_mirror_dungeon_reward_control(component_name, parent_name)) {
        return false;
    }
    uint64_t count = g_preserved_source_color_count.fetch_add(
            1, std::memory_order_relaxed) + 1;
    if (count <= 40 || count % 100 == 0) {
        LT_LOGI("TMP preserved source material color count=%llu instance=%p name=%s parent=%s"
                " face=(%.3f,%.3f,%.3f,%.3f)",
                static_cast<unsigned long long>(count), instance,
                component_name.c_str(), parent_name.c_str(),
                style.face_color[0], style.face_color[1],
                style.face_color[2], style.face_color[3]);
    }
    return true;
}

bool is_battle_skill_banner_control(const std::string &component_name,
                                    const std::string &parent_name) {
    if ((component_name == "SkillNameText" && parent_name == "SkillNameField") ||
        (component_name == "Name" && parent_name == "NameField")) {
        return true;
    }
    // 部分人格被动触发视觉特效（如小指良秀在父辈阵亡后）会隐藏原 SkillNameText，
    // 并在其下方挂载 _CustomTextByUnitInformationVisualEffects 子控件渲染技能标题。
    return component_name.find("CustomTextByUnitInformationVisualEffects") != std::string::npos &&
           (parent_name == "SkillNameText" || parent_name == "Name");
}

// A detail label keeps the panel's Bold font and layout. Do not classify
// it as a floating banner, which would enable Regular and title wrapping.
bool is_skill_detail_title_control(const std::string &component_name,
                                   const std::string &parent_name) {
    return component_name == "[Tmpro]SkillName" && parent_name == "[Script]SkillNameRect";
}

// 同形技能名不产生翻译记录。仅在本次标题排版时选用中文字体，
// 避免将短词登记为全局译文或因日文字体恰好有字形而丢失托底。
bool needs_identity_skill_title_style(
        const std::string &source, const std::string &display_text,
        bool skill_title_control, bool winrate, bool special, bool has_kana) {
    if (!skill_title_control || winrate || special || has_kana ||
        source.empty() || source != display_text) return false;
    const std::string visible = strip_tmp_tags_for_glyph_preload(display_text);
    size_t offset = 0;
    uint32_t cp = 0;
    while (decode_next_utf8_codepoint(visible, &offset, &cp)) {
        if ((cp >= 0x3400 && cp <= 0x4dbf) || (cp >= 0x4e00 && cp <= 0x9fff) ||
            (cp >= 0xf900 && cp <= 0xfaff)) return true;
    }
    return false;
}

bool is_loading_screen_hint_title(const std::string &display_text) {
    return display_text == "战斗小贴士";
}

LoadingHintStyle capture_loading_hint_style(void *instance, bool active) {
    LoadingHintStyle hint;
    hint.active = active;
    hint.has_spacing = active && g_tmp_set_character_spacing_info != nullptr &&
            invoke_float_getter(g_tmp_get_character_spacing_info, instance, &hint.original_spacing) &&
            std::isfinite(hint.original_spacing);
    return hint;
}

// A TMP object can be reused without switching fonts. Undo only our own
// adjustment, leaving any subsequent game-authored spacing change intact.
void restore_loading_hint_spacing(void *instance, const LoadingHintStyle &hint) {
    float current = 0.0f;
    if (hint.has_spacing &&
        invoke_float_getter(g_tmp_get_character_spacing_info, instance, &current) &&
        current == hint.original_spacing + limbus_text_layout::kLoadingHintExtraSpacing) {
        invoke_float_setter(g_tmp_set_character_spacing_info, instance, hint.original_spacing);
    }
}

bool is_battle_winrate_text_value(const std::string &display_text) {
    static const char *const values[] = {
            // Chinese runtime values.
            "绝对优势", "优势", "均势", "劣势", "绝对劣势", "支援", "不可选中",
            // Japanese source values observed in normal battles. The source
            // values must be recognised before translation as well as after it.
            "絶対有利", "非常に有利", "有利", "均等", "不利", "非常に不利",
            "絶対不利", "サポート", "選択不可", "不可選択",
            "一方攻撃", "双方攻撃", "相殺", "守備", "攻撃", "防御",
            "強化反撃", "反撃"
    };
    return std::any_of(std::begin(values), std::end(values),
                       [&](const char *value) { return display_text == value; });
}

bool is_battle_winrate_control(const std::string &component_name,
                               const std::string &parent_name,
                               const std::string &display_text) {
    if (is_top_battle_state_control(component_name, parent_name) ||
        is_bottom_battle_status_control(component_name, parent_name)) {
        return true;
    }
    return !display_text.empty() && is_battle_winrate_text_value(display_text);
}

bool is_top_battle_state_control(
        const std::string &component_name, const std::string &parent_name) {
    return component_name.find("WinState") != std::string::npos ||
           parent_name.find("WinState") != std::string::npos;
}

bool is_bottom_battle_status_control(
        const std::string &component_name, const std::string &parent_name) {
    return component_name.find("WinRate") != std::string::npos ||
           parent_name.find("WinRate") != std::string::npos;
}

bool is_general_ui_cjk_font(const std::string &raw_font_name) {
    std::string font_name = raw_font_name;
    std::transform(font_name.begin(), font_name.end(), font_name.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    return font_name.find("scdream") != std::string::npos ||
           font_name.find("higashiome") != std::string::npos ||
           font_name.find("addressable") != std::string::npos;
}

bool uses_bold_source_font(const TmpComponentState &state, const std::string &component_name,
                           const std::string &parent_name) {
    if (state.identity_detail_title) return true;
    // Battle win-rate/operation badges are short and need the same medium-bold
    // visual weight as the Japanese source. The synthetic FontStyles.Bold flag
    // is still stripped; using the actual Bold face without that second
    // synthetic weight avoids both the previous thin appearance and hard strokes.
    if (state.use_battle_winrate_bold ||
        is_battle_winrate_control(component_name, parent_name)) {
        return true;
    }
    // Mirror dungeon reward controls (e.g. "探索结束奖励", "每周加成") are general
    // UI elements and must use the primary Sarasa Bold asset, even if their
    // component name happens to be "TilteText / Title".
    if (is_mirror_dungeon_reward_control(component_name, parent_name) ||
        is_mirror_dungeon_gift_or_shop_name(component_name, parent_name)) {
        return true;
    }
    // Battle floating skill banners and loading screen "战斗小贴士" use Regular
    // so dense CJK strokes stay open.
    if (state.use_regular_title_font ||
        is_battle_skill_banner_control(component_name, parent_name)) {
        return false;
    }
    // General UI fonts (SCDream, HigashiOme, AddressableFallbackFont) and shop
    // controls must all use the primary Sarasa Bold asset so they match the
    // #1 global fallback font and never split into Regular vs Bold runs.
    if (is_general_ui_cjk_font(state.font_name)) {
        return true;
    }
    if (state.has_font_style && (state.font_style & 1) != 0) return true;
    std::string font_name = state.font_name;
    std::transform(font_name.begin(), font_name.end(), font_name.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    static const char *const bold_markers[] = {
            "bold", "heavy", "semibold", "semi-bold", "demi", "black",
            "scdream", "higashiome"
    };
    for (const char *marker : bold_markers) {
        if (font_name.find(marker) != std::string::npos) return true;
    }
    return (component_name == "TilteText" || component_name == "Text_HintTitle" ||
            component_name == "[Text]Title" || component_name == "[Text]GroupName");
}

void *preferred_chinese_font(const TmpComponentState &state, const std::string &component_name,
                             const std::string &parent_name) {
    if (g_tmp_regular_font_asset != nullptr &&
        !uses_bold_source_font(state, component_name, parent_name)) {
        return g_tmp_regular_font_asset;
    }
    return g_tmp_font_asset;
}

bool find_tmp_component_state(void *instance, TmpComponentState *state) {
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    bool found = saved != g_original_tmp_states.end() &&
            resolve_live_object(saved->second.instance_weak_handle, instance) != nullptr;
    if (saved != g_original_tmp_states.end() && !found) {
        unregister_source_material_owner_locked(saved->second);
        release_object_handle(saved->second.instance_weak_handle);
        release_object_handle(saved->second.font_weak_handle);
        release_object_handle(saved->second.shared_material_weak_handle);
        release_object_handle(saved->second.source_material_weak_handle);
        release_object_handle(saved->second.translated_material_weak_handle);
        release_object_handle(saved->second.translated_material_font_weak_handle);
        g_original_tmp_states.erase(saved);
    }
    if (found && state != nullptr) *state = saved->second;
    pthread_mutex_unlock(&g_font_state_lock);
    return found;
}

void set_tmp_component_font_material(void *instance, void *material) {
    if (instance == nullptr || material == nullptr ||
        !is_unity_object_alive(material)) {
        return;
    }
    if (g_original_tmp_set_material != nullptr) {
        g_original_tmp_set_material(
                instance, material, g_tmp_set_font_material_info);
        return;
    }
    if (g_tmp_set_font_material_info != nullptr && g_runtime_invoke != nullptr) {
        void *args[] = {material};
        void *exception = nullptr;
        g_runtime_invoke(
                g_tmp_set_font_material_info, instance, args, &exception);
    } else if (g_tmp_set_shared_material_info != nullptr) {
        invoke_object_setter(g_tmp_set_shared_material_info, instance, material);
    }
}

void store_translated_tmp_material(
        void *instance, void *material, void *material_font) {
    if (instance == nullptr || material == nullptr || g_gchandle_get_target == nullptr) {
        return;
    }
    uintptr_t weak_handle = create_weak_object_handle(material);
    if (weak_handle == 0) return;
    uintptr_t font_weak_handle = create_weak_object_handle(material_font);
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        release_object_handle(saved->second.translated_material_weak_handle);
        release_object_handle(saved->second.translated_material_font_weak_handle);
        saved->second.translated_material = material;
        saved->second.translated_material_weak_handle = weak_handle;
        saved->second.translated_material_font = material_font;
        saved->second.translated_material_font_weak_handle = font_weak_handle;
    } else if (g_gchandle_free != nullptr) {
        g_gchandle_free(weak_handle);
        if (font_weak_handle != 0) g_gchandle_free(font_weak_handle);
    }
    pthread_mutex_unlock(&g_font_state_lock);
}

void clear_translated_tmp_material_binding(void *instance, void *base_mat) {
    if (instance == nullptr || !is_unity_object_alive(instance)) return;
    bool had_translated = false;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        had_translated = saved->second.translated_material != nullptr ||
                saved->second.translated_material_weak_handle != 0;
        release_object_handle(saved->second.translated_material_weak_handle);
        release_object_handle(saved->second.translated_material_font_weak_handle);
        saved->second.translated_material = nullptr;
        saved->second.translated_material_weak_handle = 0;
        saved->second.translated_material_font = nullptr;
        saved->second.translated_material_font_weak_handle = 0;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (base_mat == nullptr || !is_unity_object_alive(base_mat)) return;
    void *cur_shared = invoke_object_getter(g_tmp_get_shared_material_info, instance);
    void *cur_inst = read_tmp_font_material_field(instance);
    if (had_translated || is_battle_dialog_tmp(instance) ||
        is_chinese_special_material(cur_shared) ||
        is_chinese_special_material(cur_inst)) {
        if (g_original_tmp_set_shared_material != nullptr &&
            g_tmp_set_shared_material_info != nullptr) {
            g_original_tmp_set_shared_material(
                    instance, base_mat, g_tmp_set_shared_material_info);
        }
        set_tmp_component_font_material(instance, base_mat);
    }
}

void *ensure_translated_tmp_material(void *instance) {
    if (instance == nullptr) return nullptr;
    if (is_battle_lyric_tmp(instance)) {
        if (!ensure_tmp_font() || g_tmp_font_asset == nullptr) return nullptr;
        if (g_tmp_get_font != nullptr && g_tmp_set_font != nullptr &&
            g_tmp_get_font(instance, g_tmp_get_font_info) != g_tmp_font_asset) {
            g_tmp_set_font(instance, g_tmp_font_asset, g_tmp_set_font_info);
        }
        void *cur_shared = invoke_object_getter(g_tmp_get_shared_material_info, instance);
        void *cur_inst = invoke_object_getter(g_tmp_get_font_material_info, instance);
        void *cur_mat = cur_inst != nullptr ? cur_inst : cur_shared;
        if (is_chinese_special_material(cur_mat)) {
            return get_or_create_special_chinese_material(cur_mat, g_tmp_font_asset);
        }
        void *special = is_special_effect_tmp_material(cur_mat) ?
                get_or_create_special_chinese_material(cur_mat, g_tmp_font_asset) :
                find_lyrics_base_fallback_material(g_tmp_font_asset);
        if (special != nullptr) {
            if (g_original_tmp_set_shared_material != nullptr &&
                g_tmp_set_shared_material_info != nullptr) {
                g_original_tmp_set_shared_material(
                        instance, special, g_tmp_set_shared_material_info);
            }
            set_tmp_component_font_material(instance, special);
            return special;
        }
        return invoke_object_getter(g_tmp_font_get_material_info, g_tmp_font_asset);
    }

    TmpComponentState state;
    if (!find_tmp_component_state(instance, &state) ||
        g_tmp_get_font == nullptr) {
        return nullptr;
    }
    refresh_tmp_source_material_style(instance, &state);
    const std::string component_name = read_unity_object_name(instance);
    const std::string parent_name = read_unity_parent_name(instance);
    const bool top_status =
            is_top_battle_state_control(component_name, parent_name);
    const bool bottom_status =
            is_bottom_battle_status_control(component_name, parent_name);
    const bool preserve_source_color = should_preserve_source_material_color(
            instance, state, component_name, parent_name);
    if (top_status) {
        restore_tmp_visual_colors(instance, state);
    }
    void *active_asset = g_tmp_get_font(instance, g_tmp_get_font_info);
    if (active_asset != g_tmp_font_asset && active_asset != g_tmp_regular_font_asset) {
        void *expected_font = preferred_chinese_font(state, component_name, parent_name);
        if (expected_font != nullptr && g_tmp_set_font != nullptr) {
            g_tmp_set_font(instance, expected_font, g_tmp_set_font_info);
            active_asset = expected_font;
        } else {
            return nullptr;
        }
    }

    void *live_source_mat = resolve_live_object(
            state.source_material_weak_handle, state.source_material);
    const auto title_underlay = info_title_underlay(
            component_name, parent_name, live_source_mat, state.source_material_style);
    if (live_source_mat == nullptr) {
        live_source_mat = resolve_live_object(
                state.shared_material_weak_handle, state.shared_material);
    }
    revalidate_tmp_special_effect_state(instance, &state);
    if (state.preserve_special_effect ||
        is_special_effect_tmp_material(live_source_mat) ||
        should_preserve_dynamic_dialog_material(
                instance, live_source_mat, &state)) {
        if (!state.preserve_special_effect) {
            pthread_mutex_lock(&g_font_state_lock);
            auto saved = g_original_tmp_states.find(instance);
            if (saved != g_original_tmp_states.end()) {
                saved->second.preserve_special_effect = true;
            }
            pthread_mutex_unlock(&g_font_state_lock);
        }
        const bool voice = is_skill_voice_control(component_name, parent_name);
        if (!voice && is_battle_dialog_tmp(instance) &&
            find_special_clone_for_source(live_source_mat) != nullptr) {
            sync_special_chinese_material_from_source(live_source_mat, active_asset);
        }
        void *special_mat = get_or_create_special_chinese_material(
                live_source_mat, active_asset, voice);
        if (special_mat != nullptr) {
            store_translated_tmp_material(instance, special_mat, active_asset);
            if (g_original_tmp_set_shared_material != nullptr &&
                g_tmp_set_shared_material_info != nullptr) {
                g_original_tmp_set_shared_material(
                        instance, special_mat, g_tmp_set_shared_material_info);
            }
            set_tmp_component_font_material(instance, special_mat);
            winrate_diagnostics::bound(instance, special_mat, "special-bound");
            ego_probe::route(instance, "special");
            return special_mat;
        }
    }

    const bool mirror_reward = is_mirror_dungeon_reward_control(component_name, parent_name);
    const auto voice = voice_face_target(instance, state, component_name, parent_name, live_source_mat);
    const bool is_battle_control = top_status || bottom_status ||
            title_underlay != InfoTitleUnderlay::Default ||
            is_battle_skill_banner_control(component_name, parent_name) ||
            is_battle_winrate_control(component_name, parent_name) ||
            state.preserve_source_outline || state.use_regular_title_font ||
            state.identity_detail_title || preserve_source_color ||
            voice != limbus_voice::Scene::None;
    if (mirror_reward || !is_battle_control) {
        void *base_mat = invoke_object_getter(g_tmp_font_get_material_info, active_asset);
        clear_translated_tmp_material_binding(instance, base_mat);
        ego_probe::route(instance, "base");
        return base_mat;
    }
    const float face_dilate = limbus_text_layout::translated_face_dilate(
            active_asset == g_tmp_regular_font_asset, state.loading_hint.active);
    void *saved_material = resolve_live_object(
            state.translated_material_weak_handle, state.translated_material);
    void *saved_font = resolve_live_object(
            state.translated_material_font_weak_handle,
            state.translated_material_font);
    if (saved_material != nullptr && saved_font == active_asset &&
        (voice == limbus_voice::Scene::None ||
         (saved_material != live_source_mat && !is_chinese_special_material(saved_material)))) {
        ManagedObjectPin material_pin(saved_material);
        if (material_pin.alive()) {
            apply_material_visual_style(
                    saved_material, state.source_material_style, face_dilate,
                    state.preserve_source_outline, bottom_status, title_underlay,
                    voice, limbus_voice::Stage::Reuse);
            // ForceMeshUpdate/SetMaterialDirty may rebind the component back to
            // the font asset's shared material after the clone was first stored.
            // Re-assigning the cached clone is required; styling an unbound
            // material has no visible effect and explains why later offset
            // increases appeared to do nothing.
            set_tmp_component_font_material(instance, saved_material);
            ego_probe::route(instance, "ordinary");
            if (bottom_status) winrate_diagnostics::trace(winrate_diagnostics::Kind::Status, "reuse", instance);
            bool underlay_keyword = false;
            bool has_underlay_keyword = read_material_keyword_property(
                    saved_material, "UNDERLAY_ON", &underlay_keyword);
            MaterialVisualStyle applied = read_material_visual_style(saved_material);
            uint64_t rebinds = g_tmp_underlay_rebinds.fetch_add(
                    1, std::memory_order_relaxed) + 1;
            if (rebinds <= 30) {
                LT_LOGI("TMP underlay rebound instance=%p material=%p keyword=%d/%d"
                        " offset=(%.3f,%.3f) alpha=%.3f",
                        instance, saved_material,
                        has_underlay_keyword ? (underlay_keyword ? 1 : 0) : -1,
                        applied.has_underlay_offset_x ? 1 : 0,
                        applied.underlay_offset_x, applied.underlay_offset_y,
                        applied.underlay_color[3]);
            }
            return saved_material;
        }
    }
    void *atlas_material = invoke_object_getter(
            g_tmp_font_get_material_info, active_asset);
    if (atlas_material == nullptr || g_runtime_invoke == nullptr ||
        g_unity_object_instantiate_info == nullptr) {
        return atlas_material;
    }
    void *source_material = bottom_status ? resolve_live_object(
            state.source_material_weak_handle, state.source_material) : nullptr;
    void *material_template = bottom_status && source_material != nullptr ?
            source_material : atlas_material;
    void *args[] = {material_template};
    void *exception = nullptr;
    void *material = g_runtime_invoke(
            g_unity_object_instantiate_info, nullptr, args, &exception);
    if (exception != nullptr || material == nullptr) {
        LT_LOGW("Unable to create translated TMP material instance=%p base=%p exception=%p",
                instance, material_template, exception);
        return atlas_material;
    }
    ManagedObjectPin material_pin(material);
    if (!material_pin.alive()) return atlas_material;
    if (material_template != atlas_material) {
        void *chinese_atlas =
                read_material_texture_property(atlas_material, "_MainTex");
        if (chinese_atlas != nullptr) {
            write_material_texture_property(material, "_MainTex", chinese_atlas);
        } else {
            LT_LOGW("Unable to copy Chinese SDF atlas instance=%p source=%p",
                    instance, source_material);
        }
    }
    apply_material_visual_style(
            material, state.source_material_style, face_dilate,
            state.preserve_source_outline, bottom_status, title_underlay,
            voice, limbus_voice::Stage::Create);
    store_translated_tmp_material(instance, material, active_asset);
    set_tmp_component_font_material(instance, material);
    if (bottom_status) winrate_diagnostics::trace(winrate_diagnostics::Kind::Binding, "new", instance);
    ego_probe::route(instance, "ordinary");
    uint64_t clones = g_tmp_material_clones.fetch_add(
            1, std::memory_order_relaxed) + 1;
    if (clones <= 20 || clones % 500 == 0) {
        LT_LOGI("Translated TMP material clone=%p base=%p instance=%p"
                " outline=%.3f faceDilate=%.3f underlay=(%.3f,%.3f)"
                " face=(%.2f,%.2f,%.2f,%.2f)"
                " outlineColor=(%.2f,%.2f,%.2f,%.2f) state=%s cloneCount=%llu",
                material, material_template, instance,
                limbus_text_layout::cjk_battle_winrate_outline_width(
                        state.source_material_style.outline_width),
                limbus_text_layout::cjk_battle_winrate_face_dilate(
                        limbus_text_layout::cjk_battle_winrate_outline_width(
                                state.source_material_style.outline_width)),
                limbus_text_layout::cjk_underlay_offset(
                        state.source_material_style.underlay_offset_x),
                limbus_text_layout::cjk_underlay_offset(
                        state.source_material_style.underlay_offset_y),
                state.source_material_style.face_color[0],
                state.source_material_style.face_color[1],
                state.source_material_style.face_color[2],
                state.source_material_style.face_color[3],
                state.source_material_style.outline_color[0],
                state.source_material_style.outline_color[1],
                state.source_material_style.outline_color[2],
                state.source_material_style.outline_color[3],
                state.battle_winrate_text.empty() ? "-" :
                        state.battle_winrate_text.c_str(),
                static_cast<unsigned long long>(clones));
    }
    return material;
}

void sync_material_owners_after_mutation(
        void *material, bool full_resync_existing_clone) {
    if (material == nullptr || !is_unity_object_alive(material) ||
        is_chinese_special_material(material)) {
        return;
    }
    const std::vector<void *> owners = collect_source_material_owners(material);
    if (owners.empty()) return;

    const bool special_now = is_special_effect_tmp_material(material);
    const bool glow_now = has_effective_glow_on_material(material);
    const bool custom_color_now = is_custom_colored_instance_material(material);
    bool synced_existing_clone = false;

    for (void *instance : owners) {
        if (instance == nullptr || !is_unity_object_alive(instance)) continue;
        if (is_battle_lyric_tmp(instance)) {
            if (full_resync_existing_clone && !synced_existing_clone) {
                synced_existing_clone = sync_special_chinese_material_from_source(
                        material, g_tmp_font_asset);
            }
            ensure_translated_tmp_material(instance);
            continue;
        }
        TmpComponentState state;
        if (!find_tmp_component_state(instance, &state)) continue;

        const std::string component_name = read_unity_object_name(instance);
        const std::string parent_name = read_unity_parent_name(instance);
        const bool winrate = is_battle_winrate_control(
                component_name, parent_name, state.battle_winrate_text);
        const bool voice = is_skill_voice_control(component_name, parent_name);
        void *live_source_mat = resolve_live_object(
                state.source_material_weak_handle, state.source_material);
        // An earlier source can still list this TMP as an owner after a swap.
        if (voice && live_source_mat != material) continue;
        const bool dynamic_dialog_effect = (voice && has_skill_voice_halo(material)) || (
                is_battle_dialog_tmp(instance) && !winrate &&
                !is_battle_skill_banner_control(component_name, parent_name) &&
                !is_mirror_dungeon_reward_control(component_name, parent_name) &&
                !is_top_battle_state_control(component_name, parent_name) &&
                !is_bottom_battle_status_control(component_name, parent_name) &&
                (glow_now || custom_color_now));
        void *active_shared_mat = invoke_object_getter(
                g_tmp_get_shared_material_info, instance);

        winrate_diagnostics::owner(instance, material, live_source_mat != material,
                         is_bottom_battle_status_control(component_name, parent_name));
        if (special_now || dynamic_dialog_effect) {
            void *active_clone = find_special_clone_for_source(material);
            void *saved_translated = resolve_live_object(
                    state.translated_material_weak_handle, state.translated_material);
            if (full_resync_existing_clone && active_clone != nullptr &&
                !synced_existing_clone) {
                void *target_font = g_tmp_get_font == nullptr ? nullptr :
                        g_tmp_get_font(instance, g_tmp_get_font_info);
                synced_existing_clone = sync_special_chinese_material_from_source(
                        material, target_font);
            }
            if (!state.preserve_special_effect || live_source_mat != material ||
                saved_translated == nullptr ||
                (active_clone != nullptr && saved_translated != active_clone)) {
                uintptr_t new_source_weak = live_source_mat != material ?
                        create_weak_object_handle(material) : 0;
                pthread_mutex_lock(&g_font_state_lock);
                auto saved = g_original_tmp_states.find(instance);
                if (saved != g_original_tmp_states.end() &&
                    saved->second.owner_generation == state.owner_generation) {
                    saved->second.preserve_special_effect = true;
                    if (new_source_weak != 0) {
                        void *old_source = saved->second.source_material;
                        release_object_handle(saved->second.source_material_weak_handle);
                        saved->second.source_material = material;
                        saved->second.source_material_weak_handle = new_source_weak;
                        new_source_weak = 0;
                        update_material_owner_locked(material, instance, saved->second,
                                old_source, saved->second.shared_material);
                    }
                }
                pthread_mutex_unlock(&g_font_state_lock);
                if (new_source_weak != 0) release_object_handle(new_source_weak);
                ensure_translated_tmp_material(instance);
                LT_LOGI("Promoted TMP special/dialog material instance=%p name=%s"
                        " source=%p(\"%s\") special=%d dynamicDialog=%d",
                        instance, component_name.c_str(), material,
                        read_unity_object_name(material).c_str(),
                        special_now ? 1 : 0, dynamic_dialog_effect ? 1 : 0);
            } else if (full_resync_existing_clone && active_clone == nullptr) {
                ensure_translated_tmp_material(instance);
            }
            continue;
        }

        if (state.preserve_special_effect &&
            (live_source_mat == material || active_shared_mat == material ||
             find_special_clone_for_source(material) != nullptr)) {
            if (!synced_existing_clone) {
                synced_existing_clone = sync_special_chinese_material_from_source(
                        material, nullptr);
            }
            pthread_mutex_lock(&g_font_state_lock);
            auto saved = g_original_tmp_states.find(instance);
            if (saved != g_original_tmp_states.end()) {
                saved->second.preserve_special_effect = false;
            }
            pthread_mutex_unlock(&g_font_state_lock);
            sync_translated_tmp_materials(instance, true);
            continue;
        }

        if (winrate) {
            sync_translated_tmp_materials(instance, true);
        }
    }
}

void *translated_tmp_material(void *instance, void *requested_material) {
    if (!is_unity_object_alive(requested_material)) {
        requested_material = nullptr;
    }
    if (is_chinese_special_material(requested_material)) {
        void *resynced = get_or_create_special_chinese_material(
                requested_material, nullptr);
        return resynced != nullptr ? resynced : requested_material;
    }
    if (is_battle_lyric_tmp(instance)) {
        if (!ensure_tmp_font() || g_tmp_font_asset == nullptr) {
            return requested_material;
        }
        if (requested_material != nullptr &&
            is_special_effect_tmp_material(requested_material)) {
            void *special = get_or_create_special_chinese_material(
                    requested_material, g_tmp_font_asset);
            if (special != nullptr) return special;
        }
        void *ensured = ensure_translated_tmp_material(instance);
        return ensured != nullptr ? ensured : requested_material;
    }
    TmpComponentState state;
    const bool has_state = instance && requested_material &&
            find_tmp_component_state(instance, &state);
    if (instance != nullptr && requested_material != nullptr &&
        (is_special_effect_tmp_material(requested_material) ||
         should_preserve_dynamic_dialog_material(instance, requested_material,
                 has_state && state.skill_voice ? &state : nullptr))) {
        void *active_asset = g_tmp_get_font == nullptr ? nullptr :
                g_tmp_get_font(instance, g_tmp_get_font_info);
        const bool using_chinese_font =
                active_asset != nullptr &&
                (active_asset == g_tmp_font_asset ||
                 active_asset == g_tmp_regular_font_asset);
        if (has_state) {
            uintptr_t requested_weak = create_weak_object_handle(requested_material);
            pthread_mutex_lock(&g_font_state_lock);
            auto saved = g_original_tmp_states.find(instance);
            if (saved != g_original_tmp_states.end() &&
                saved->second.owner_generation == state.owner_generation) {
                saved->second.preserve_special_effect = true;
                void *old_source = saved->second.source_material;
                if (requested_weak != 0) {
                    release_object_handle(saved->second.source_material_weak_handle);
                    saved->second.source_material = requested_material;
                    saved->second.source_material_weak_handle = requested_weak;
                    requested_weak = 0;
                }
                update_material_owner_locked(requested_material, instance, saved->second,
                        old_source, saved->second.shared_material);
            }
            pthread_mutex_unlock(&g_font_state_lock);
            if (requested_weak != 0) release_object_handle(requested_weak);
        }
        if (using_chinese_font || has_state) {
            void *target_font = using_chinese_font ? active_asset : g_tmp_font_asset;
            void *special = get_or_create_special_chinese_material(
                    requested_material, target_font, has_state && state.skill_voice);
            if (special != nullptr) {
                if (has_state) {
                    store_translated_tmp_material(instance, special, target_font);
                }
                return special;
            }
        }
        return requested_material;
    }
    // 游戏会在页签选择、胜率状态切换和角色刷新时重新写入原日文字体预设材质。
    // 若传入的是新的日文源材质预设，先同步其颜色与描边参数，再绑定中文克隆材质。
    if (instance != nullptr && requested_material != nullptr) {
        if (has_state) {
            void *saved_translated = resolve_live_object(
                    state.translated_material_weak_handle, state.translated_material);
            void *bold_base = g_tmp_font_asset == nullptr ? nullptr :
                    invoke_object_getter(g_tmp_font_get_material_info, g_tmp_font_asset);
            void *regular_base = g_tmp_regular_font_asset == nullptr ? nullptr :
                    invoke_object_getter(g_tmp_font_get_material_info, g_tmp_regular_font_asset);
            const std::string component_name = read_unity_object_name(instance);
            const std::string parent_name = read_unity_parent_name(instance);
            const bool battle_status =
                    is_battle_winrate_control(component_name, parent_name,
                                              state.battle_winrate_text);
            if (battle_status) {
                MaterialVisualStyle requested_style =
                        read_material_visual_style(requested_material);
                MaterialVisualStyle translated_style =
                        read_material_visual_style(saved_translated);
                uint64_t diagnostics =
                        g_battle_status_material_set_diagnostics.fetch_add(
                                1, std::memory_order_relaxed) + 1;
                if (diagnostics <= 240) {
                    LT_LOGI("Battle status material request instance=%p name=%s"
                            " parent=%s requested=%s saved=%s base=%d"
                            " face=(%.3f,%.3f,%.3f,%.3f)"
                            " outline=(%.3f,%.3f,%.3f,%.3f)"
                            " outlineWidth=%.3f softness=%.3f"
                            " underlay=(%.3f,%.3f,%.3f,%.3f)"
                            " underlayDilate=%.3f underlaySoftness=%.3f"
                            " sourceSDF=(%.3f,%.3f,%.3f,%.3f)"
                            " cloneSDF=(%.3f,%.3f,%.3f,%.3f)",
                            instance, component_name.c_str(), parent_name.c_str(),
                            read_unity_object_name(requested_material).c_str(),
                            read_unity_object_name(saved_translated).c_str(),
                            requested_material == bold_base ||
                                    requested_material == regular_base ? 1 : 0,
                            requested_style.face_color[0],
                            requested_style.face_color[1],
                            requested_style.face_color[2],
                            requested_style.face_color[3],
                            requested_style.outline_color[0],
                            requested_style.outline_color[1],
                            requested_style.outline_color[2],
                            requested_style.outline_color[3],
                            requested_style.outline_width,
                            requested_style.outline_softness,
                            requested_style.underlay_color[0],
                            requested_style.underlay_color[1],
                            requested_style.underlay_color[2],
                            requested_style.underlay_color[3],
                            requested_style.underlay_dilate,
                            requested_style.underlay_softness,
                            requested_style.gradient_scale,
                            requested_style.scale_ratio_a,
                            requested_style.scale_ratio_b,
                            requested_style.scale_ratio_c,
                            translated_style.gradient_scale,
                            translated_style.scale_ratio_a,
                            translated_style.scale_ratio_b,
                            translated_style.scale_ratio_c);
                }
            }
            if (requested_material != saved_translated &&
                requested_material != bold_base &&
                requested_material != regular_base) {
                if (requested_material != state.source_material &&
                    is_bottom_battle_status_control(component_name, parent_name)) {
                    winrate_diagnostics::trace(winrate_diagnostics::Kind::Binding, "switch-before", instance,
                                     requested_material);
                }
                MaterialVisualStyle updated_style =
                        read_material_visual_style(requested_material);
                pthread_mutex_lock(&g_font_state_lock);
                auto saved = g_original_tmp_states.find(instance);
                if (saved != g_original_tmp_states.end() &&
                    saved->second.owner_generation == state.owner_generation) {
                    saved->second.preserve_special_effect = false;
                    saved->second.source_material_style = updated_style;
                    uintptr_t requested_weak =
                            create_weak_object_handle(requested_material);
                    if (requested_weak != 0) {
                        void *old_source = saved->second.source_material;
                        release_object_handle(
                                saved->second.source_material_weak_handle);
                        saved->second.source_material = requested_material;
                        saved->second.source_material_weak_handle =
                                requested_weak;
                        update_material_owner_locked(requested_material, instance, saved->second,
                                old_source, saved->second.shared_material);
                    }
                }
                pthread_mutex_unlock(&g_font_state_lock);
            }
        }
    }
    void *font_material = ensure_translated_tmp_material(instance);
    return font_material == nullptr ? requested_material : font_material;
}

void replacement_tmp_set_shared_material(void *instance, void *material, const void *method) {
    if (is_battle_lyric_tmp(instance) && g_in_battle_lyrics_init) {
        g_original_tmp_set_shared_material(instance, material, method);
        return;
    }
    g_original_tmp_set_shared_material(
            instance, translated_tmp_material(instance, material), method);
    winrate_diagnostics::bound(instance, material, "shared-bound");
    ego_probe::binding(instance, "shared-set", material);
    extract366::change(instance, "shared-set", material);
}

void replacement_tmp_set_material(void *instance, void *material, const void *method) {
    if (is_battle_lyric_tmp(instance) && g_in_battle_lyrics_init) {
        g_original_tmp_set_material(instance, material, method);
        return;
    }
    g_original_tmp_set_material(
            instance, translated_tmp_material(instance, material), method);
    winrate_diagnostics::bound(instance, material, "local-bound");
    ego_probe::binding(instance, "local-set", material);
    extract366::change(instance, "local-set", material);
}

void handle_material_color_mutation(
        void *material, const std::string &named_property, int32_t property_id,
        RuntimeColor color) {
    if (g_in_internal_material_sync || material == nullptr) return;
    const std::string effective_prop = !named_property.empty() ?
            named_property : lookup_shader_property_name(property_id);
    const bool protected_prop =
            (!effective_prop.empty() && is_protected_atlas_property(effective_prop)) ||
            (effective_prop.empty() && property_id != 0 &&
             is_protected_atlas_property_id(property_id));
    if (protected_prop) return;

    void *clone = find_special_clone_for_source(material);
    if (clone != nullptr && clone != material) {
        if (!effective_prop.empty()) {
            InternalMaterialSyncGuard guard;
            float c[4] = {color.r, color.g, color.b, color.a};
            write_material_color_property(clone, effective_prop.c_str(), c);
        } else if (property_id != 0) {
            write_material_color_by_id(clone, property_id, color);
        }
    }
    if (has_source_material_owners(material)) {
        const bool handled = !effective_prop.empty() &&
                mirror_source_material_color(material, effective_prop, color);
        if (!handled) {
            sync_material_owners_after_mutation(material, false);
        }
    }
}

void handle_material_float_mutation(
        void *material, const std::string &named_property, int32_t property_id,
        float value) {
    if (g_in_internal_material_sync || material == nullptr) return;
    const std::string effective_prop = !named_property.empty() ?
            named_property : lookup_shader_property_name(property_id);
    const bool protected_prop =
            (!effective_prop.empty() && is_protected_atlas_property(effective_prop)) ||
            (effective_prop.empty() && property_id != 0 &&
             is_protected_atlas_property_id(property_id));
    if (protected_prop) return;

    void *clone = find_special_clone_for_source(material);
    if (clone != nullptr && clone != material) {
        if (!effective_prop.empty()) {
            InternalMaterialSyncGuard guard;
            write_material_float_property(clone, effective_prop.c_str(), value);
        } else if (property_id != 0) {
            write_material_float_by_id(clone, property_id, value);
        }
    }
    if (has_source_material_owners(material)) {
        const bool handled = !effective_prop.empty() &&
                mirror_source_material_float(material, effective_prop, value);
        if (!handled) {
            sync_material_owners_after_mutation(material, false);
        }
    }
}

void handle_material_vector_mutation(
        void *material, const std::string &named_property, int32_t property_id,
        RuntimeVector4 value) {
    if (g_in_internal_material_sync || material == nullptr) return;
    const std::string effective_prop = !named_property.empty() ?
            named_property : lookup_shader_property_name(property_id);
    const bool protected_prop =
            (!effective_prop.empty() && is_protected_atlas_property(effective_prop)) ||
            (effective_prop.empty() && property_id != 0 &&
             is_protected_atlas_property_id(property_id));
    if (protected_prop) return;

    void *clone = find_special_clone_for_source(material);
    if (clone != nullptr && clone != material) {
        if (!effective_prop.empty()) {
            float v[4] = {value.x, value.y, value.z, value.w};
            write_material_vector_property(clone, effective_prop.c_str(), v);
        } else if (property_id != 0) {
            write_material_vector_by_id(clone, property_id, value);
        }
    }
}

void handle_material_keyword_mutation(void *material, void *keyword_name) {
    if (g_in_internal_material_sync || material == nullptr) return;
    const std::string keyword = read_managed_string_value(keyword_name);
    if (keyword != "GLOW_ON" && keyword != "OUTLINE_ON" &&
        keyword != "OUTLINE_OFF" && keyword != "UNDERLAY_ON" &&
        keyword != "UNDERLAY_OFF") {
        return;
    }
    if (has_source_material_owners(material) ||
        find_special_clone_for_source(material) != nullptr) {
        sync_material_owners_after_mutation(material, true);
    }
}

void replacement_material_set_color(
        void *material, void *property_name, RuntimeColor color,
        const void *method) {
    if (g_original_material_set_color != nullptr) {
        g_original_material_set_color(material, property_name, color, method);
    }
    handle_material_color_mutation(
            material, read_managed_string_value(property_name), 0, color);
}

void replacement_material_set_float(
        void *material, void *property_name, float value, const void *method) {
    if (g_original_material_set_float != nullptr) {
        g_original_material_set_float(material, property_name, value, method);
    }
    handle_material_float_mutation(
            material, read_managed_string_value(property_name), 0, value);
}

void replacement_material_set_vector(
        void *material, void *property_name, RuntimeVector4 value,
        const void *method) {
    if (g_original_material_set_vector != nullptr) {
        g_original_material_set_vector(material, property_name, value, method);
    }
    handle_material_vector_mutation(
            material, read_managed_string_value(property_name), 0, value);
}

void replacement_material_set_float_id(
        void *material, int32_t property_id, float value, const void *method) {
    if (g_original_material_set_float_id != nullptr) {
        g_original_material_set_float_id(material, property_id, value, method);
    }
    handle_material_float_mutation(material, std::string(), property_id, value);
}

void replacement_material_set_color_id(
        void *material, int32_t property_id, RuntimeColor color,
        const void *method) {
    if (g_original_material_set_color_id != nullptr) {
        g_original_material_set_color_id(material, property_id, color, method);
    }
    handle_material_color_mutation(material, std::string(), property_id, color);
}

void replacement_material_set_vector_id(
        void *material, int32_t property_id, RuntimeVector4 value,
        const void *method) {
    if (g_original_material_set_vector_id != nullptr) {
        g_original_material_set_vector_id(material, property_id, value, method);
    }
    handle_material_vector_mutation(material, std::string(), property_id, value);
}

void replacement_material_enable_keyword(
        void *material, void *keyword_name, const void *method) {
    if (g_original_material_enable_keyword != nullptr) {
        g_original_material_enable_keyword(material, keyword_name, method);
    }
    handle_material_keyword_mutation(material, keyword_name);
}

void replacement_material_disable_keyword(
        void *material, void *keyword_name, const void *method) {
    if (g_original_material_disable_keyword != nullptr) {
        g_original_material_disable_keyword(material, keyword_name, method);
    }
    handle_material_keyword_mutation(material, keyword_name);
}

bool is_tmp_text_instance(void *obj) {
    if (obj == nullptr || g_object_get_class == nullptr ||
        g_tmp_text_class == nullptr) {
        return false;
    }
    void *klass = g_object_get_class(obj);
    for (int32_t depth = 0; klass != nullptr && depth < 16; ++depth) {
        if (klass == g_tmp_text_class) return true;
        if (g_class_get_parent == nullptr) break;
        klass = g_class_get_parent(klass);
    }
    return false;
}

std::vector<void *> find_associated_tmps_for_setter(
        void *setter, void *inst_mat, void *orig_mat) {
    std::vector<void *> result;
    auto add_unique = [&](void *candidate) {
        if (candidate == nullptr || !is_unity_object_alive(candidate)) return;
        if (std::find(result.begin(), result.end(), candidate) == result.end()) {
            result.push_back(candidate);
        }
    };
    static const char *const kRefFields[] = {"_fontMaterialReference"};
    void *ref_obj = read_named_object_field(setter, kRefFields, 1);
    if (is_tmp_text_instance(ref_obj)) {
        add_unique(ref_obj);
    }
    if (result.empty() && g_component_get_component_type_info != nullptr &&
        g_tmp_text_type_object != nullptr && g_runtime_invoke != nullptr) {
        void *args[] = {g_tmp_text_type_object};
        void *exc = nullptr;
        void *comp = g_runtime_invoke(
                g_component_get_component_type_info, setter, args, &exc);
        if (exc == nullptr && is_tmp_text_instance(comp)) {
            add_unique(comp);
        }
    }
    for (void *owner : collect_source_material_owners(inst_mat)) {
        add_unique(owner);
    }
    if (orig_mat != nullptr && orig_mat != inst_mat) {
        for (void *owner : collect_source_material_owners(orig_mat)) {
            add_unique(owner);
        }
    }
    return result;
}

void on_text_mat_setter_mutated_internal(
        void *setter, void *explicit_tmp, bool accent_cleared) {
    if (g_in_internal_material_sync) return;
    std::vector<void *> tmps;
    auto add_tmp = [&](void *candidate) {
        if (!is_tmp_text_instance(candidate) || !is_unity_object_alive(candidate)) return;
        register_battle_dialog_tmp(candidate);
        if (std::find(tmps.begin(), tmps.end(), candidate) == tmps.end()) {
            tmps.push_back(candidate);
        }
    };
    add_tmp(explicit_tmp);

    void *inst_mat = nullptr;
    void *orig_mat = nullptr;
    void *effective_mat = nullptr;
    if (setter != nullptr && is_unity_object_alive(setter)) {
        static const char *const kInstMatFields[] = {"_fontMaterialInstance"};
        static const char *const kOrigMatFields[] = {"originMat"};
        inst_mat = read_named_object_field(setter, kInstMatFields, 1);
        orig_mat = read_named_object_field(setter, kOrigMatFields, 1);
        effective_mat = (inst_mat != nullptr && is_unity_object_alive(inst_mat)) ?
                inst_mat : orig_mat;
        for (void *found_tmp : find_associated_tmps_for_setter(
                setter, effective_mat, orig_mat)) {
            add_tmp(found_tmp);
        }
    }
    void *cn_bold_base = g_tmp_font_asset == nullptr ? nullptr :
            invoke_object_getter(g_tmp_font_get_material_info, g_tmp_font_asset);
    void *cn_regular_base = g_tmp_regular_font_asset == nullptr ? nullptr :
            invoke_object_getter(g_tmp_font_get_material_info, g_tmp_regular_font_asset);
    const bool valid_source_mat =
            effective_mat != nullptr && is_unity_object_alive(effective_mat) &&
            !is_chinese_special_material(effective_mat) &&
            effective_mat != cn_bold_base && effective_mat != cn_regular_base;

    if (!valid_source_mat) {
        if (accent_cleared) {
            for (void *tmp : tmps) {
                TmpComponentState state;
                if (!find_tmp_component_state(tmp, &state) ||
                    !state.preserve_special_effect) {
                    continue;
                }
                pthread_mutex_lock(&g_font_state_lock);
                auto saved = g_original_tmp_states.find(tmp);
                if (saved != g_original_tmp_states.end()) {
                    saved->second.preserve_special_effect = false;
                }
                pthread_mutex_unlock(&g_font_state_lock);
                sync_translated_tmp_materials(tmp, true);
            }
        }
        return;
    }

    const MaterialVisualStyle mat_style = read_material_visual_style(effective_mat);
    bool registered_any_owner = false;
    for (void *tmp : tmps) {
        if (is_battle_lyric_tmp(tmp)) {
            registered_any_owner = true;
            continue;
        }
        TmpComponentState state;
        if (!find_tmp_component_state(tmp, &state)) continue;
        if (!state.battle_winrate_text.empty() &&
            is_bottom_battle_status_control(read_unity_object_name(tmp), read_unity_parent_name(tmp))) {
            winrate_diagnostics::trace(state.source_material == effective_mat ? winrate_diagnostics::Kind::Status :
                             winrate_diagnostics::Kind::Anomaly, "setter-owner", tmp, effective_mat, orig_mat);
        }
        uintptr_t new_src_weak = state.source_material != effective_mat ?
                create_weak_object_handle(effective_mat) : 0;
        uintptr_t new_shared_weak = state.shared_material != effective_mat ?
                create_weak_object_handle(effective_mat) : 0;
        pthread_mutex_lock(&g_font_state_lock);
        auto saved = g_original_tmp_states.find(tmp);
        if (saved != g_original_tmp_states.end() &&
            saved->second.owner_generation == state.owner_generation) {
            saved->second.source_material_style = mat_style;
            void *old_source = saved->second.source_material;
            void *old_shared = saved->second.shared_material;
            if (new_src_weak != 0) {
                release_object_handle(saved->second.source_material_weak_handle);
                saved->second.source_material = effective_mat;
                saved->second.source_material_weak_handle = new_src_weak;
                new_src_weak = 0;
            }
            if (new_shared_weak != 0) {
                release_object_handle(saved->second.shared_material_weak_handle);
                saved->second.shared_material = effective_mat;
                saved->second.shared_material_weak_handle = new_shared_weak;
                new_shared_weak = 0;
            }
            if (accent_cleared) {
                saved->second.preserve_special_effect = false;
            }
            if (saved->second.instance_weak_handle != 0) {
                update_material_owner_locked(effective_mat, tmp, saved->second,
                        old_source, old_shared);
                registered_any_owner = true;
            }
        }
        pthread_mutex_unlock(&g_font_state_lock);
        if (new_src_weak != 0) release_object_handle(new_src_weak);
        if (new_shared_weak != 0) release_object_handle(new_shared_weak);
        if (accent_cleared) {
            sync_translated_tmp_materials(tmp, true);
        }
    }
    if (accent_cleared) {
        sync_special_chinese_material_from_source(effective_mat, nullptr);
    }
    if (registered_any_owner ||
        find_special_clone_for_source(effective_mat) != nullptr) {
        sync_material_owners_after_mutation(effective_mat, true);
    }
    for (void *tmp : tmps) ego_probe::binding(tmp, accent_cleared ? "accent-clear" : "setter");
}

void on_text_mat_setter_mutated(void *setter) {
    on_text_mat_setter_mutated_internal(setter, nullptr, false);
}

void sync_battle_effect_manager_dialogs(void *mgr, bool accent_cleared) {
    if (g_in_internal_material_sync || mgr == nullptr ||
        !is_unity_object_alive(mgr)) {
        return;
    }
    static const struct {
        const char *text_field;
        const char *setter_field;
    } kDialogSlots[] = {
            {"_dialogText", "_dialogTextMatSetter"},
            {"_dialogText_Mid", "_dialogTextMatSetter_Mid"},
            {"_dialogText_Upper", "_dialogTextMatSetter_Upper"},
    };
    for (const auto &slot : kDialogSlots) {
        const char *tf[] = {slot.text_field};
        const char *sf[] = {slot.setter_field};
        void *dialog_tmp = read_named_object_field(mgr, tf, 1);
        void *dialog_setter = read_named_object_field(mgr, sf, 1);
        if (dialog_tmp != nullptr || dialog_setter != nullptr) {
            on_text_mat_setter_mutated_internal(
                    dialog_setter, dialog_tmp, accent_cleared);
        }
    }
}

void replacement_battle_effect_clear_accent(void *mgr, const void *method) {
    if (g_original_battle_effect_clear_accent != nullptr) {
        g_original_battle_effect_clear_accent(mgr, method);
    }
    sync_battle_effect_manager_dialogs(mgr, true);
}

void replacement_battle_effect_set_dialog(
        void *mgr, void *txt, float wait_time, bool is_skill_dialog,
        const void *method) {
    if (g_original_battle_effect_set_dialog != nullptr) {
        g_original_battle_effect_set_dialog(
                mgr, txt, wait_time, is_skill_dialog, method);
    }
    sync_battle_effect_manager_dialogs(mgr, false);
}

void replacement_battle_effect_set_dialog_mid(
        void *mgr, void *txt, float wait_time, const void *method) {
    if (g_original_battle_effect_set_dialog_mid != nullptr) {
        g_original_battle_effect_set_dialog_mid(
                mgr, txt, wait_time, method);
    }
    sync_battle_effect_manager_dialogs(mgr, false);
}

void replacement_battle_effect_set_dialog_upper(
        void *mgr, void *txt, float wait_time, float arg2, const void *method) {
    if (g_original_battle_effect_set_dialog_upper != nullptr) {
        g_original_battle_effect_set_dialog_upper(
                mgr, txt, wait_time, arg2, method);
    }
    sync_battle_effect_manager_dialogs(mgr, false);
}

void replacement_mat_setter_write_props(void *setter, const void *method) {
    if (g_original_mat_setter_write_props != nullptr) {
        g_original_mat_setter_write_props(setter, method);
    }
    on_text_mat_setter_mutated(setter);
}

void replacement_mat_setter_write(void *setter, const void *method) {
    if (g_original_mat_setter_write != nullptr) {
        g_original_mat_setter_write(setter, method);
    }
    on_text_mat_setter_mutated(setter);
}

void replacement_mat_setter_reset(void *setter, const void *method) {
    if (g_original_mat_setter_reset != nullptr) {
        g_original_mat_setter_reset(setter, method);
    }
    on_text_mat_setter_mutated(setter);
}

void replacement_mat_setter_reset_material(void *setter, const void *method) {
    if (g_original_mat_setter_reset_material != nullptr) {
        g_original_mat_setter_reset_material(setter, method);
    }
    on_text_mat_setter_mutated(setter);
}

void replacement_mat_setter_clone(void *setter, const void *method) {
    if (g_original_mat_setter_clone != nullptr) {
        g_original_mat_setter_clone(setter, method);
    }
    on_text_mat_setter_mutated(setter);
}

void replacement_tmp_set_text_color(
        void *instance, RuntimeColor color, const void *method) {
    if (g_original_tmp_set_color != nullptr) {
        g_original_tmp_set_color(instance, color, method);
    }
    extract366::change(instance, "color");
    if (is_battle_lyric_tmp(instance)) {
        return;
    }
    bool updated = false;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        saved->second.text_color[0] = color.r;
        saved->second.text_color[1] = color.g;
        saved->second.text_color[2] = color.b;
        saved->second.text_color[3] = color.a;
        saved->second.has_text_color = true;
        updated = true;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (updated) {
        const std::string component_name = read_unity_object_name(instance);
        const std::string parent_name = read_unity_parent_name(instance);
        if (is_bottom_battle_status_control(component_name, parent_name)) {
            winrate_diagnostics::trace(winrate_diagnostics::Kind::Vertex, "vertex", instance);
        }
        if (is_battle_winrate_control(component_name, parent_name)) {
            uint64_t mutations =
                    g_battle_status_material_set_diagnostics.fetch_add(
                            1, std::memory_order_relaxed) + 1;
            if (mutations <= 240) {
                LT_LOGI("Battle status text color mutation instance=%p name=%s"
                        " parent=%s color=(%.3f,%.3f,%.3f,%.3f)",
                        instance, component_name.c_str(), parent_name.c_str(),
                        color.r, color.g, color.b, color.a);
            }
        }
    }
}

void replacement_tmp_set_font(void *instance, void *font, const void *method) {
    if (g_tmp_set_font == nullptr) return;
    if (is_battle_lyric_tmp(instance)) {
        if (g_in_battle_lyrics_init) {
            g_tmp_set_font(instance, font, method);
            return;
        }
        void *target_font = (ensure_tmp_font() && g_tmp_font_asset != nullptr) ?
                g_tmp_font_asset : font;
        g_tmp_set_font(instance, target_font, method);
        return;
    }
    if (instance == nullptr || font == nullptr ||
        font == g_tmp_font_asset || font == g_tmp_regular_font_asset) {
        g_tmp_set_font(instance, font, method);
        return;
    }
    std::string requested_name = read_unity_object_name(font);
    if (g_tmp_font_asset != nullptr &&
        is_general_ui_cjk_font(requested_name)) {
        prepend_tmp_font_fallback(font, g_tmp_font_asset);
    }
    TmpComponentState state;
    if (!find_tmp_component_state(instance, &state)) {
        g_tmp_set_font(instance, font, method);
        return;
    }
    uintptr_t new_weak = create_weak_object_handle(font);
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        release_object_handle(saved->second.font_weak_handle);
        saved->second.font = font;
        saved->second.font_weak_handle = new_weak;
        saved->second.font_name = requested_name;
        state = saved->second;
    } else if (new_weak != 0 && g_gchandle_free != nullptr) {
        g_gchandle_free(new_weak);
    }
    pthread_mutex_unlock(&g_font_state_lock);

    std::string component_name = read_unity_object_name(instance);
    std::string parent_name = read_unity_parent_name(instance);
    void *chinese_font = preferred_chinese_font(state, component_name, parent_name);
    if (chinese_font == nullptr) {
        g_tmp_set_font(instance, font, method);
        return;
    }
    if (is_mirror_dungeon_gift_or_shop_name(component_name, parent_name)) {
        prepend_tmp_font_fallback(
                font, g_tmp_font_asset != nullptr ? g_tmp_font_asset : chinese_font);
    }
    g_tmp_set_font(instance, chinese_font, method);
    ensure_translated_tmp_material(instance);
    uint64_t resets = g_tmp_font_reset_blocks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (resets <= 40 || resets % 250 == 0) {
        LT_LOGI("TMP blocked source font reset count=%llu instance=%p requestedFont=%s"
                " keptKind=%s name=%s parent=%s",
                static_cast<unsigned long long>(resets), instance,
                requested_name.c_str(),
                chinese_font == g_tmp_regular_font_asset ? "regular" : "bold",
                component_name.c_str(), parent_name.c_str());
    }
}

// SkillViewText clears its text between lines of the same E.G.O. Restoring the
// TMP font can itself replace the shared material with the font's default.
bool is_skill_voice_effect(void *instance, const TmpComponentState &state) {
    return state.preserve_special_effect &&
           resolve_live_object(state.instance_weak_handle, instance) != nullptr &&
           read_unity_object_name(instance) == "SkillViewText" &&
           read_unity_parent_name(instance) == "[Image]Shadow";
}

void restore_tmp_component_state(void *instance) {
    TmpComponentState state;
    bool restore = false;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_tmp_states.find(instance);
    if (saved != g_original_tmp_states.end()) {
        state = saved->second;
        unregister_source_material_owner_locked(state);
        g_original_tmp_states.erase(saved);
        restore = true;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (!restore) return;
    if (state.banner_shifted) write_tmp_margin(instance, state.banner_margin);
    const bool skill_voice = is_skill_voice_effect(instance, state);
    void *before_font = skill_voice ?
            invoke_object_getter(g_tmp_get_shared_material_info, instance) : nullptr;
    const bool own_clone = before_font != nullptr &&
            resolve_live_object(state.translated_material_weak_handle,
                                state.translated_material) == before_font;
    // Keep a game-authored change (including a deliberate white material).
    // Only unwrap the exact live clone that was bound for this component.
    void *voice_candidate = own_clone ?
            resolve_live_object(state.source_material_weak_handle, state.source_material) :
            before_font;
    ManagedObjectPin voice_pin(voice_candidate);
    // 组件会被列表复用；必须恢复字体、材质与全部排版约束，避免中文缩放泄漏到日文页面。
    void *original_font = resolve_live_object(state.font_weak_handle, state.font);
    if (g_tmp_set_font != nullptr && original_font != nullptr) {
        ManagedObjectPin font_pin(original_font);
        if (font_pin.alive()) {
            g_tmp_set_font(instance, original_font, g_tmp_set_font_info);
        }
    }
    void *saved_shared = resolve_live_object(
            state.shared_material_weak_handle, state.shared_material);
    void *saved_source = resolve_live_object(
            state.source_material_weak_handle, state.source_material);
    void *saved_translated = resolve_live_object(
            state.translated_material_weak_handle, state.translated_material);
    void *current_shared = invoke_object_getter(g_tmp_get_shared_material_info, instance);
    void *cn_bold_base = g_tmp_font_asset == nullptr ? nullptr :
            invoke_object_getter(g_tmp_font_get_material_info, g_tmp_font_asset);
    void *cn_regular_base = g_tmp_regular_font_asset == nullptr ? nullptr :
            invoke_object_getter(g_tmp_font_get_material_info, g_tmp_regular_font_asset);
    const bool has_newer_dynamic_material =
            current_shared != nullptr &&
            is_unity_object_alive(current_shared) &&
            current_shared != saved_translated &&
            current_shared != saved_shared &&
            current_shared != saved_source &&
            current_shared != cn_bold_base &&
            current_shared != cn_regular_base;
    void *authoritative_dynamic_mat = has_newer_dynamic_material
            ? current_shared
            : ((is_battle_dialog_tmp(instance) && saved_source != nullptr &&
                is_unity_object_alive(saved_source)) ? saved_source : nullptr);
    const bool use_voice_material = voice_pin.alive() &&
            voice_candidate != cn_bold_base && voice_candidate != cn_regular_base &&
            voice_candidate != state.translated_material &&
            !is_chinese_special_material(voice_candidate);
    if (use_voice_material) authoritative_dynamic_mat = voice_candidate;
    if (authoritative_dynamic_mat != nullptr) {
        // 保留两句 SetText 之间刚刚更新过配色的动态实例或 setter 权威源，并对齐
        // sharedMaterial 与 fontMaterial，避免用上一句缓存的旧材质覆写新状态。
        ManagedObjectPin dyn_pin(use_voice_material ? nullptr : authoritative_dynamic_mat);
        if (use_voice_material ? voice_pin.alive() : dyn_pin.alive()) {
            if (g_original_tmp_set_shared_material != nullptr &&
                g_tmp_set_shared_material_info != nullptr) {
                g_original_tmp_set_shared_material(
                        instance, authoritative_dynamic_mat,
                        g_tmp_set_shared_material_info);
            } else {
                invoke_object_setter(
                        g_tmp_set_shared_material_info, instance,
                        authoritative_dynamic_mat);
            }
            set_tmp_component_font_material(instance, authoritative_dynamic_mat);
        }
    } else {
        if (saved_shared != nullptr) {
            ManagedObjectPin material_pin(saved_shared);
            if (material_pin.alive()) {
                invoke_object_setter(
                        g_tmp_set_shared_material_info, instance, saved_shared);
            }
        }
        if (saved_source != nullptr) {
            ManagedObjectPin source_material_pin(saved_source);
            if (source_material_pin.alive()) {
                set_tmp_component_font_material(instance, saved_source);
            }
        }
    }
    if (skill_voice) {
        static std::atomic<uint64_t> samples{0};
        const auto n = samples.fetch_add(1, std::memory_order_relaxed);
        if (n < 32 || n % 100 == 0) {
            void *bound = invoke_object_getter(g_tmp_get_shared_material_info, instance);
            ManagedObjectPin bound_pin(bound);
            float face[4] = {};
            const bool color = bound_pin.alive() &&
                    read_material_has_property(bound, "_FaceColor") &&
                    read_material_color_property(bound, "_FaceColor", face);
            LT_LOGI("[Battle324/Restore] tmp=%p path=%s before=%p postFont=%p source=%p"
                    " bound=%p face=%d(%.3f,%.3f,%.3f,%.3f)",
                    instance, !use_voice_material ? "fallback" : own_clone ? "source" : "game",
                    before_font, current_shared, saved_source, bound, color,
                    face[0], face[1], face[2], face[3]);
        }
    }
    ego_probe::binding(instance, "restored");
    if (state.has_line_spacing) {
        invoke_float_setter(g_tmp_set_line_spacing_info, instance, state.line_spacing);
    }
    if (state.has_auto_sizing) {
        invoke_bool_setter(g_tmp_set_auto_sizing_info, instance, state.auto_sizing);
    }
    if (state.has_word_wrapping) {
        invoke_bool_setter(g_tmp_set_word_wrapping_info, instance, state.word_wrapping);
    }
    if (state.has_overflow_mode) {
        invoke_int_setter(g_tmp_set_overflow_mode_info, instance, state.overflow_mode);
    }
    if (state.has_font_size_min) {
        invoke_float_setter(g_tmp_set_font_size_min_info, instance, state.font_size_min);
    }
    if (state.has_font_size_max) {
        invoke_float_setter(g_tmp_set_font_size_max_info, instance, state.font_size_max);
    }
    if (state.has_font_size) {
        invoke_float_setter(g_tmp_set_font_size_info, instance, state.font_size);
    }
    if (state.has_font_style) {
        invoke_int_setter(g_tmp_set_font_style_info, instance, state.font_style);
    }
    restore_tmp_visual_colors(instance, state);
    release_object_handle(state.font_weak_handle);
    release_object_handle(state.shared_material_weak_handle);
    release_object_handle(state.source_material_weak_handle);
    release_object_handle(state.translated_material_weak_handle);
    release_object_handle(state.translated_material_font_weak_handle);
    release_object_handle(state.instance_weak_handle);
}

UiComponentState capture_ui_component_state(void *instance) {
    UiComponentState candidate;
    candidate.instance_weak_handle = create_weak_object_handle(instance);
    candidate.font = invoke_object_getter(g_ui_get_font_info, instance);
    candidate.font_weak_handle = create_weak_object_handle(candidate.font);
    candidate.has_line_spacing = invoke_float_getter(
            g_ui_get_line_spacing_info, instance, &candidate.line_spacing);
    candidate.has_font_size = invoke_int_getter(
            g_ui_get_font_size_info, instance, &candidate.font_size);
    candidate.has_resize_min_size = invoke_int_getter(
            g_ui_get_resize_min_size_info, instance, &candidate.resize_min_size);
    candidate.has_resize_max_size = invoke_int_getter(
            g_ui_get_resize_max_size_info, instance, &candidate.resize_max_size);
    candidate.has_resize_best_fit = invoke_bool_getter(
            g_ui_get_resize_best_fit_info, instance, &candidate.resize_best_fit);
    candidate.has_horizontal_overflow = invoke_int_getter(
            g_ui_get_horizontal_overflow_info, instance, &candidate.horizontal_overflow);
    candidate.has_vertical_overflow = invoke_int_getter(
            g_ui_get_vertical_overflow_info, instance, &candidate.vertical_overflow);
    pthread_mutex_lock(&g_font_state_lock);
    prune_dead_ui_component_states_locked();
    auto existing = g_original_ui_states.find(instance);
    if (existing != g_original_ui_states.end()) {
        release_object_handle(existing->second.instance_weak_handle);
        release_object_handle(existing->second.font_weak_handle);
        g_original_ui_states.erase(existing);
    }
    auto inserted = g_original_ui_states.emplace(instance, candidate);
    UiComponentState state = inserted.first->second;
    pthread_mutex_unlock(&g_font_state_lock);
    return state;
}

bool find_ui_component_state(void *instance, UiComponentState *state) {
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_ui_states.find(instance);
    bool found = saved != g_original_ui_states.end() &&
            resolve_live_object(saved->second.instance_weak_handle, instance) != nullptr;
    if (saved != g_original_ui_states.end() && !found) {
        release_object_handle(saved->second.instance_weak_handle);
        release_object_handle(saved->second.font_weak_handle);
        g_original_ui_states.erase(saved);
    }
    if (found && state != nullptr) *state = saved->second;
    pthread_mutex_unlock(&g_font_state_lock);
    return found;
}

void restore_ui_component_state(void *instance) {
    UiComponentState state;
    bool restore = false;
    pthread_mutex_lock(&g_font_state_lock);
    auto saved = g_original_ui_states.find(instance);
    if (saved != g_original_ui_states.end()) {
        state = saved->second;
        g_original_ui_states.erase(saved);
        restore = true;
    }
    pthread_mutex_unlock(&g_font_state_lock);
    if (!restore) return;
    // 列表和页签会复用旧 UI.Text；离开中文文本时恢复原设置，避免影响未汉化资源。
    void *original_font = resolve_live_object(state.font_weak_handle, state.font);
    if (original_font != nullptr) {
        ManagedObjectPin font_pin(original_font);
        if (font_pin.alive()) {
            invoke_object_setter(g_ui_set_font_info, instance, original_font);
        }
    }
    if (state.has_line_spacing) {
        invoke_float_setter(g_ui_set_line_spacing_info, instance, state.line_spacing);
    }
    if (state.has_resize_best_fit) {
        invoke_bool_setter(g_ui_set_resize_best_fit_info, instance, state.resize_best_fit);
    }
    if (state.has_resize_min_size) {
        invoke_int_setter(g_ui_set_resize_min_size_info, instance, state.resize_min_size);
    }
    if (state.has_resize_max_size) {
        invoke_int_setter(g_ui_set_resize_max_size_info, instance, state.resize_max_size);
    }
    if (state.has_horizontal_overflow) {
        invoke_int_setter(
                g_ui_set_horizontal_overflow_info, instance, state.horizontal_overflow);
    }
    if (state.has_vertical_overflow) {
        invoke_int_setter(g_ui_set_vertical_overflow_info, instance, state.vertical_overflow);
    }
    if (state.has_font_size) {
        invoke_int_setter(g_ui_set_font_size_info, instance, state.font_size);
    }
    release_object_handle(state.font_weak_handle);
    release_object_handle(state.instance_weak_handle);
}

size_t count_visible_codepoints(const std::string &text) {
    size_t count = 0;
    for (size_t offset = 0; offset < text.size();) {
        // 富文本标签不占显示宽度，不能让颜色、样式参数把短标签误判成长正文。
        if (text[offset] == '<') {
            size_t tag_end = text.find('>', offset + 1);
            if (tag_end != std::string::npos) {
                offset = tag_end + 1;
                continue;
            }
        }
        unsigned char byte = static_cast<unsigned char>(text[offset++]);
        if ((byte & 0xc0) != 0x80) ++count;
    }
    return count;
}

bool apply_translated_tmp_style(void *instance, void *managed_text,
                                const TmpComponentState &state) {
    if (is_battle_lyric_tmp(instance) || state.preserve_special_effect) {
        return false;
    }
    if (managed_text == nullptr || g_string_length == nullptr ||
        g_string_chars == nullptr) {
        return false;
    }
    int32_t length = g_string_length(managed_text);
    std::string text;
    if (length < 0 || length > 1024 * 1024 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &text)) {
        return false;
    }

    const bool loading_hint_title = is_loading_screen_hint_title(text);
    if (loading_hint_title && state.loading_hint.has_spacing) {
        invoke_float_setter(g_tmp_set_character_spacing_info, instance,
                state.loading_hint.original_spacing + limbus_text_layout::kLoadingHintExtraSpacing);
    }
    if (!state.has_font_size || state.font_size <= 0.0f) return false;

    size_t visible_length = count_visible_codepoints(text);
    ComponentRect rect = read_component_rect(instance, g_tmp_get_rect_transform_info);
    std::string component_name = read_unity_object_name(instance);
    std::string parent_name = read_unity_parent_name(instance);
    const bool mirror_reward =
            is_mirror_dungeon_reward_control(component_name, parent_name, text);
    bool battle_banner_title = !mirror_reward &&
            is_battle_skill_banner_control(component_name, parent_name) &&
            (!rect.valid || rect.height <= 100.0f);
    bool hint_title = !mirror_reward && rect.valid && rect.width >= 400.0f && rect.height <= 100.0f &&
            (component_name == "Text_HintTitle");
    bool battle_winrate_label = is_battle_winrate_control(component_name, parent_name, text);
    bool skill_title = battle_banner_title || hint_title;
    bool use_regular_style = skill_title || loading_hint_title;
    bool strip_synthetic_bold = use_regular_style || battle_winrate_label;
    int32_t applied_font_style = state.font_style;
    if (strip_synthetic_bold && state.has_font_style && (state.font_style & 1) != 0) {
        applied_font_style = state.font_style & ~1;
        invoke_int_setter(g_tmp_set_font_style_info, instance, applied_font_style);
    }
    void *battle_state_font = use_regular_style ? g_tmp_regular_font_asset :
            (battle_winrate_label ? g_tmp_font_asset : nullptr);
    if (battle_state_font != nullptr && g_tmp_set_font != nullptr) {
        g_tmp_set_font(instance, battle_state_font, g_tmp_set_font_info);
        ensure_translated_tmp_material(instance);
    }
    if (!is_bottom_battle_status_control(component_name, parent_name)) {
        restore_tmp_visual_colors(instance, state);
    }
    if (state.identity_detail_title) return false;  // Preserve the detail panel's layout.
    if (skill_title) {
        uint64_t title_logs = g_tmp_title_style_logs.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (title_logs <= 30) {
            LT_LOGI("TMP translated title instance=%p name=%s parent=%s style=%d->%d"
                    " size=%.1f rect=%.1fx%.1f chars=%zu regular=%d",
                    instance, component_name.c_str(), parent_name.c_str(),
                    state.font_style, applied_font_style, state.font_size,
                    rect.width, rect.height, visible_length, skill_title);
        }
    }

    uint64_t decisions = g_layout_decisions.fetch_add(1, std::memory_order_relaxed) + 1;
    if (decisions <= 20 || decisions % 500 == 0) {
        // 样式审计只记录控件身份和原始排版参数，不输出玩家文本内容。
        LT_LOGI("TMP preserved layout decision=%llu chars=%zu rect=%.1fx%.1f base=%.1f"
                " max=%.1f min=%.1f auto=%d wrap=%d breaks=%d",
                static_cast<unsigned long long>(decisions), visible_length,
                rect.width, rect.height, state.font_size, state.font_size_max,
                state.font_size_min, state.auto_sizing, state.word_wrapping,
                limbus_text_layout::has_explicit_break(text));
    }
    const bool egogift_or_shop_name =
            is_mirror_dungeon_gift_or_shop_name(component_name, parent_name);
    const bool explicit_break = limbus_text_layout::has_explicit_break(text);
    const bool single_line = skill_title || egogift_or_shop_name ||
            limbus_text_layout::is_single_line(
                    explicit_break, rect.valid, rect.height, state.font_size,
                    state.has_word_wrapping, state.word_wrapping);
    const bool overflow_could_clip = state.has_overflow_mode &&
            (state.overflow_mode == 1 || state.overflow_mode == 2 ||
             state.overflow_mode == 3 || state.overflow_mode == 5);
    const bool single_line_needs_fit =
            single_line && !explicit_break &&
            (skill_title || egogift_or_shop_name ||
             (overflow_could_clip &&
              ((state.has_auto_sizing && state.auto_sizing) ||
               (rect.valid && rect.width > 0.0f && state.font_size > 0.0f &&
                static_cast<float>(visible_length) * state.font_size * 0.80f > rect.width))));
    const bool translated_is_longer = state.source_visible_codepoints > 0 &&
            visible_length > state.source_visible_codepoints;
    if (single_line_needs_fit) {
        // Prevent single-line skill/gift/UI titles from ever being truncated
        // with "...": disable ellipsis/truncation, keep them on a single line,
        // and let TMP auto-size down only when the title exceeds the banner width.
        float maximum = state.font_size;
        if (state.has_font_size_max && state.font_size_max > 0.0f) {
            maximum = std::max(maximum, state.font_size_max);
        }
        float minimum = std::max(10.0f, maximum * 0.45f);
        invoke_bool_setter(g_tmp_set_word_wrapping_info, instance, false);
        invoke_float_setter(g_tmp_set_font_size_min_info, instance, minimum);
        invoke_float_setter(g_tmp_set_font_size_max_info, instance, maximum);
        invoke_bool_setter(g_tmp_set_auto_sizing_info, instance, true);
        invoke_int_setter(g_tmp_set_overflow_mode_info, instance, 0);
        force_tmp_mesh_update(instance);
        uint64_t fits = g_long_text_fit_actions.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (fits <= 20 || fits % 200 == 0) {
            LT_LOGI("TMP single-line title fit instance=%p name=%s chars=%zu->%zu"
                    " size=%.1f..%.1f rect=%.1fx%.1f sourceOverflow=%d",
                    instance, component_name.c_str(), state.source_visible_codepoints,
                    visible_length, minimum, maximum, rect.width, rect.height,
                    state.overflow_mode);
        }
    } else if (overflow_could_clip && translated_is_longer && !explicit_break) {
        float maximum = state.font_size;
        float minimum = std::max(8.0f, maximum * 0.72f);
        if (state.has_font_size_max && state.font_size_max > 0.0f) {
            maximum = state.font_size_max;
        }
        if (state.has_font_size_min && state.font_size_min > 0.0f &&
            state.font_size_min <= maximum) {
            minimum = std::max(minimum, state.font_size_min);
        }
        invoke_bool_setter(g_tmp_set_word_wrapping_info, instance, true);
        invoke_float_setter(g_tmp_set_font_size_min_info, instance, minimum);
        invoke_float_setter(g_tmp_set_font_size_max_info, instance, maximum);
        invoke_bool_setter(g_tmp_set_auto_sizing_info, instance, true);
        invoke_int_setter(g_tmp_set_overflow_mode_info, instance, 0);
        force_tmp_mesh_update(instance);
        uint64_t fits = g_long_text_fit_actions.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (fits <= 20 || fits % 200 == 0) {
            LT_LOGI("TMP long text fit instance=%p chars=%zu->%zu size=%.1f..%.1f"
                    " sourceOverflow=%d", instance, state.source_visible_codepoints,
                    visible_length, minimum, maximum, state.overflow_mode);
        }
    }
    return skill_title;
}

void *apply_tmp_component_layout_markup(void *instance, void *managed_text) {
    if (instance == nullptr || managed_text == nullptr ||
        g_string_length == nullptr || g_string_chars == nullptr) {
        return managed_text;
    }
    int32_t length = g_string_length(managed_text);
    std::string text;
    if (length < 0 || length > 4096 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &text) ||
        text.find("<line-height=") != std::string::npos) {
        return managed_text;
    }
    std::string component_name = read_unity_object_name(instance);
    if (component_name != "[Text]GroupName") {
        return managed_text;
    }
    ComponentRect rect = read_component_rect(instance, g_tmp_get_rect_transform_info);
    const bool narrow_card_rect = !rect.valid || rect.width <= 300.0f;
    // 旧索引优先。尺寸未知时沿用旧排版，但不新增强制分行。
    auto package_layout = g_package_line_breaks.find(text);
    if (package_layout != g_package_line_breaks.end()) {
        text = package_layout->second;
    } else if (rect.valid && narrow_card_rect && text.find('\n') == std::string::npos) {
        auto title_layout = g_card_title_line_breaks.find(text);
        if (title_layout != g_card_title_line_breaks.end()) text = title_layout->second;
    }
    const bool has_newline = text.find('\n') != std::string::npos;
    size_t line_count = 0;
    std::string formatted;
    if (!narrow_card_rect) {
        if (!has_newline) return managed_text;
        formatted = apply_uniform_line_height(text, 150);
    } else {
        const bool exceeds_single_line =
                measure_personality_title_width(text) > kPersonalityCardSingleLineMaxWidth;
        if (!has_newline && !exceeds_single_line) return managed_text;
        // 人格名称控件会忽略运行时 lineSpacing，却会在生成网格时遵守 TMP 富文本行高。
        // 窄卡先按 E.G.O 边界与词组拆分，仍略超宽的单行包裹 <size=XX%> 微缩，并从起点统一 150% 行高。
        std::string reflowed = reflow_personality_title(text, &line_count);
        formatted = apply_uniform_line_height(reflowed, 150);
    }
    if (formatted == text) {
        return managed_text;
    }
    void *replacement = new_managed_string(formatted);
    if (replacement == nullptr) return managed_text;
    if (!remember_translation_owned_string(replacement)) return managed_text;
    pthread_mutex_lock(&g_font_state_lock);
    g_translated_managed_texts.insert(formatted);
    pthread_mutex_unlock(&g_font_state_lock);
    static std::atomic<uint64_t> layout_logs{0};
    uint64_t count = layout_logs.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count <= 30 || count % 250 == 0) {
        LT_LOGI("TMP GroupName layout count=%llu rectW=%.1f lines=%zu result=%s",
                static_cast<unsigned long long>(count),
                rect.valid ? rect.width : -1.0f,
                line_count, formatted.c_str());
    }
    return replacement;
}

bool is_ascii_question_placeholder(const std::string &text) {
    bool has_question = false;
    for (char value : text) {
        if (value == '?') {
            has_question = true;
            continue;
        }
        if (value == ' ' || value == '\t' || value == '\r' || value == '\n') continue;
        return false;
    }
    return has_question;
}

/** 大小写不敏感判断文本是否包含 `<ruby` 注音标签。 */
bool contains_ruby_markup(const std::string &text) {
    if (text.size() < 5) return false;
    for (size_t i = 0; i + 4 < text.size(); ++i) {
        if (text[i] == '<' &&
            (text[i + 1] == 'r' || text[i + 1] == 'R') &&
            (text[i + 2] == 'u' || text[i + 2] == 'U') &&
            (text[i + 3] == 'b' || text[i + 3] == 'B') &&
            (text[i + 4] == 'y' || text[i + 4] == 'Y')) {
            return true;
        }
    }
    return false;
}

/** 根据运行时继承链查找目标注音 TMP 组件对应的原生 `set_uneditedText` 入口。 */
bool resolve_ruby_set_unedited_for_instance(
        void *instance, tmp_set_text_fn *fn_out, const void **info_out) {
    if (instance == nullptr || g_object_get_class == nullptr || g_class_get_parent == nullptr) {
        return false;
    }
    for (void *klass = g_object_get_class(instance); klass != nullptr;
         klass = g_class_get_parent(klass)) {
        if (klass == g_custom_ruby_tmp_ugui_class &&
            g_original_custom_ruby_set_unedited != nullptr &&
            g_custom_ruby_set_unedited_info != nullptr) {
            if (fn_out != nullptr) *fn_out = g_original_custom_ruby_set_unedited;
            if (info_out != nullptr) *info_out = g_custom_ruby_set_unedited_info;
            return true;
        }
        if (klass == g_ruby_tmp_ugui_class &&
            g_original_ruby_ugui_set_unedited != nullptr &&
            g_ruby_ugui_set_unedited_info != nullptr) {
            if (fn_out != nullptr) *fn_out = g_original_ruby_ugui_set_unedited;
            if (info_out != nullptr) *info_out = g_ruby_ugui_set_unedited_info;
            return true;
        }
        if (klass == g_ruby_tmp_3d_class &&
            g_original_ruby_3d_set_unedited != nullptr &&
            g_ruby_3d_set_unedited_info != nullptr) {
            if (fn_out != nullptr) *fn_out = g_original_ruby_3d_set_unedited;
            if (info_out != nullptr) *info_out = g_ruby_3d_set_unedited_info;
            return true;
        }
    }
    return false;
}

/**
 * 在原生注音排版器测量基文字与注音字符宽度前，提前为该注音组件套用中文字体并预载汉字字形，
 * 确保 `CustomReplaceRubyTags` 按真实中文字体字宽居中对齐上标注音。
 */
void prepare_ruby_component_chinese_font(
        void *instance, const std::string &source_for_state, const std::string &display_text) {
    if (instance == nullptr || !ensure_tmp_font() ||
        g_tmp_get_font == nullptr || g_tmp_set_font == nullptr) {
        return;
    }
    void *current_font = g_tmp_get_font(instance, g_tmp_get_font_info);
    bool already_chinese = current_font == g_tmp_font_asset ||
            current_font == g_tmp_regular_font_asset;
    if (!already_chinese) {
        TmpComponentState source_state = capture_tmp_component_state(
                instance, current_font, count_visible_codepoints(source_for_state));
        std::string component_name = read_unity_object_name(instance);
        std::string parent_name = read_unity_parent_name(instance);
        void *chinese_font = preferred_chinese_font(source_state, component_name, parent_name);
        if (chinese_font != nullptr) {
            preload_cjk_glyphs(chinese_font, strip_tmp_tags_for_glyph_preload(display_text));
            g_tmp_set_font(instance, chinese_font, g_tmp_set_font_info);
            ensure_translated_tmp_material(instance);
        }
    } else if (current_font != nullptr) {
        preload_cjk_glyphs(current_font, strip_tmp_tags_for_glyph_preload(display_text));
    }
}

// StorySystem.StoryManager.TrySplitMarkerContent is static and receives the
// complete localized line, before the marker player sees either timed run.
using marker_split_fn = bool (*)(void *, void **, void **, int32_t *, const void *);
marker_split_fn g_original_marker_split = nullptr;

void register_marker_outputs(const limbus_subtitle::Pair &pair, const char *stage) {
    pthread_mutex_lock(&g_font_state_lock);
    g_translated_managed_texts.insert(pair.first);
    g_translated_managed_texts.insert(pair.second);
    pthread_mutex_unlock(&g_font_state_lock);
    static std::atomic<uint64_t> hits{0};
    auto n = hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 24) LT_LOGI("Story subtitle split stage=%s hits=%llu bytes=%zu/%zu",
                         stage, static_cast<unsigned long long>(n),
                         pair.first.size(), pair.second.size());
}

bool replacement_marker_split(void *content, void **first, void **second,
                              int32_t *second_characters, const void *method) {
    if (g_original_marker_split == nullptr) return false;
    auto original = [&]() {
        return g_original_marker_split(content, first, second, second_characters, method);
    };
    if (!content || !first || !second || !second_characters || !g_string_length) return original();
    const std::string source = read_managed_string_value(content);
    limbus_subtitle::Translation t;
    if (!g_subtitle_index.lookup(source, &t) || !is_usable_display_text(t.full)) return original();

    // Try the translated sentence first. Only accept both parts together, at
    // the corresponding punctuation boundary, with the engine's own count.
    void *full = new_managed_string(t.full);
    ManagedObjectPin pin(full);
    if (!pin.held()) return original();
    void *a = nullptr, *b = nullptr;
    int32_t count = 0;
    if (g_original_marker_split(full, &a, &b, &count, method) && a && b &&
        read_managed_string_value(a) == t.zh.first &&
        read_managed_string_value(b) == t.zh.second) {
        *first = a;
        *second = b;
        *second_characters = count;
        register_marker_outputs(t.zh, "full");
        return true;
    }

    // Some versions only recognize Japanese delimiters. Confirm the actual
    // split on the original before projecting it to the aligned Chinese runs.
    if (!original()) return false;
    if (!*first || !*second || read_managed_string_value(*first) != t.jp.first ||
        read_managed_string_value(*second) != t.jp.second) return true;
    limbus_subtitle::Line old_second, new_second;
    if (!old_second.parse(t.jp.second) || !new_second.parse(t.zh.second)) return true;
    std::u16string old_body, new_body;
    if (!utf8_to_utf16(old_second.body, &old_body) || !utf8_to_utf16(new_second.body, &new_body) ||
        *second_characters != static_cast<int32_t>(old_body.size())) return true;
    a = new_managed_string(t.zh.first);
    ManagedObjectPin first_pin(a);
    if (!first_pin.held()) return true;
    b = new_managed_string(t.zh.second);
    if (!b) return true;
    *first = a;
    *second = b;
    *second_characters = static_cast<int32_t>(new_body.size());
    register_marker_outputs(t.zh, "aligned");
    return true;
}

// Fallback for paths that receive only a fragment. Never expose the short
// keys to menu text, terms, or the normal full-text translation tables.
void *translate_marker_fragment(void *instance, const std::string &source) {
    std::string result;
    if (!instance || source.size() < 6 || source.size() > 1200 ||
        (source.back() != '>' && source.compare(source.size() - 3, 3, "、") != 0 &&
         source.compare(source.size() - 3, 3, "，") != 0 &&
         source.compare(source.size() - 3, 3, "。") != 0) ||
        !g_subtitle_index.fragment(source, &result) ||
        !contains_japanese_kana(source) || g_index.count(source) ||
        g_fallback_index.count(source) || !is_usable_display_text(result)) return nullptr;
    const std::string name = read_unity_object_name(instance);
    if (name != "RubyLayout" && name != "Subtitle" && name != "StorySubtitleOutgoing" &&
        name.compare(0, 10, "EndingText") != 0 && name.compare(0, 13, "StorySubtitle") != 0) {
        const std::string parent = read_unity_parent_name(instance);
        if (parent != "StoryMarkerSubtitles" && parent != "StoryProduceSubtitles" &&
            parent != "LastVoiceAmbience") return nullptr;
    }
    void *translated = new_managed_string(result);
    if (!translated || !remember_translation_owned_string(translated)) return nullptr;
    pthread_mutex_lock(&g_font_state_lock);
    g_translated_managed_texts.insert(result);
    pthread_mutex_unlock(&g_font_state_lock);
    static std::atomic<uint64_t> hits{0};
    if (hits.fetch_add(1, std::memory_order_relaxed) < 24)
        LT_LOGI("Story subtitle split stage=fragment name=%s bytes=%zu", name.c_str(), source.size());
    return translated;
}

struct RubyExpandedTranslationScope {
    void *previous;
    explicit RubyExpandedTranslationScope(void *instance)
            : previous(g_active_ruby_translated_instance) {
        g_active_ruby_translated_instance = instance;
    }
    ~RubyExpandedTranslationScope() {
        g_active_ruby_translated_instance = previous;
    }
};

/**
 * 拦截 `RubyTextMeshPro*` 上游 `set_uneditedText(string)`：
 * 仅当原文或译文包含 `<ruby` 注音标签时在上游提前翻译并交由原生注音排版器展开；
 * 其余 99% 不含 `<ruby` 的普通剧情文本原样放行，继续沿用既有 `TMP_Text.set_text()` 链路。
 */
void invoke_ruby_set_unedited_text(
        void *instance, void *managed_text, const void *method,
        tmp_set_text_fn original, const char *label) {
    if (original == nullptr) return;
    if (instance == nullptr || managed_text == nullptr ||
        g_active_ruby_translated_instance == instance) {
        original(instance, managed_text, method);
        return;
    }
    const std::string source = read_managed_string_value(managed_text);
    if (source.empty()) {
        original(instance, managed_text, method);
        return;
    }
    const bool source_has_ruby = contains_ruby_markup(source);
    if (!source_has_ruby && !contains_non_ascii_utf8(source)) {
        original(instance, managed_text, method);
        return;
    }
    if (!source_has_ruby) {
        void *fragment = translate_marker_fragment(instance, source);
        if (fragment) {
            original(instance, fragment, method);
            return;
        }
    }
    void *translated = translate_managed_string(managed_text);
    if (translated == nullptr || translated == managed_text) {
        original(instance, managed_text, method);
        return;
    }
    const std::string translated_utf8 = read_managed_string_value(translated);
    const bool translated_has_ruby = contains_ruby_markup(translated_utf8);
    if (!source_has_ruby && !translated_has_ruby) {
        // 不含注音的普通剧情交回既有 TMP_Text.set_text 路径，避免扩大影响面。
        original(instance, managed_text, method);
        return;
    }
    prepare_ruby_component_chinese_font(instance, source, translated_utf8);
    uint64_t hits = g_ruby_unedited_translations.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits <= 30 || hits % 100 == 0) {
        LT_LOGI("Ruby uneditedText translated count=%llu hook=%s name=%s srcRuby=%d dstRuby=%d",
                static_cast<unsigned long long>(hits),
                label == nullptr ? "-" : label,
                read_unity_object_name(instance).c_str(),
                source_has_ruby ? 1 : 0, translated_has_ruby ? 1 : 0);
    }
    RubyExpandedTranslationScope scope(instance);
    original(instance, translated, method);
}

void replacement_custom_ruby_set_unedited_text(
        void *instance, void *managed_text, const void *method) {
    invoke_ruby_set_unedited_text(
            instance, managed_text, method, g_original_custom_ruby_set_unedited,
            "CustomRubyTextMeshProUGUI.set_uneditedText");
}

void replacement_ruby_ugui_set_unedited_text(
        void *instance, void *managed_text, const void *method) {
    invoke_ruby_set_unedited_text(
            instance, managed_text, method, g_original_ruby_ugui_set_unedited,
            "RubyTextMeshProUGUI.set_uneditedText");
}

void replacement_ruby_3d_set_unedited_text(
        void *instance, void *managed_text, const void *method) {
    invoke_ruby_set_unedited_text(
            instance, managed_text, method, g_original_ruby_3d_set_unedited,
            "RubyTextMeshPro.set_uneditedText");
}

bool is_story_ruby_prefix(const std::string &text) {
    if (text.find('<') == std::string::npos || g_story_ruby_lines.empty()) return false;
    const size_t last = text.rfind('<');
    if (!contains_ruby_markup(text) && (text.size() - last >= 5 ||
        text.compare(last, std::string::npos, "<ruby", text.size() - last) != 0)) return false;
    auto line = std::lower_bound(g_story_ruby_lines.begin(), g_story_ruby_lines.end(), text);
    return line != g_story_ruby_lines.end() && line->compare(0, text.size(), text) == 0;
}

void *expand_story_ruby(void *instance, void *original, const std::string &text,
                        bool partial) {
    if (resolve_ruby_set_unedited_for_instance(instance, nullptr, nullptr)) return original;
    void *font = g_tmp_get_font == nullptr ? nullptr : g_tmp_get_font(instance, g_tmp_get_font_info);
    std::string layout;
    if (!limbus_story_ruby::expand(text, font != nullptr && font == g_tmp_font_asset,
                                   partial, layout)) return original;
    void *result = new_managed_string(layout);
    if (result == nullptr || !remember_translation_owned_string(result)) return original;
    if (layout.find("<voffset=") != std::string::npos) {
        pthread_mutex_lock(&g_font_state_lock);
        g_translated_managed_texts.insert(layout);
        pthread_mutex_unlock(&g_font_state_lock);
        if (font != nullptr) preload_cjk_glyphs(font, strip_tmp_tags_for_glyph_preload(layout));
        static std::atomic<uint64_t> count{0};
        uint64_t hits = count.fetch_add(1, std::memory_order_relaxed) + 1;
        if (hits <= 20 || hits % 100 == 0) {
            LT_LOGI("Story ruby expanded name=[Text]Serif hits=%llu partial=%d bytes=%zu",
                    static_cast<unsigned long long>(hits), partial ? 1 : 0, text.size());
        }
    }
    return result;
}

namespace font350 {
const char *face(void *font) {
    if (!font) return "-";
    if (font == g_tmp_font_asset) return "bold";
    if (font == g_tmp_regular_font_asset) return "regular";
    return "source";
}

// Stack lifetime is one live setter, including nested submissions. Only inspect
// existing font / shared and local material fields, never instantiate a material.
struct Submission {
    void *tmp = nullptr;
    void *target = nullptr;
    unsigned seq = 0;
    Kind kind = Other;
    std::string status_summary;

    void begin(void *instance, Kind k, const std::string &name, const std::string &parent,
               const std::string &source, bool state, const std::string *matched_output = nullptr) {
        const bool status = status_kind(k);
        if (!sample(k, status ? Status : Legacy)) return;
        static std::atomic<unsigned> next{0};
        seq = next.fetch_add(1, std::memory_order_relaxed) + 1;
        kind = k;
        tmp = instance;
        if (status) return;
        const auto &matched = matched_output ? *matched_output : source;
        trace(k, "#%u %s tmp=%p name=%.80s parent=%.80s bytes=%zu rich=%d number=%d state=%d",
                seq, label(k), tmp, name.c_str(), parent.c_str(), source.size(),
                matched.find('<') != std::string::npos,
                matched.find_first_of("0123456789") != std::string::npos, state);
        snapshot("entry");
    }

    void snapshot(const char *stage) {
        if (!tmp) return;
        if (status_kind(kind) && strcmp(stage, "final") && strcmp(stage, "array-final")) return;
        void *font = g_tmp_get_font && g_tmp_get_font_info ?
                g_tmp_get_font(tmp, g_tmp_get_font_info) : nullptr;
        if (status_kind(kind)) {
            trace(kind, "#%u %s tmp=%p %s %s font=%s target=%s pending=%d",
                  seq, label(kind), tmp, status_summary.c_str(), stage, face(font), face(target),
                  has_pending_tmp_rebuild(tmp));
            return;
        }
        void *shared = invoke_object_getter(g_tmp_get_shared_material_info, tmp);
        void *local = read_tmp_font_material_field(tmp);
        trace(kind, "#%u %s %s font=%s/%p target=%s shared=%p local=%p pending=%d",
                seq, label(kind), stage, face(font), font, face(target),
                shared, local, has_pending_tmp_rebuild(tmp));
    }
};
} // namespace font350

// Reset before the next real submission (never a suppressed controller retry).
void reset_banner_layout(void *instance, const TmpComponentState &state) {
    pthread_mutex_lock(&g_font_state_lock);
    auto it = g_original_tmp_states.find(instance);
    const bool reset = it != g_original_tmp_states.end() &&
            it->second.owner_generation == state.owner_generation && it->second.banner_shifted;
    pthread_mutex_unlock(&g_font_state_lock);
    if (!reset) return;
    const bool restored = write_tmp_margin(instance, state.banner_margin);
    if (restored) {
        pthread_mutex_lock(&g_font_state_lock);
        auto saved = g_original_tmp_states.find(instance);
        if (saved != g_original_tmp_states.end() &&
            saved->second.owner_generation == state.owner_generation)
            saved->second.banner_shifted = false;
        pthread_mutex_unlock(&g_font_state_lock);
    }
    static std::atomic<uint64_t> resets{0};
    const auto n = resets.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 12 || n % 200 == 0)
        LT_LOGI("[Skill363] reset tmp=%p margin=%d", instance, restored);
    if (state.has_line_spacing)
        invoke_float_setter(g_tmp_set_line_spacing_info, instance, state.line_spacing);
    if (state.has_font_size)
        invoke_float_setter(g_tmp_set_font_size_info, instance, state.font_size);
}

void *prepare_tmp_text(void *instance, void *managed_text, bool &sync_local_font,
                       font350::Submission &diagnostic, extract366::Submission &extraction) {
    ego_probe::poll();
    extract366::poll();
    if (instance && !managed_text) extraction.start({});
    if (is_battle_lyric_tmp(instance)) {
        if (ensure_tmp_font() && g_tmp_font_asset != nullptr) {
            if (g_tmp_get_font != nullptr && g_tmp_set_font != nullptr &&
                g_tmp_get_font(instance, g_tmp_get_font_info) != g_tmp_font_asset) {
                g_tmp_set_font(instance, g_tmp_font_asset, g_tmp_set_font_info);
            }
            if (managed_text != nullptr) {
                const std::string txt = read_managed_string_value(managed_text);
                if (contains_non_ascii_utf8(txt)) {
                    preload_lyric_cjk_glyphs_cached(
                            g_tmp_font_asset,
                            strip_tmp_tags_for_glyph_preload(txt));
                }
            }
        }
        return managed_text;
    }
    void *replacement = managed_text;
    if (instance != nullptr && managed_text != nullptr && g_active_ruby_translated_instance == instance) {
        // 处于上游 `set_uneditedText` 原生注音展开期间：当前字符串为游戏刚生成的
        // `<voffset>/<size>/<space>` 排版中文串，直接保留并锁定中文字体，不做二次翻译或字体还原。
        const std::string expanded = read_managed_string_value(managed_text);
        if (!expanded.empty()) {
            pthread_mutex_lock(&g_font_state_lock);
            g_translated_managed_texts.insert(expanded);
            pthread_mutex_unlock(&g_font_state_lock);
            prepare_ruby_component_chinese_font(instance, expanded, expanded);
        }
        return managed_text;
    }
    if (instance != nullptr && managed_text != nullptr && g_string_length != nullptr &&
        g_string_chars != nullptr && g_string_new_utf16 != nullptr) {
        refresh_tmp_visual_colors(instance);
        int32_t length = g_string_length(managed_text);
        std::string source;
        if (length >= 0 && length <= 1024 * 1024 &&
            utf16_to_utf8(g_string_chars(managed_text), length, &source)) {
            extraction.start(source);
            TmpComponentState pre_state;
            const bool has_pre_state = find_tmp_component_state(instance, &pre_state);
            if (has_pre_state && pre_state.loading_hint.has_spacing) {
                restore_loading_hint_spacing(instance, pre_state.loading_hint);
            }
            const bool has_japanese_kana = contains_japanese_kana(source);
            const bool non_ascii_source = contains_non_ascii_utf8(source);
            const bool special_cjk_continuation =
                    has_pre_state && pre_state.preserve_special_effect &&
                    non_ascii_source && !has_japanese_kana;
            const std::string component_name = read_unity_object_name(instance);
            const std::string parent_name = read_unity_parent_name(instance);
            const bool ending_control = is_chapter10_ending_text(component_name, parent_name);
            const bool trace_bottom = is_bottom_battle_status_control(component_name, parent_name);
            const bool skill_voice = is_skill_voice_control(component_name, parent_name);
            if (skill_voice) {
                ego_probe::begin(instance, source);
            }
            winrate_diagnostics::text(instance, source, trace_bottom, true);
            const auto source_kind = font350::classify_tmp(source, component_name, parent_name);
            diagnostic.begin(instance, source_kind, component_name, parent_name, source, has_pre_state);
            // This exact Chinese paragraph is local to the scenario setter. Its
            // parent event was translated earlier, so do not translate it again.
            const bool event_paragraph = g_event_paragraphs.matches(component_name, parent_name, source);
            const bool mirror_pass = limbus_text_layout::is_mirror_pass_label(
                    component_name, parent_name, source);
            // Resolve the name before recycled-row restoration. A new stack
            // count is local to this submission, never a global translation.
            auto status_match = limbus_status::Match::None;
            if (limbus_status::control(component_name, parent_name)) {
                std::string corrected;
                auto match = limbus_status::resolve(g_chinese_status_names, g_keyword_name_index,
                                                    source, corrected);
                if (match != limbus_status::Match::None &&
                    limbus_status::hierarchy(read_unity_ancestor_names(instance, 3))) {
                    if (match == limbus_status::Match::Translated) {
                        void *label = new_managed_string(corrected);
                        if (label && remember_translation_owned_string(label)) replacement = label;
                        else match = limbus_status::Match::None;
                    }
                    status_match = match;
                }
            }
            const bool status_label = status_match != limbus_status::Match::None;
            const bool local_translation = event_paragraph || mirror_pass || status_label;
            const bool ending_prefix = ending_control && matches_ending_prefix(instance, source);
            const bool typewriter_source_continuation = ending_prefix ||
                    (has_pre_state && non_ascii_source && !has_japanese_kana &&
                     is_tmp_typewriter_continuation(instance, source));
            // A recycled list row can receive a new price or label while still
            // carrying the Chinese font style from its previous item. Restore the
            // pristine component before taking a new snapshot; otherwise the old
            // row's title size/material leaks into the new numeric value.
            if (!special_cjk_continuation &&
                !typewriter_source_continuation &&
                !local_translation &&
                !(is_battle_skill_banner_control(component_name, parent_name) &&
                  trailing_ellipsis_prefix_length(source, nullptr)) &&
                !is_registered_translation_text(source) &&
                g_tmp_get_font != nullptr && g_tmp_get_font_info != nullptr) {
                void *font_before_translation =
                        g_tmp_get_font(instance, g_tmp_get_font_info);
                if (font_before_translation == g_tmp_font_asset ||
                    font_before_translation == g_tmp_regular_font_asset) {
                    restore_tmp_component_state(instance);
                }
            }
            // TextData formatter hooks can translate before the value reaches
            // TMP_Text.  In that case the setter sees an already-Chinese string
            // and cannot use pointer inequality to know that a fallback font is
            // required.  Prepare the fallback before any non-ASCII text is laid
            // out; it remains fallback-only, so Japanese/Latin primary styling
            // is unchanged.
            bool needs_fallback = std::any_of(source.begin(), source.end(),
                    [](unsigned char byte) { return (byte & 0x80) != 0; });
            if (needs_fallback) ensure_tmp_font();
            if (source.find("<ruby") != std::string::npos || source.find("<voffset=") != std::string::npos) {
                uint64_t probes = g_rich_text_source_probes.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                if (probes <= 40) {
                    const std::string canonical =
                            compact_rich_text_lookup_key(
                                    canonicalize_rich_text_for_lookup(source));
                    const bool exact = g_index.find(source) != g_index.end();
                    const bool canonical_match =
                            (!canonical.empty() &&
                             (g_rich_text_canonical_index.find(canonical) !=
                                      g_rich_text_canonical_index.end() ||
                              g_index.find(canonical) != g_index.end()));
                    LT_LOGI("TMP ruby source probe count=%llu name=%s parent=%s"
                            " chars=%zu canonicalChars=%zu exact=%d canonical=%d",
                            static_cast<unsigned long long>(probes),
                            read_unity_object_name(instance).c_str(),
                            read_unity_parent_name(instance).c_str(),
                            source.size(), canonical.size(), exact ? 1 : 0,
                            canonical_match ? 1 : 0);
                }
            }

            const bool story_ruby_input = is_story_ruby_prefix(source) &&
                    read_unity_object_name(instance) == "[Text]Serif" &&
                    read_unity_parent_name(instance) == "rect_texts";
            if (!local_translation && !typewriter_source_continuation && !story_ruby_input) {
                void *fragment = translate_marker_fragment(instance, source);
                replacement = fragment ? fragment : translate_managed_string(managed_text);
            }
            // Shop costs use ASCII question marks as a deliberate game-font
            // placeholder. Replacing them with full-width Chinese question marks
            // changes their advance widths and leaves visible gaps around the cost.
            if (is_ascii_question_placeholder(source) && replacement != managed_text) {
                replacement = managed_text;
            }
            if (source == "翅膀") {
                std::string component_name = read_unity_object_name(instance);
                std::string parent_name = read_unity_parent_name(instance);
                std::vector<std::string> ancestors = read_unity_ancestor_names(instance, 8);
                bool dante_note_context =
                        (component_name == "[Text]SmallCategory" &&
                         parent_name == "[Rect]CategoryText") ||
                        (component_name == "[Text]Title" &&
                         parent_name == "[Rect]CurrentCategory") ||
                        std::any_of(ancestors.begin(), ancestors.end(),
                                [](const std::string &name) {
                                    return name.find("DanteNote") != std::string::npos ||
                                           name.find("StoryTheater") != std::string::npos;
                                });
                if (dante_note_context) {
                    void *corrected = new_managed_string("翼");
                    if (corrected != nullptr && remember_translation_owned_string(corrected)) {
                        replacement = corrected;
                        pthread_mutex_lock(&g_font_state_lock);
                        g_translated_managed_texts.insert("翼");
                        pthread_mutex_unlock(&g_font_state_lock);
                        std::string ancestry;
                        for (const std::string &name : ancestors) {
                            if (!ancestry.empty()) ancestry += " > ";
                            ancestry += name;
                        }
                        LT_LOGI("DanteNote Wing term corrected instance=%p name=%s parent=%s"
                                " ancestors=%s",
                                instance, component_name.c_str(), parent_name.c_str(),
                                ancestry.c_str());
                    }
                }
            }
            if (source == "助战") {
                std::string component_name = read_unity_object_name(instance);
                std::string parent_name = read_unity_parent_name(instance);
                if (component_name == "[Tmpro]WinRateText" &&
                    parent_name == "[Image]WinRateTextBg") {
                    void *corrected = new_managed_string("支援");
                    if (corrected != nullptr && remember_translation_owned_string(corrected)) {
                        replacement = corrected;
                        pthread_mutex_lock(&g_font_state_lock);
                        g_translated_managed_texts.insert("支援");
                        pthread_mutex_unlock(&g_font_state_lock);
                    }
                }
            }
            std::string rep_text_for_check;
            int32_t rep_len = (replacement != nullptr && g_string_length != nullptr) ?
                    g_string_length(replacement) : 0;
            if (rep_len > 0 && rep_len <= 32 && g_string_chars != nullptr) {
                utf16_to_utf8(g_string_chars(replacement), rep_len, &rep_text_for_check);
            }
            if (source == "貫く" || source == "穿刺" || rep_text_for_check == "穿刺") {
                int64_t now_ns = monotonic_time_ns();
                int64_t last_wedge_ns =
                        g_last_wedge_office_context_ns.load(std::memory_order_relaxed);
                if (last_wedge_ns > 0 && (now_ns - last_wedge_ns) <= 15000000000LL) {
                    std::string c_name = read_unity_object_name(instance);
                    std::string p_name = read_unity_parent_name(instance);
                    std::vector<std::string> ancestors = read_unity_ancestor_names(instance, 8);
                    bool is_skill = is_battle_skill_banner_control(c_name, p_name) ||
                            c_name.find("Skill") != std::string::npos ||
                            c_name.find("Name") != std::string::npos ||
                            c_name.find("Title") != std::string::npos ||
                            p_name.find("Skill") != std::string::npos ||
                            p_name.find("Info") != std::string::npos ||
                            std::any_of(ancestors.begin(), ancestors.end(),
                                    [](const std::string &a) {
                                        return a.find("Skill") != std::string::npos ||
                                               a.find("Popup") != std::string::npos ||
                                               a.find("Shop") != std::string::npos ||
                                               a.find("Change") != std::string::npos;
                                    });
                    if (is_skill) {
                        void *corrected = new_managed_string("贯穿");
                        if (corrected != nullptr && remember_translation_owned_string(corrected)) {
                            replacement = corrected;
                            pthread_mutex_lock(&g_font_state_lock);
                            g_translated_managed_texts.insert("贯穿");
                            pthread_mutex_unlock(&g_font_state_lock);
                            uint64_t fixes = g_wedge_outis_skill_fixes.fetch_add(
                                    1, std::memory_order_relaxed) + 1;
                            if (fixes <= 30 || fixes % 100 == 0) {
                                LT_LOGI("Corrected skill name from 穿刺 to 贯穿 for Wedge Office Outis fixes=%llu"
                                        " instance=%p name=%s parent=%s source=%s",
                                        static_cast<unsigned long long>(fixes), instance,
                                        c_name.c_str(), p_name.c_str(), source.c_str());
                            }
                        }
                    }
                }
            }
            if (replacement != managed_text && !ensure_tmp_font()) {
                return managed_text;
            }
            const bool complete_story_ruby = story_ruby_input && std::binary_search(
                    g_story_ruby_lines.begin(), g_story_ruby_lines.end(), source);
            if ((replacement != managed_text || complete_story_ruby) &&
                g_active_ruby_translated_instance != instance) {
                const std::string candidate_ruby = read_managed_string_value(replacement);
                tmp_set_text_fn ruby_unedited_fn = nullptr;
                const void *ruby_unedited_info = nullptr;
                if (contains_ruby_markup(candidate_ruby) &&
                    resolve_ruby_set_unedited_for_instance(
                            instance, &ruby_unedited_fn, &ruby_unedited_info)) {
                    // 兜底防绕过：若调用方直接走 TMP_Text.set_text 而目标实例为 RubyTextMeshPro*，
                    // 自动转交原生 set_uneditedText 展开 `<ruby=...>`，杜绝标签裸露。
                    prepare_ruby_component_chinese_font(instance, source, candidate_ruby);
                    uint64_t redirects = g_ruby_fallback_redirections.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    if (redirects <= 30 || redirects % 100 == 0) {
                        LT_LOGI("Ruby TMP fallback redirected count=%llu name=%s chars=%zu",
                                static_cast<unsigned long long>(redirects),
                                read_unity_object_name(instance).c_str(),
                                candidate_ruby.size());
                    }
                    {
                        RubyExpandedTranslationScope scope(instance);
                        ruby_unedited_fn(instance, replacement, ruby_unedited_info);
                    }
                    g_suppress_tmp_text_submission = true;
                    return replacement;
                }
            }
            replacement = apply_tmp_component_layout_markup(instance, replacement);
            std::string display_text;
            int32_t display_length = g_string_length(replacement);
            if (display_length >= 0 && display_length <= 1024 * 1024) {
                utf16_to_utf8(g_string_chars(replacement), display_length, &display_text);
            }
            if (extraction.track || display_text != source) extraction.translated(display_text);
            winrate_diagnostics::text(instance, display_text, trace_bottom, false);
            if (display_text.find("楔子事务所") != std::string::npos ||
                display_text.find("快速突刺") != std::string::npos ||
                display_text.find("闪光之枪") != std::string::npos ||
                display_text.find("替换奥提斯的技能") != std::string::npos ||
                display_text.find("连：黎明事务所") != std::string::npos ||
                source.find("楔子事务所") != std::string::npos ||
                source.find("WedgeOffice") != std::string::npos ||
                source.find("ComboWedgeDawn") != std::string::npos) {
                g_last_wedge_office_context_ns.store(
                        monotonic_time_ns(), std::memory_order_relaxed);
            } else if (display_text.find("W公司") != std::string::npos ||
                       display_text.find("整理要员") != std::string::npos ||
                       display_text.find("整理要員") != std::string::npos) {
                g_last_wedge_office_context_ns.store(0, std::memory_order_relaxed);
            }
            void *current_font = g_tmp_get_font == nullptr ? nullptr :
                    g_tmp_get_font(instance, g_tmp_get_font_info);
            bool already_chinese = current_font == g_tmp_font_asset ||
                    current_font == g_tmp_regular_font_asset;
            const bool egogift_name =
                    is_mirror_dungeon_gift_or_shop_name(component_name, parent_name);
            const bool mirror_reward_ui =
                    is_mirror_dungeon_reward_control(component_name, parent_name, display_text) ||
                    is_mirror_dungeon_reward_control(component_name, parent_name, source);
            const bool battle_skill_banner =
                    is_battle_skill_banner_control(component_name, parent_name);
            std::string current_font_name = current_font == nullptr ? std::string() :
                    read_unity_object_name(current_font);
            const bool general_ui_cjk = is_general_ui_cjk_font(current_font_name);
            void *current_shared_getter =
                    invoke_object_getter(g_tmp_get_shared_material_info, instance);
            void *current_inst_mat = read_tmp_font_material_field(instance);
            void *current_shared_mat = current_shared_getter != nullptr ?
                    current_shared_getter : current_inst_mat;
            const bool is_special_mat_control =
                    special_cjk_continuation ||
                    is_special_effect_tmp_material(current_shared_mat);
            const bool ending_prefill = ending_control && is_special_mat_control &&
                    !display_text.empty() && replacement != managed_text &&
                    is_translated_managed_string(replacement);
            const bool typewriter_progression = update_tmp_typewriter_progression(
                    instance, display_text, ending_control, ending_prefill);
            const bool is_ending_or_special_story =
                    component_name.find("EndingText") != std::string::npos ||
                    parent_name.find("LastVoiceAmbience") != std::string::npos;
            const bool allow_ellipsis_restoration =
                    !display_text.empty() &&
                    !local_translation &&
                    !story_ruby_input &&
                    !special_cjk_continuation &&
                    !(has_pre_state && pre_state.preserve_special_effect) &&
                    !is_special_mat_control &&
                    !battle_skill_banner &&
                    !is_ending_or_special_story &&
                    !(typewriter_progression && !egogift_name && !mirror_reward_ui);
            if (!allow_ellipsis_restoration &&
                trailing_ellipsis_prefix_length(display_text, nullptr) &&
                (typewriter_progression || is_ending_or_special_story || is_special_mat_control)) {
                uint64_t skips = g_typewriter_ellipsis_skips.fetch_add(
                        1, std::memory_order_relaxed) + 1;
                if (skips <= 20 || skips % 200 == 0) {
                    LT_LOGI("Skipped ellipsis restoration count=%llu instance=%p name=%s"
                            " typewriter=%d special=%d chars=%zu",
                            static_cast<unsigned long long>(skips), instance,
                            component_name.c_str(), typewriter_progression ? 1 : 0,
                            (is_ending_or_special_story || is_special_mat_control) ? 1 : 0,
                            count_visible_codepoints(display_text));
                }
            }
            std::string restored_full_text;
            if (allow_ellipsis_restoration &&
                restore_ellipsis_truncated_translation(
                        display_text, &restored_full_text, false)) {
                void *unabbreviated = new_managed_string(restored_full_text);
                if (unabbreviated != nullptr &&
                    remember_translation_owned_string(unabbreviated)) {
                    replacement = unabbreviated;
                    display_text = restored_full_text;
                }
            }
            if (battle_skill_banner) {
                std::string cached;
                const bool translated_title = replacement != managed_text ||
                        (trailing_ellipsis_prefix_length(display_text, nullptr) &&
                         is_translation_owned_string(replacement));
                prepare_skill_title(instance, display_text, translated_title, &cached);
                if (g_suppress_tmp_text_submission) return replacement;
                if (!cached.empty()) {
                    void *full = new_managed_string(cached);
                    if (full && remember_translation_owned_string(full)) {
                        replacement = full;
                        display_text = cached;
                    }
                }
            }
            if (has_pre_state && pre_state.banner_shifted)
                reset_banner_layout(instance, pre_state);
            bool translated = local_translation || story_ruby_input || is_translated_managed_string(replacement);
            if (source_kind == font350::Other && replacement != managed_text)
                diagnostic.begin(instance, font350::classify_tmp(display_text, component_name, parent_name),
                                 component_name, parent_name, source, has_pre_state, &display_text);
            const bool marked_before_style = translated;
            bool checked_glyphs = false;
            const bool loading_hint_title =
                    is_loading_screen_hint_title(display_text);
            const bool battle_winrate_label =
                    is_battle_winrate_control(component_name, parent_name, display_text);
            const bool regular_styled_control =
                    battle_skill_banner || loading_hint_title;
            const bool strip_synthetic_bold =
                    regular_styled_control || battle_winrate_label;
            if (!translated &&
                (special_cjk_continuation || typewriter_source_continuation)) {
                translated = true;
            }
            const bool detail_title = is_skill_detail_title_control(component_name, parent_name);
            const bool identity_skill_title = !translated && current_font != nullptr &&
                    !mirror_reward_ui &&
                    needs_identity_skill_title_style(source, display_text,
                            battle_skill_banner || detail_title, battle_winrate_label,
                            is_special_mat_control, has_japanese_kana);
            // The panel flattens translated titles to one line. Detect fallback
            // against the original face, including when the same TMP is reused.
            bool mixed_info_title = false;
            if (!translated && !is_special_mat_control && !display_text.empty() &&
                is_info_title_control(component_name, parent_name)) {
                void *original_font = already_chinese && has_pre_state ?
                        resolve_live_object(pre_state.font_weak_handle, pre_state.font) : current_font;
                ManagedObjectPin pin(original_font);
                mixed_info_title = pin.alive() && text_requires_chinese_primary_font(
                        original_font, strip_tmp_tags_for_glyph_preload(display_text));
            }
            // Keep both kinds of detail titles local to this component.
            const bool identity_detail_title = (detail_title && identity_skill_title) || mixed_info_title;
            const bool may_be_composed_cjk_ui =
                    egogift_name || mirror_reward_ui || battle_skill_banner ||
                    battle_winrate_label || general_ui_cjk || is_special_mat_control;
            bool promoted_egogift = false;
            if (!translated && !identity_detail_title && !already_chinese &&
                current_font != nullptr && may_be_composed_cjk_ui) {
                ManagedObjectPin font_pin(current_font);
                checked_glyphs = font_pin.alive();
                if (checked_glyphs &&
                    text_requires_chinese_primary_font(current_font, display_text)) {
                    // Some formatter/truncation paths compose the final Chinese
                    // display string after individual fields were translated.
                    // Promote the control so shared and simplified characters
                    // use the same primary Chinese font.
                    translated = true;
                    promoted_egogift = true;
                    if (!display_text.empty()) {
                        pthread_mutex_lock(&g_font_state_lock);
                        g_translated_managed_texts.insert(display_text);
                        pthread_mutex_unlock(&g_font_state_lock);
                    }
                    request_tmp_rebuild(instance);
                    uint64_t promotions = g_fallback_primary_promotions.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    if (promotions <= 40 || promotions % 250 == 0) {
                        LT_LOGI("TMP mixed fallback promoted instance=%p name=%s parent=%s"
                                " currentFont=%s chars=%zu reason=missing-cjk-glyph",
                                instance, component_name.c_str(), parent_name.c_str(),
                                current_font_name.c_str(),
                                count_visible_codepoints(display_text));
                    }
                }
            }
            if (diagnostic.tmp && font350::status_kind(diagnostic.kind)) {
                const char *route = status_match == limbus_status::Match::Translated ? "mapped" :
                                    status_label ? "chinese" : "fallback";
                diagnostic.status_summary = "route=" + std::string(route) +
                        " source=[" + font350::shape(source) + "] visible=[" +
                        font350::shape(display_text) + "] before=" + font350::face(current_font);
            } else if (diagnostic.tmp) {
                font350::trace(diagnostic.kind, "#%u %s style original=%.80s shared=%p local=%p output=%zu replaced=%d"
                        " marked=%d translated=%d tw=%d continuation=%d special=%d reward=%d"
                        " eligible=%d cn=%d glyphCheck=%d promoted=%d eventParagraph=%d mirrorPass=%d",
                        diagnostic.seq, font350::label(diagnostic.kind), current_font_name.c_str(),
                        current_shared_mat, current_inst_mat, display_text.size(), replacement != managed_text,
                        marked_before_style, translated, typewriter_progression, typewriter_source_continuation,
                        is_special_mat_control, mirror_reward_ui, may_be_composed_cjk_ui,
                        already_chinese, checked_glyphs, promoted_egogift, event_paragraph, mirror_pass);
            }
            const char *probe_kind = known_text_probe_kind(source);
            const char *tracked_kind =
                    is_tracked_mirror_result_control(
                            probe_kind, component_name, parent_name) ?
                    probe_kind : nullptr;
            if (probe_kind != nullptr) {
                LT_LOGI("Known text renderer kind=%s renderer=TMP instance=%p"
                        " name=%s parent=%s translated=%d source=%s result=%s",
                        probe_kind, instance, component_name.c_str(),
                        parent_name.c_str(), translated ? 1 : 0,
                        source.c_str(), display_text.c_str());
                log_known_text_probe(
                        probe_kind, "tmp-renderer", source, display_text,
                        translated, false, 0);
            }
            log_short_text_diagnostic(
                    "TMP", instance, managed_text, replacement, translated);
            if ((translated || identity_skill_title || mixed_info_title) && ensure_tmp_font() &&
                g_tmp_get_font != nullptr && g_tmp_set_font != nullptr) {
                // Also finalize when reusing a Chinese font and no rebuild is pending.
                sync_local_font = local_translation;
                const auto loading_hint = capture_loading_hint_style(instance, loading_hint_title);
                if (!already_chinese || (identity_detail_title && !has_pre_state)) {
                    TmpComponentState source_state =
                            capture_tmp_component_state(
                                    instance, current_font,
                                    count_visible_codepoints(source), skill_voice);
                    source_state.known_text_kind =
                            tracked_kind == nullptr ? std::string() : std::string(tracked_kind);
                    source_state.use_regular_title_font = regular_styled_control;
                    source_state.identity_detail_title = identity_detail_title;
                    source_state.use_battle_winrate_bold = battle_winrate_label;
                    source_state.preserve_source_outline = battle_winrate_label;
                    source_state.battle_winrate_text =
                            battle_winrate_label ? display_text : std::string();
                    pthread_mutex_lock(&g_font_state_lock);
                    auto saved_state = g_original_tmp_states.find(instance);
                    if (saved_state != g_original_tmp_states.end()) {
                        saved_state->second.use_regular_title_font = regular_styled_control;
                        saved_state->second.identity_detail_title = identity_detail_title;
                        saved_state->second.loading_hint = loading_hint;
                        saved_state->second.use_battle_winrate_bold = battle_winrate_label;
                        saved_state->second.preserve_source_outline = battle_winrate_label;
                        saved_state->second.preserve_special_effect =
                                source_state.preserve_special_effect;
                        saved_state->second.track_reward_label(tracked_kind);
                        saved_state->second.battle_winrate_text =
                                source_state.battle_winrate_text;
                        saved_state->second.source_material_style =
                                source_state.source_material_style;
                    }
                    pthread_mutex_unlock(&g_font_state_lock);
                    void *chinese_font = status_label ? g_tmp_font_asset : preferred_chinese_font(
                            source_state, component_name, parent_name);
                    diagnostic.target = chinese_font;
                    const bool ui_or_banner =
                            status_label || egogift_name || mirror_reward_ui || regular_styled_control ||
                            battle_winrate_label || is_general_ui_cjk_font(source_state.font_name);
                    if (current_font != nullptr && ui_or_banner) {
                        prepend_tmp_font_fallback(
                                current_font,
                                g_tmp_font_asset != nullptr ? g_tmp_font_asset : chinese_font);
                    }
                    if (ui_or_banner || identity_detail_title || source_state.preserve_special_effect) {
                        preload_cjk_glyphs(
                                chinese_font,
                                strip_tmp_tags_for_glyph_preload(display_text));
                    }
                    if (strip_synthetic_bold && source_state.has_font_style &&
                        (source_state.font_style & 1) != 0) {
                        invoke_int_setter(g_tmp_set_font_style_info, instance,
                                          source_state.font_style & ~1);
                    }
                    g_tmp_set_font(instance, chinese_font, g_tmp_set_font_info);
                    // Sync the first font switch after the setter, just like a complete
                    // translation. Never register partial strings as global translations.
                    sync_local_font = local_translation || ending_prefix;
                    // Rebuild UI/popup/shop and battle skill banner controls with
                    // ignoreActiveState=true so every character is resolved from
                    // the target Chinese font before the panel becomes visible.
                    if (ui_or_banner || identity_detail_title || promoted_egogift ||
                        source_state.preserve_special_effect) {
                        request_tmp_rebuild(instance);
                    }
                    // Every component receives its own Chinese material clone. The
                    // clone keeps the source control's face colour, outline and
                    // underlay instead of mutating the shared Chinese font asset.
                    ensure_translated_tmp_material(instance);
                    if (battle_winrate_label) {
                        log_battle_status_style_snapshot(
                                instance, source_state, source, display_text,
                                component_name, parent_name);
                    }
                    uint64_t switches = g_tmp_primary_font_switches.fetch_add(
                            1, std::memory_order_relaxed) + 1;
                    if (switches == 1 || switches % 500 == 0) {
                        // 周期日志会保留到较晚导出的诊断包，便于确认主字体切换确实发生。
                        LT_LOGI("TMP Chinese primary font switches=%llu font=%p kind=%s"
                                " sourceFont=%s name=%s parent=%s",
                                static_cast<unsigned long long>(switches), chinese_font,
                                chinese_font == g_tmp_regular_font_asset ? "regular" : "bold",
                                source_state.font_name.c_str(), component_name.c_str(),
                                parent_name.c_str());
                    }
                    if (egogift_name) {
                        uint64_t diagnostics = g_egogift_name_diagnostics.fetch_add(
                                1, std::memory_order_relaxed) + 1;
                        if (diagnostics <= 40) {
                            LT_LOGI("TMP gift name style instance=%p fontKind=%s"
                                    " sourceFont=%s sourceStyle=%d chars=%zu"
                                    " underlaySource=(%.3f,%.3f) name=%s parent=%s",
                                    instance,
                                    chinese_font == g_tmp_regular_font_asset ?
                                            "regular" : "bold",
                                    source_state.font_name.c_str(),
                                    source_state.font_style,
                                    count_visible_codepoints(source),
                                    source_state.source_material_style.underlay_offset_x,
                                    source_state.source_material_style.underlay_offset_y,
                                    component_name.c_str(), parent_name.c_str());
                        }
                    }
                } else {
                    pthread_mutex_lock(&g_font_state_lock);
                    auto saved_state = g_original_tmp_states.find(instance);
                    if (saved_state != g_original_tmp_states.end()) {
                        saved_state->second.use_regular_title_font = regular_styled_control;
                        saved_state->second.identity_detail_title = identity_detail_title;
                        saved_state->second.loading_hint = loading_hint;
                        saved_state->second.use_battle_winrate_bold = battle_winrate_label;
                        saved_state->second.preserve_source_outline = battle_winrate_label;
                        saved_state->second.track_reward_label(tracked_kind);
                        saved_state->second.battle_winrate_text =
                                battle_winrate_label ? display_text : std::string();
                    }
                    pthread_mutex_unlock(&g_font_state_lock);
                    TmpComponentState existing_state;
                    if (find_tmp_component_state(instance, &existing_state)) {
                        revalidate_tmp_special_effect_state(instance, &existing_state);
                        if (battle_winrate_label) {
                            log_battle_status_style_snapshot(
                                    instance, existing_state, source, display_text,
                                    component_name, parent_name);
                        }
                        void *expected_font = status_label ? g_tmp_font_asset : preferred_chinese_font(
                                existing_state, component_name, parent_name);
                        diagnostic.target = expected_font;
                        if (expected_font != nullptr && current_font != expected_font) {
                            g_tmp_set_font(instance, expected_font, g_tmp_set_font_info);
                            current_font = expected_font;
                        }
                        if (!strip_synthetic_bold && existing_state.has_font_style) {
                            invoke_int_setter(g_tmp_set_font_style_info, instance,
                                              existing_state.font_style);
                        }
                    }
                    if (strip_synthetic_bold) {
                        int32_t current_style = 0;
                        if (invoke_int_getter(g_tmp_get_font_style_info, instance, &current_style) &&
                            (current_style & 1) != 0) {
                            invoke_int_setter(g_tmp_set_font_style_info, instance,
                                              current_style & ~1);
                        }
                    }
                    if (strip_synthetic_bold || identity_detail_title) {
                        preload_cjk_glyphs(current_font, display_text);
                        request_tmp_rebuild(instance);
                    }
                    if (egogift_name || mirror_reward_ui) {
                        preload_cjk_glyphs(current_font, display_text);
                        request_tmp_rebuild(instance);
                        uint64_t diagnostics = g_egogift_name_diagnostics.fetch_add(
                                1, std::memory_order_relaxed) + 1;
                        if (diagnostics <= 40) {
                            LT_LOGI("TMP gift/reward already Chinese instance=%p fontKind=%s"
                                    " chars=%zu name=%s parent=%s",
                                    instance,
                                    current_font == g_tmp_regular_font_asset ?
                                            "regular" : "bold",
                                    count_visible_codepoints(source),
                                    component_name.c_str(), parent_name.c_str());
                        }
                    }
                    if (existing_state.preserve_special_effect) {
                        preload_lyric_cjk_glyphs_cached(
                                current_font,
                                strip_tmp_tags_for_glyph_preload(display_text));
                    }
                    ensure_translated_tmp_material(instance);
                }
            } else if (!translated) {
                restore_tmp_component_state(instance);
                if (is_battle_dialog_tmp(instance) && g_tmp_get_font != nullptr) {
                    void *post_font = g_tmp_get_font(instance, g_tmp_get_font_info);
                    if (post_font != nullptr &&
                        post_font != g_tmp_font_asset &&
                        post_font != g_tmp_regular_font_asset) {
                        void *post_mat = invoke_object_getter(
                                g_tmp_get_shared_material_info, instance);
                        void *post_tex = read_material_texture_property(post_mat, "_MainTex");
                        auto matches_cn_atlas = [&](void *cn_font) {
                            if (cn_font == nullptr) return false;
                            void *base = invoke_object_getter(g_tmp_font_get_material_info, cn_font);
                            return base != nullptr &&
                                   read_material_texture_property(base, "_MainTex") == post_tex;
                        };
                        if (post_tex != nullptr &&
                            (matches_cn_atlas(g_tmp_font_asset) ||
                             matches_cn_atlas(g_tmp_regular_font_asset))) {
                            void *orig_base = invoke_object_getter(
                                    g_tmp_font_get_material_info, post_font);
                            if (orig_base != nullptr && is_unity_object_alive(orig_base)) {
                                if (g_original_tmp_set_shared_material != nullptr &&
                                    g_tmp_set_shared_material_info != nullptr) {
                                    g_original_tmp_set_shared_material(
                                            instance, orig_base,
                                            g_tmp_set_shared_material_info);
                                }
                                set_tmp_component_font_material(instance, orig_base);
                            }
                        }
                    }
                }
            }
            winrate_diagnostics::submission(instance, "prepared");
            diagnostic.snapshot("prepared");
            // Keep the raw prefix in the progression cache. Expand only at the final
            // submission, after font selection, even for already translated strings.
            if (translated && component_name == "[Text]Serif" && parent_name == "rect_texts" &&
                (story_ruby_input || contains_ruby_markup(display_text))) {
                const bool partial = story_ruby_input && !complete_story_ruby;
                replacement = expand_story_ruby(instance, replacement, display_text, partial);
            }
            if (replacement != managed_text) {
                uint64_t hits = __atomic_add_fetch(&g_translation_hits, 1, __ATOMIC_RELAXED);
                if (hits == 1 || hits % 500 == 0) {
                    LT_LOGI("TMP translation hits=%llu", static_cast<unsigned long long>(hits));
                }
            }
        }
    }
    return replacement;
}

bool tmp_active_in_hierarchy(void *instance) {
    if (instance == nullptr || g_component_get_game_object_info == nullptr ||
        g_game_object_get_active_in_hierarchy_info == nullptr) {
        return false;
    }
    void *game_object = invoke_object_getter(g_component_get_game_object_info, instance);
    bool active = false;
    return invoke_bool_getter(
            g_game_object_get_active_in_hierarchy_info, game_object, &active) && active;
}

int32_t tmp_mesh_vertex_count(void *instance) {
    if (instance == nullptr || g_tmp_get_mesh_info == nullptr) return -1;
    void *mesh = invoke_object_getter(g_tmp_get_mesh_info, instance);
    if (mesh == nullptr) return -1;
    int32_t vertex_count = -1;
    invoke_int_getter(
            find_inherited_runtime_method(mesh, "get_vertexCount", 0),
            mesh, &vertex_count);
    return vertex_count;
}

struct MirrorRewardTarget {
    void *instance;
    uint64_t generation;
    std::string kind;
    bool retrying;
};

// A hide can be followed immediately by a show, with no intervening activation.
// Only inspect deactivations while a reward label has an outstanding retry.
std::atomic<bool> g_mirror_retry_pending{false};

MirrorRewardRetry *mirror_retry_locked(const MirrorRewardTarget &target) {
    auto saved = g_original_tmp_states.find(target.instance);
    if (saved == g_original_tmp_states.end() ||
        saved->second.owner_generation != target.generation ||
        saved->second.known_text_kind != target.kind) return nullptr;
    return &saved->second.mirror_retry;
}

void reset_mirror_retry(const MirrorRewardTarget &target) {
    pthread_mutex_lock(&g_font_state_lock);
    if (auto *retry = mirror_retry_locked(target)) *retry = {};
    pthread_mutex_unlock(&g_font_state_lock);
}

void resubmit_known_tmp_text_if_empty(const MirrorRewardTarget &target) {
    void *instance = target.instance;
    if (!g_tmp_get_text_value_info || !g_original_tmp_set_text_one || !g_tmp_set_text_one_info) return;
    void *current_text = invoke_object_getter(g_tmp_get_text_value_info, instance);
    const std::string text = read_managed_string_value(current_text);
    if (text.empty()) {
        reset_mirror_retry(target);
        return;
    }

    const int32_t before = tmp_mesh_vertex_count(instance);
    const int32_t expected = static_cast<int32_t>(count_visible_codepoints(text)) * 4;
    // Keep partial-glyph recovery and leave complete UGUI meshes and masks alone.
    if (before > 0 && before >= expected) {
        reset_mirror_retry(target);
        return;
    }
    void *font = g_tmp_get_font == nullptr ? nullptr :
            g_tmp_get_font(instance, g_tmp_get_font_info);
    pthread_mutex_lock(&g_font_state_lock);
    auto *retry = mirror_retry_locked(target);
    const bool valid = retry != nullptr;
    const bool submit = valid && retry->allow(text, font, before, monotonic_time_ns());
    pthread_mutex_unlock(&g_font_state_lock);
    if (!valid) return;
    g_mirror_retry_pending.store(true, std::memory_order_relaxed);

    static thread_local uint64_t submitted = 0, skipped = 0, failed = 0;
    if (submit) {
        ManagedObjectPin text_pin(current_text);
        if (!text_pin.held()) {
            reset_mirror_retry(target);
            return;
        }
        if (font) preload_cjk_glyphs(font, text);
        if (g_tmp_font_asset && font != g_tmp_font_asset) {
            preload_cjk_glyphs(g_tmp_font_asset, text);
        }
        g_original_tmp_set_text_one(instance, current_text, g_tmp_set_text_one_info);
        if (!force_tmp_mesh_update(instance)) ++failed;
        ++submitted;
        if (tmp_mesh_vertex_count(instance) != before) reset_mirror_retry(target);
    } else {
        ++skipped;
    }
    if (submitted + skipped == 1 || (submitted + skipped) % 256 == 0) {
        LT_LOGI("Mirror reward refresh submitted=%llu skipped=%llu meshCallFailed=%llu",
                static_cast<unsigned long long>(submitted),
                static_cast<unsigned long long>(skipped),
                static_cast<unsigned long long>(failed));
    }
}

void finalize_tmp_text(void *instance, void *managed_text, bool sync_local_font) {
    if (instance == nullptr || managed_text == nullptr) {
        return;
    }
    if (is_battle_lyric_tmp(instance)) {
        return;
    }
    winrate_diagnostics::submission(instance, "text-set");
    ego_probe::submitted(instance);
    const bool promoted_rebuild = has_pending_tmp_rebuild(instance);
    if (!sync_local_font && !is_translated_managed_string(managed_text) && !promoted_rebuild) {
        return;
    }
    TmpComponentState state;
    bool found_state = find_tmp_component_state(instance, &state);
    if (found_state && state.preserve_special_effect) {
        return;
    }
    if (found_state) {
        // 原始 setter 完成后只处理明确需要的标题例外；其余字号、换行、溢出和
        // 行距全部沿用游戏为该控件配置的原始值。
        apply_translated_tmp_style(instance, managed_text, state);
    }
    const std::string finalized_text = read_managed_string_value(managed_text);
    if (found_state && g_original_tmp_set_text && g_tmp_set_text_property_info &&
        is_battle_skill_banner_control(
                read_unity_object_name(instance), read_unity_parent_name(instance))) {
        float preferred = 0.f;
        invoke_float_getter(g_tmp_get_preferred_width_info, instance, &preferred);
        const auto plan = limbus_title::plan(finalized_text, preferred);
        if (plan.split != std::string::npos) {
            std::string wrapped = finalized_text;
            wrapped.insert(plan.split, "\n");
            void *value = new_managed_string(wrapped);
            if (value && remember_translation_owned_string(value)) {
                // One property write, never a search loop in the game's setter.
                invoke_bool_setter(g_tmp_set_auto_sizing_info, instance, false);
                invoke_bool_setter(g_tmp_set_word_wrapping_info, instance, false);
                invoke_int_setter(g_tmp_set_overflow_mode_info, instance, 0);
                invoke_float_setter(g_tmp_set_font_size_info, instance, plan.size);
                invoke_float_setter(g_tmp_set_line_spacing_info, instance, -8.f);
                const bool shifted = apply_two_line_title_margin(instance, state);
                g_original_tmp_set_text(instance, value, g_tmp_set_text_property_info);
                float width = 0.f;
                invoke_float_getter(g_tmp_get_preferred_width_info, instance, &width);
                const float size = limbus_title::fitted(plan.size, width);
                if (size < plan.size) invoke_float_setter(g_tmp_set_font_size_info, instance, size);
                force_tmp_mesh_update(instance);
                static std::atomic<uint64_t> logs{0};
                const auto hit = logs.fetch_add(1, std::memory_order_relaxed) + 1;
                if (hit <= 20 || hit % 100 == 0) {
                    bool wrapping = false;
                    const bool read = invoke_bool_getter(g_tmp_get_word_wrapping_info, instance, &wrapping);
                    LT_LOGI("[Skill363] two tmp=%p chars=%zu/%zu pref=%.1f splitWidth=%.1f"
                            " size=%.1f->%.1f shift=%d wrap=%d", instance,
                            count_visible_codepoints(finalized_text.substr(0, plan.split)),
                            count_visible_codepoints(finalized_text.substr(plan.split)),
                            preferred, width, plan.size, size, shifted, read ? int(wrapping) : -1);
                }
            }
        }
    }
    const char *probe_kind = known_text_probe_kind(finalized_text);
    const bool requested_rebuild = consume_tmp_rebuild_request(instance);
    if (requested_rebuild) {
        // Setting fontAsset alone does not guarantee that TMP discards the old
        // per-character run generated with the Japanese primary font. Rebuild
        // only controls that were promoted after observing a missing CJK glyph,
        // then immediately rebind the component-local Chinese material so the
        // rebuild cannot restore the font asset's shared material.
        force_tmp_mesh_update(instance);
        if (g_tmp_set_alpha_info != nullptr && g_tmp_get_alpha_info != nullptr) {
            // Reapplying TMP's existing alpha value also dirties the mesh. Keep
            // this in addition to ForceMeshUpdate because some trimmed builds
            // expose the method but defer the actual layout update.
            float alpha = 1.0f;
            if (invoke_float_getter(g_tmp_get_alpha_info, instance, &alpha)) {
                invoke_float_setter(g_tmp_set_alpha_info, instance, alpha);
            }
        }
        ensure_translated_tmp_material(instance);
        if (probe_kind != nullptr) {
            LT_LOGI("Known TMP mesh refresh kind=%s instance=%p requested=%d"
                    " name=%s parent=%s",
                    probe_kind, instance, requested_rebuild ? 1 : 0,
                    read_unity_object_name(instance).c_str(),
                    read_unity_parent_name(instance).c_str());
        }
    }
    // The formatter can rebuild submeshes after set_text, so refresh the
    // component's current per-submesh material list after the original setter.
    // Dynamic atlases can add a new submesh material after the setter returns.
    // Reapply the full list after every translated submission so one word cannot
    // render with an outline on only the glyphs that landed in the first atlas.
    sync_translated_tmp_materials(instance, true);
    winrate_diagnostics::submission(instance, "final");
    const bool tracked_mirror_result = false;
    if (g_string_length != nullptr && g_string_chars != nullptr && g_tmp_get_font != nullptr) {
        int32_t length = g_string_length(managed_text);
        std::string text;
        if (length >= 0 && length <= 4096 &&
            utf16_to_utf8(g_string_chars(managed_text), length, &text) &&
            text.find("食欲") != std::string::npos) {
            uint64_t diagnostics = g_food_title_diagnostics.fetch_add(
                    1, std::memory_order_relaxed) + 1;
            if (diagnostics <= 30) {
                void *font = g_tmp_get_font(instance, g_tmp_get_font_info);
                int32_t font_kind = font == g_tmp_regular_font_asset ? 2 :
                        (font == g_tmp_font_asset ? 1 : 0);
                float font_size = 0.0f;
                int32_t font_style = 0;
                ComponentRect rect = read_component_rect(
                        instance, g_tmp_get_rect_transform_info);
                invoke_float_getter(g_tmp_get_font_size_info, instance, &font_size);
                invoke_int_getter(g_tmp_get_font_style_info, instance, &font_style);
                void *materials = read_tmp_material_collection(instance);
                int32_t material_count = 0;
                read_collection_count(materials, &material_count);
                void *base_material = invoke_object_getter(
                        g_tmp_font_get_material_info, font);
                MaterialOutlineStyle material_style = read_material_outline(base_material);
                LT_LOGI("TMP food title diagnostic instance=%p name=%s parent=%s"
                        " fontKind=%d size=%.1f style=%d rect=%.1fx%.1f"
                        " materials=%d outline=%.4f dilate=%.4f",
                        instance, read_unity_object_name(instance).c_str(),
                        read_unity_parent_name(instance).c_str(), font_kind,
                        font_size, font_style, rect.width, rect.height,
                        material_count, material_style.width, material_style.face_dilate);
            }
        }
    }
    if (is_navigation_managed_text(managed_text)) {
        float alpha_before = -1.0f;
        invoke_float_getter(g_tmp_get_alpha_info, instance, &alpha_before);
        // 底部导航是常驻 TMP 控件，游戏在快速切页时偶尔会把共享网格的 alpha
        // 或网格刷新状态留在上一帧。标签文本已正确写入时，强制恢复可见并
        // 生成一次网格，避免个别按钮只剩图标。
        invoke_float_setter(g_tmp_set_alpha_info, instance, 1.0f);
        force_tmp_mesh_update(instance);
        uint64_t refreshes = g_navigation_refreshes.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (refreshes <= 30) {
            LT_LOGI("TMP navigation label refresh instance=%p name=%s parent=%s"
                    " alphaBefore=%.3f forceMesh=%d",
                    instance, read_unity_object_name(instance).c_str(),
                    read_unity_parent_name(instance).c_str(), alpha_before,
                    g_tmp_force_mesh_update_info != nullptr ? 1 : 0);
        }
    }
}

void apply_translated_ui_style(void *instance, void *managed_text,
                               const UiComponentState &state) {
    if (managed_text == nullptr || !state.has_font_size || state.font_size <= 0 ||
        g_string_length == nullptr || g_string_chars == nullptr) {
        return;
    }
    int32_t length = g_string_length(managed_text);
    std::string text;
    if (length < 0 || length > 1024 * 1024 ||
        !utf16_to_utf8(g_string_chars(managed_text), length, &text)) {
        return;
    }
    size_t visible_length = count_visible_codepoints(text);
    bool has_explicit_break = limbus_text_layout::has_explicit_break(text);
    ComponentRect rect = read_component_rect(instance, g_ui_get_rect_transform_info);
    bool single_line = limbus_text_layout::is_single_line(
            has_explicit_break, rect.valid, rect.height, static_cast<float>(state.font_size),
            state.has_horizontal_overflow, state.horizontal_overflow == 0);

    if (single_line) {
        // 旧 UI.Text 没有 TMP 的单行自动缩放。根据矩形宽度直接计算安全字号，
        // 然后关闭换行和裁切，保证横幅与页签不会只剩零碎笔画。
        float scale = 1.0f;
        if (rect.valid && visible_length > 0) {
            float estimated_width = static_cast<float>(visible_length * state.font_size);
            scale = std::min(1.0f, rect.width / std::max(1.0f, estimated_width));
        }
        int32_t safe_size = std::max(7, static_cast<int32_t>(
                static_cast<float>(state.font_size) * scale));
        invoke_bool_setter(g_ui_set_resize_best_fit_info, instance, false);
        invoke_int_setter(g_ui_set_font_size_info, instance, safe_size);
        invoke_int_setter(g_ui_set_horizontal_overflow_info, instance, 1);  // Overflow.
        invoke_int_setter(g_ui_set_vertical_overflow_info, instance, 1);    // Overflow.
        if (state.has_line_spacing) {
            invoke_float_setter(g_ui_set_line_spacing_info, instance,
                                std::max(1.0f, state.line_spacing));
        }
    } else {
        // 正文保留游戏原排版，避免为了塞进一屏而缩成难以阅读的小字。
        if (state.has_resize_best_fit) {
            invoke_bool_setter(
                    g_ui_set_resize_best_fit_info, instance, state.resize_best_fit);
        }
        if (state.has_resize_min_size) {
            invoke_int_setter(
                    g_ui_set_resize_min_size_info, instance, state.resize_min_size);
        }
        if (state.has_resize_max_size) {
            invoke_int_setter(
                    g_ui_set_resize_max_size_info, instance, state.resize_max_size);
        }
        if (state.has_horizontal_overflow) {
            invoke_int_setter(g_ui_set_horizontal_overflow_info, instance,
                              state.horizontal_overflow);
        }
        if (state.has_vertical_overflow) {
            invoke_int_setter(
                    g_ui_set_vertical_overflow_info, instance, state.vertical_overflow);
        }
        if (state.has_line_spacing) {
            invoke_float_setter(g_ui_set_line_spacing_info, instance, state.line_spacing);
        }
        invoke_int_setter(g_ui_set_font_size_info, instance, state.font_size);
    }
}

void *prepare_ui_text(void *instance, void *managed_text) {
    const std::string probe_source = read_managed_string_value(managed_text);
    const char *probe_kind = known_text_probe_kind(probe_source);
    void *replacement = translate_managed_string(managed_text);
    bool translated = replacement != nullptr && is_translated_managed_string(replacement);
    log_short_text_diagnostic("UI", instance, managed_text, replacement, translated);
    if (!translated) {
        log_known_text_probe(
                probe_kind, "ui-text-not-translated", probe_source,
                read_managed_string_value(replacement), false, false, 0);
        restore_ui_component_state(instance);
        return replacement;
    }
    ensure_tmp_font();
    if (instance == nullptr || g_ui_font == nullptr) {
        log_known_text_probe(
                probe_kind, "ui-text-font-unavailable", probe_source,
                read_managed_string_value(replacement), true, false, 0);
        return replacement;
    }
    void *current_font = invoke_object_getter(g_ui_get_font_info, instance);
    if (probe_kind != nullptr) {
        const std::string current_font_name =
                current_font == nullptr ? std::string() : read_unity_object_name(current_font);
        LT_LOGI("Known UI.Text font state kind=%s instance=%p name=%s parent=%s"
                " source=%s result=%s currentFont=%p currentFontName=%s"
                " targetFont=%p missingProbeGlyphs=%s",
                probe_kind, instance,
                read_unity_object_name(instance).c_str(),
                read_unity_parent_name(instance).c_str(),
                probe_source.c_str(),
                read_managed_string_value(replacement).c_str(),
                current_font, current_font_name.c_str(), g_ui_font,
                ui_font_missing_probe_glyphs(g_ui_font).c_str());
    }
    if (current_font != g_ui_font) {
        capture_ui_component_state(instance);
        invoke_object_setter(g_ui_set_font_info, instance, g_ui_font);
        uint64_t switches = g_ui_primary_font_switches.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (switches == 1 || switches % 500 == 0) {
            LT_LOGI("UI.Text Chinese primary font switches=%llu font=%p",
                    static_cast<unsigned long long>(switches), g_ui_font);
        }
    }
    log_known_text_probe(
            probe_kind, "ui-text-font-bound", probe_source,
            read_managed_string_value(replacement), true, false, 0);
    return replacement;
}

void finalize_ui_text(void *instance, void *managed_text) {
    if (instance == nullptr || managed_text == nullptr ||
        !is_translated_managed_string(managed_text)) {
        return;
    }
    UiComponentState state;
    if (find_ui_component_state(instance, &state)) {
        apply_translated_ui_style(instance, managed_text, state);
    }
}

/**
 * Refreshes user-reported TMP controls after their panel becomes active.
 * The direct mirror-dungeon exit path populates text while the panel is still
 * inactive, and TMP may not rebuild these meshes when it is subsequently shown.
 */
void refresh_known_tmp_text_targets(bool activating) {
    std::vector<MirrorRewardTarget> targets;
    pthread_mutex_lock(&g_font_state_lock);
    for (const auto &entry : g_original_tmp_states) {
        const TmpComponentState &state = entry.second;
        if (state.known_text_kind.empty() || (!activating && !state.mirror_retry.attempts) ||
            !resolve_live_object(state.instance_weak_handle, entry.first)) continue;
        targets.push_back({entry.first, state.owner_generation, state.known_text_kind,
                           state.mirror_retry.attempts != 0});
    }
    pthread_mutex_unlock(&g_font_state_lock);
    for (const auto &target : targets) {
        ManagedObjectPin instance_pin(target.instance);
        if (!instance_pin.alive()) continue;
        if (!tmp_active_in_hierarchy(target.instance)) {
            if (target.retrying) reset_mirror_retry(target);
        } else if (activating) {
            resubmit_known_tmp_text_if_empty(target);
        } else {
            g_mirror_retry_pending.store(true, std::memory_order_relaxed);
        }
    }
}

int32_t char_array_length(void *array) {
    int32_t count = -1;
    if (read_collection_count(array, &count) && count >= 0) return count;
    if (array == nullptr) return -1;
    // Il2CppArrayLayout on this 64-bit runtime is klass, monitor, bounds, max_length.
    int32_t *length = reinterpret_cast<int32_t *>(
            reinterpret_cast<unsigned char *>(array) + sizeof(void *) * 3);
    return length == nullptr ? -1 : *length;
}

void *managed_string_from_char_array(
        void *array, int32_t start, int32_t length) {
    const int32_t total = char_array_length(array);
    if (array == nullptr || start < 0 || length <= 0 || total < 0 ||
        start > total || length > total - start ||
        g_array_addr_with_size == nullptr || g_string_new_utf16 == nullptr) {
        return nullptr;
    }
    void *address = g_array_addr_with_size(
            array, static_cast<int32_t>(sizeof(uint16_t)), static_cast<uint32_t>(start));
    if (address == nullptr) {
        constexpr size_t kIl2CppArrayVectorOffset = sizeof(void *) * 4;
        address = reinterpret_cast<unsigned char *>(array) +
                kIl2CppArrayVectorOffset +
                static_cast<size_t>(start) * sizeof(uint16_t);
    }
    return g_string_new_utf16(
            reinterpret_cast<const uint16_t *>(address), length);
}

void invoke_tmp_char_text(
        void *instance, void *array, int32_t start, int32_t length,
        const void *method, tmp_set_text_fn original_char,
        tmp_set_text_range_fn original_range) {
    g_suppress_tmp_text_submission = false;
    extract366::Submission extraction(instance, "array");
    const int32_t total = char_array_length(array);
    if (total < 0) {
        if (!array) extraction.start({});
        if (original_range != nullptr) {
            original_range(instance, array, start, length, method);
        } else if (original_char != nullptr) {
            original_char(instance, array, method);
        }
        extraction.snapshot("array-pass", true);
        return;
    }
    const int32_t effective_start = original_range == nullptr ? 0 : start;
    const int32_t effective_length = original_range == nullptr ? total : length;
    void *managed_text = managed_string_from_char_array(
            array, effective_start, effective_length);
    if (managed_text == nullptr) {
        if (effective_length == 0) extraction.start({});
        if (original_range != nullptr) {
            original_range(instance, array, start, length, method);
        } else if (original_char != nullptr) {
            original_char(instance, array, method);
        }
        extraction.snapshot("array-pass", true);
        return;
    }
    ManagedObjectPin text_pin(managed_text);
    if (!text_pin.alive()) {
        if (original_range != nullptr) {
            original_range(instance, array, start, length, method);
        } else if (original_char != nullptr) {
            original_char(instance, array, method);
        }
        return;
    }
    const std::string source = read_managed_string_value(managed_text);
    const char *probe_kind = known_text_probe_kind(source);
    bool sync_local_font = false;
    font350::Submission diagnostic;
    void *replacement = prepare_tmp_text(instance, managed_text, sync_local_font, diagnostic, extraction);
    if (g_suppress_tmp_text_submission) {
        extraction.snapshot("suppressed", true);
        return;
    }
    if (replacement != managed_text && g_original_tmp_set_text_one != nullptr) {
        if (probe_kind != nullptr) {
            LT_LOGI("Known text renderer kind=%s renderer=TMP-char-array instance=%p"
                    " name=%s parent=%s translated=1 source=%s result=%s",
                    probe_kind, instance,
                    read_unity_object_name(instance).c_str(),
                    read_unity_parent_name(instance).c_str(),
                    source.c_str(), read_managed_string_value(replacement).c_str());
        }
        if (has_pending_tmp_rebuild(instance)) {
            void *empty = new_managed_string("");
            if (empty != nullptr) {
                g_original_tmp_set_text_one(instance, empty, g_tmp_set_text_one_info);
                extraction.snapshot("rebuild-clear");
            }
        }
        g_original_tmp_set_text_one(instance, replacement, g_tmp_set_text_one_info);
        diagnostic.snapshot("setter");
        extraction.snapshot("setter");
        finalize_tmp_text(instance, replacement, sync_local_font);
        diagnostic.snapshot("final");
        extraction.snapshot("final", true);
        return;
    }
    if (probe_kind != nullptr) {
        LT_LOGI("Known text renderer kind=%s renderer=TMP-char-array-pass-through"
                " instance=%p name=%s parent=%s source=%s",
                probe_kind, instance,
                read_unity_object_name(instance).c_str(),
                read_unity_parent_name(instance).c_str(), source.c_str());
    }
    if (original_range != nullptr) {
        original_range(instance, array, start, length, method);
    } else if (original_char != nullptr) {
        original_char(instance, array, method);
    }
    if (sync_local_font) finalize_tmp_text(instance, replacement, true);
    else ego_probe::submitted(instance);
    diagnostic.snapshot("array-final");
    extraction.snapshot("array-final", true);
    winrate_diagnostics::submission(instance, "array-set");
}

void replacement_tmp_set_text_chars(
        void *instance, void *array, const void *method) {
    invoke_tmp_char_text(
            instance, array, 0, char_array_length(array), method,
            g_original_tmp_set_text_chars, nullptr);
}

void replacement_tmp_set_char_array(
        void *instance, void *array, const void *method) {
    invoke_tmp_char_text(
            instance, array, 0, char_array_length(array), method,
            g_original_tmp_set_char_array, nullptr);
}

void replacement_tmp_set_text_chars_range(
        void *instance, void *array, int32_t start, int32_t length,
        const void *method) {
    invoke_tmp_char_text(
            instance, array, start, length, method,
            nullptr, g_original_tmp_set_text_chars_range);
}

void replacement_tmp_set_char_array_range(
        void *instance, void *array, int32_t start, int32_t length,
        const void *method) {
    invoke_tmp_char_text(
            instance, array, start, length, method,
            nullptr, g_original_tmp_set_char_array_range);
}

void replacement_game_object_set_active(
        void *instance, bool active, const void *method) {
    const bool refresh_after_activation =
            active && !g_refreshing_known_tmp_targets;
    if (refresh_after_activation) {
        g_refreshing_known_tmp_targets = true;
    }
    if (g_original_game_object_set_active != nullptr) {
        g_original_game_object_set_active(instance, active, method);
    }
    if (refresh_after_activation) {
        refresh_known_tmp_text_targets(true);
        g_refreshing_known_tmp_targets = false;
    } else if (!active && !g_refreshing_known_tmp_targets &&
               g_mirror_retry_pending.exchange(false, std::memory_order_relaxed)) {
        g_refreshing_known_tmp_targets = true;
        refresh_known_tmp_text_targets(false);
        g_refreshing_known_tmp_targets = false;
    }
    extract366::poll();
}

void replacement_tmp_set_text(void *instance, void *managed_text, const void *method) {
    g_suppress_tmp_text_submission = false;
    bool sync_local_font = false;
    font350::Submission diagnostic;
    extract366::Submission extraction(instance, "property");
    void *replacement = prepare_tmp_text(instance, managed_text, sync_local_font, diagnostic, extraction);
    if (g_suppress_tmp_text_submission) {
        extraction.snapshot("suppressed", true);
        return;
    }
    g_original_tmp_set_text(instance, replacement, method);
    diagnostic.snapshot("setter");
    extraction.snapshot("setter");
    finalize_tmp_text(instance, replacement, sync_local_font);
    diagnostic.snapshot("final");
    extraction.snapshot("final", true);
}

void replacement_tmp_set_text_one(void *instance, void *managed_text, const void *method) {
    g_suppress_tmp_text_submission = false;
    bool sync_local_font = false;
    font350::Submission diagnostic;
    extract366::Submission extraction(instance, "SetText");
    void *replacement = prepare_tmp_text(instance, managed_text, sync_local_font, diagnostic, extraction);
    if (g_suppress_tmp_text_submission) {
        extraction.snapshot("suppressed", true);
        return;
    }
    g_original_tmp_set_text_one(instance, replacement, method);
    diagnostic.snapshot("setter");
    extraction.snapshot("setter");
    finalize_tmp_text(instance, replacement, sync_local_font);
    diagnostic.snapshot("final");
    extraction.snapshot("final", true);
}

void replacement_ui_set_text(void *instance, void *managed_text, const void *method) {
    void *replacement = prepare_ui_text(instance, managed_text);
    g_original_ui_set_text(instance, replacement, method);
    finalize_ui_text(instance, replacement);
    extract366::alternate(instance, "UI.Text", managed_text, replacement);
}

/** Legacy TextMesh is observed only so the next fix targets the real renderer. */
void replacement_text_mesh_set_text(
        void *instance, void *managed_text, const void *method) {
    if (g_original_text_mesh_set_text != nullptr) {
        const std::string source = read_managed_string_value(managed_text);
        const char *probe_kind = known_text_probe_kind(source);
        if (probe_kind != nullptr) {
            LT_LOGI("Known text renderer kind=%s renderer=TextMesh instance=%p"
                    " name=%s parent=%s sourceChars=%zu",
                    probe_kind, instance,
                    read_unity_object_name(instance).c_str(),
                    read_unity_parent_name(instance).c_str(),
                    source.size());
            log_known_text_probe(
                    probe_kind, "textmesh-passthrough", source, source,
                    false, false, 0);
        }
        g_original_text_mesh_set_text(instance, managed_text, method);
        extract366::alternate(instance, "TextMesh", managed_text, managed_text);
    }
}

void replacement_text_data_set_load_local0(void *instance, const void *method) {
    if (g_original_text_data_set_load_local0 != nullptr) {
        g_original_text_data_set_load_local0(instance, method);
    }
    sync_text_data_set_battle_hints(instance, "TextDataSet.LoadLocal");
}

void replacement_text_data_set_load_local1(void *instance, void *arg0, const void *method) {
    if (g_original_text_data_set_load_local1 != nullptr) {
        g_original_text_data_set_load_local1(instance, arg0, method);
    }
    sync_text_data_set_battle_hints(instance, "TextDataSet.LoadLocal");
}

void replacement_text_data_set_load_remote0(void *instance, const void *method) {
    if (g_original_text_data_set_load_remote0 != nullptr) {
        g_original_text_data_set_load_remote0(instance, method);
    }
    sync_text_data_set_battle_hints(instance, "TextDataSet.LoadRemote");
}

void replacement_text_data_set_load_remote1(void *instance, void *arg0, const void *method) {
    if (g_original_text_data_set_load_remote1 != nullptr) {
        g_original_text_data_set_load_remote1(instance, arg0, method);
    }
    sync_text_data_set_battle_hints(instance, "TextDataSet.LoadRemote");
}

void *replacement_text_data_set_get_battle_hint(void *instance, const void *method) {
    void *result = g_original_text_data_set_get_battle_hint == nullptr ? nullptr :
            g_original_text_data_set_get_battle_hint(instance, method);
    if (instance != nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        g_last_text_data_set = instance;
        if (result != nullptr) g_battle_hint_list_instance = result;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (result != nullptr) {
        translate_battle_hint_collection(result, "BattleHint", "TextDataSet.get_BattleHint");
    }
    return result;
}

void *replacement_text_data_set_get_normal_battle_hint(void *instance, const void *method) {
    void *result = g_original_text_data_set_get_normal_battle_hint == nullptr ? nullptr :
            g_original_text_data_set_get_normal_battle_hint(instance, method);
    if (instance != nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        g_last_text_data_set = instance;
        if (result != nullptr) g_normal_battle_hint_list_instance = result;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (result != nullptr) {
        translate_battle_hint_collection(
                result, "BattleHint_NormalBattle", "TextDataSet.get_NormalBattleResultHint");
    }
    return result;
}

void *replacement_text_data_set_get_ab_battle_hint(void *instance, const void *method) {
    void *result = g_original_text_data_set_get_ab_battle_hint == nullptr ? nullptr :
            g_original_text_data_set_get_ab_battle_hint(instance, method);
    if (instance != nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        g_last_text_data_set = instance;
        if (result != nullptr) g_ab_battle_hint_list_instance = result;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (result != nullptr) {
        translate_battle_hint_collection(
                result, "BattleHint_AbnorBattle", "TextDataSet.get_AbBattleResultHint");
    }
    return result;
}

void *replacement_text_data_set_get_introduce_character(void *instance, const void *method) {
    void *result = g_original_text_data_set_get_introduce_character == nullptr ? nullptr :
            g_original_text_data_set_get_introduce_character(instance, method);
    if (instance != nullptr) {
        pthread_mutex_lock(&g_battle_hint_sync_lock);
        g_last_text_data_set = instance;
        if (result != nullptr) g_introduce_character_list_instance = result;
        pthread_mutex_unlock(&g_battle_hint_sync_lock);
    }
    if (result != nullptr) {
        translate_introduce_character_collection(result, "TextDataSet.get_IntroduceCharacter");
    }
    return result;
}

void *prepare_introduce_character_runtime_objects(void *instance, void *arg0, const char *trigger) {
    sync_text_data_set_battle_hints(nullptr, trigger);
    if (instance != nullptr) {
        translate_object_graph(instance);
    }
    if (arg0 != nullptr && reinterpret_cast<uintptr_t>(arg0) > 0x10000u) {
        void *arg0_klass = g_object_get_class == nullptr ? nullptr : g_object_get_class(arg0);
        const char *arg0_name =
                (arg0_klass != nullptr && g_class_get_name != nullptr) ?
                g_class_get_name(arg0_klass) : nullptr;
        if (arg0_name != nullptr && strcmp(arg0_name, "String") == 0) {
            void *translated = translate_managed_string(arg0);
            if (translated != nullptr) return translated;
            return arg0;
        }
        translate_object_graph(arg0);
    }
    return arg0;
}

void replacement_introduce_desc_start_print0(void *instance, const void *method) {
    prepare_introduce_character_runtime_objects(
            instance, nullptr, "StoryIntroduceCharacterDescription.StartPrint");
    if (g_original_introduce_desc_start_print0 != nullptr) {
        g_original_introduce_desc_start_print0(instance, method);
    }
}

void replacement_introduce_desc_start_print1(void *instance, void *arg0, const void *method) {
    void *effective_arg0 = prepare_introduce_character_runtime_objects(
            instance, arg0, "StoryIntroduceCharacterDescription.StartPrint(1)");
    if (g_original_introduce_desc_start_print1 != nullptr) {
        g_original_introduce_desc_start_print1(instance, effective_arg0, method);
    }
}

void replacement_introduce_effects_play_desc0(void *instance, const void *method) {
    prepare_introduce_character_runtime_objects(
            instance, nullptr, "StoryIntroduceCharacterEffects.PlayDescriptionText");
    if (g_original_introduce_effects_play_desc0 != nullptr) {
        g_original_introduce_effects_play_desc0(instance, method);
    }
}

void replacement_introduce_effects_play_desc1(void *instance, void *arg0, const void *method) {
    void *effective_arg0 = prepare_introduce_character_runtime_objects(
            instance, arg0, "StoryIntroduceCharacterEffects.PlayDescriptionText(1)");
    if (g_original_introduce_effects_play_desc1 != nullptr) {
        g_original_introduce_effects_play_desc1(instance, effective_arg0, method);
    }
}

void replacement_introduce_effects_play_intro0(void *instance, const void *method) {
    prepare_introduce_character_runtime_objects(
            instance, nullptr, "StoryIntroduceCharacterEffects.PlayIntroduceText");
    if (g_original_introduce_effects_play_intro0 != nullptr) {
        g_original_introduce_effects_play_intro0(instance, method);
    }
}

void replacement_introduce_effects_play_intro1(void *instance, void *arg0, const void *method) {
    void *effective_arg0 = prepare_introduce_character_runtime_objects(
            instance, arg0, "StoryIntroduceCharacterEffects.PlayIntroduceText(1)");
    if (g_original_introduce_effects_play_intro1 != nullptr) {
        g_original_introduce_effects_play_intro1(instance, effective_arg0, method);
    }
}

std::string identify_known_battle_hint_table_for_list(void *instance) {
    if (instance == nullptr) return {};
    std::string table;
    pthread_mutex_lock(&g_battle_hint_sync_lock);
    if (instance == g_battle_hint_list_instance) {
        table = "BattleHint";
    } else if (instance == g_normal_battle_hint_list_instance) {
        table = "BattleHint_NormalBattle";
    } else if (instance == g_ab_battle_hint_list_instance) {
        table = "BattleHint_AbnorBattle";
    }
    pthread_mutex_unlock(&g_battle_hint_sync_lock);
    return table;
}

void *replacement_json_data_list_get_random_text(void *instance, const void *method) {
    const std::string table = identify_known_battle_hint_table_for_list(instance);
    if (!table.empty()) {
        translate_battle_hint_collection(instance, table, "JsonDataList.GetRandomText");
    }
    void *raw = g_original_json_data_list_get_random_text == nullptr ? nullptr :
            g_original_json_data_list_get_random_text(instance, method);
    if (table.empty() || raw == nullptr) return raw;
    void *result = raw;
    if (!is_translated_managed_string(result) && !is_translation_owned_string(result)) {
        result = translate_managed_string(raw);
    }
    uint64_t hits = g_battle_hint_random_hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits <= 20 || hits % 20 == 0) {
        LT_LOGI("BattleHint GetRandomText count=%llu table=%s text=%s",
                static_cast<unsigned long long>(hits), table.c_str(),
                read_managed_string_value(result).c_str());
    }
    return result;
}

void log_loading_scene_hint_after_set(void *loading_scene_mgr) {
    if (loading_scene_mgr == nullptr || g_tmp_get_text_value_info == nullptr) return;
    static const char *const kHintTxtFields[] = {"_hintTxt", "hintTxt"};
    void *hint_txt = nullptr;
    if (!read_instance_object_field_by_names(loading_scene_mgr, kHintTxtFields, 2, &hint_txt) ||
        hint_txt == nullptr || !is_unity_object_alive(hint_txt)) {
        return;
    }
    void *current_text = invoke_object_getter(g_tmp_get_text_value_info, hint_txt);
    if (current_text != nullptr) {
        LT_LOGI("LoadingSceneManager.SetHintText applied text=%s",
                read_managed_string_value(current_text).c_str());
    }
}

void replacement_loading_set_hint_text0(void *instance, const void *method) {
    sync_text_data_set_battle_hints(nullptr, "LoadingSceneManager.SetHintText");
    if (g_original_loading_set_hint_text0 != nullptr) {
        g_original_loading_set_hint_text0(instance, method);
    }
    log_loading_scene_hint_after_set(instance);
}

void replacement_loading_set_hint_text1(void *instance, void *arg0, const void *method) {
    sync_text_data_set_battle_hints(nullptr, "LoadingSceneManager.SetHintText");
    if (g_original_loading_set_hint_text1 != nullptr) {
        g_original_loading_set_hint_text1(instance, arg0, method);
    }
    log_loading_scene_hint_after_set(instance);
}

void replacement_apply_battle_hints0(void *instance, const void *method) {
    sync_text_data_set_battle_hints(nullptr, "AskAfterDefeatBattlePopup.ApplyBattleHints");
    if (g_original_apply_battle_hints0 != nullptr) {
        g_original_apply_battle_hints0(instance, method);
    }
}

void replacement_apply_battle_hints1(void *instance, void *arg0, const void *method) {
    sync_text_data_set_battle_hints(nullptr, "AskAfterDefeatBattlePopup.ApplyBattleHints");
    if (g_original_apply_battle_hints1 != nullptr) {
        g_original_apply_battle_hints1(instance, arg0, method);
    }
}

void *replacement_bgm_lyrics_get_data(
        void *instance, void *key, int32_t vocal_id, int32_t *out_index,
        const void *method) {
    void *result = g_original_bgm_lyrics_get_data == nullptr ? nullptr :
            g_original_bgm_lyrics_get_data(
                    instance, key, vocal_id, out_index, method);
    if (result == nullptr) return nullptr;
    return translate_lyrics_managed_string(result);
}

void replacement_battle_lyrics_init(
        void *instance, void *managed_text, float duration, int32_t ground,
        bool upper, int32_t vocal_id, const void *method) {
    static const char *const kTmpFields[] = {"tmp"};

    void *tmp_before = read_named_object_field(instance, kTmpFields, 1);
    if (tmp_before != nullptr) {
        register_battle_lyric_tmp(tmp_before);
    }

    ensure_tmp_font();
    ensure_lyrics_style_presets_registered();
    void *localized_text = translate_lyrics_managed_string(managed_text);
    if (g_tmp_font_asset != nullptr && localized_text != nullptr) {
        const std::string plain = strip_tmp_tags_for_glyph_preload(
                read_managed_string_value(localized_text));
        if (contains_non_ascii_utf8(plain)) {
            preload_lyric_cjk_glyphs_cached(g_tmp_font_asset, plain);
        }
    }

    struct BattleLyricsInitGuard {
        bool prev = false;
        BattleLyricsInitGuard() : prev(g_in_battle_lyrics_init) {
            g_in_battle_lyrics_init = true;
        }
        ~BattleLyricsInitGuard() {
            g_in_battle_lyrics_init = prev;
        }
    } init_guard;

    if (g_original_battle_lyrics_init != nullptr) {
        g_original_battle_lyrics_init(
                instance, localized_text, duration, ground, upper, vocal_id, method);
    }

    void *tmp_after = read_named_object_field(instance, kTmpFields, 1);
    if (tmp_after == nullptr || !is_unity_object_alive(tmp_after)) return;
    register_battle_lyric_tmp(tmp_after);
    if (!ensure_tmp_font() || g_tmp_font_asset == nullptr) return;

    struct {
        int32_t lang;
        void *fontAsset;
        void *fontMaterial;
    } cur_fi = {-1, nullptr, nullptr};
    void *src_mat = nullptr;
    if (read_named_scalar_field(instance, "_curFontInfo", &cur_fi, sizeof(cur_fi)) &&
        reinterpret_cast<uintptr_t>(cur_fi.fontMaterial) > 0x10000 &&
        is_unity_object_alive(cur_fi.fontMaterial)) {
        src_mat = cur_fi.fontMaterial;
    }
    if (src_mat == nullptr) {
        src_mat = invoke_object_getter(g_tmp_get_shared_material_info, tmp_after);
    }
    if (!is_special_effect_tmp_material(src_mat)) {
        void *fallback_lyrics = find_lyrics_base_fallback_material(g_tmp_font_asset);
        if (fallback_lyrics != nullptr) src_mat = fallback_lyrics;
    }
    void *zh_base_mat = src_mat != nullptr ?
            get_or_create_special_chinese_material(src_mat, g_tmp_font_asset) :
            nullptr;
    if (zh_base_mat == nullptr) {
        zh_base_mat = find_lyrics_base_fallback_material(g_tmp_font_asset);
    }

    if (g_tmp_set_font != nullptr) {
        g_tmp_set_font(tmp_after, g_tmp_font_asset, g_tmp_set_font_info);
    }
    if (zh_base_mat != nullptr) {
        if (g_original_tmp_set_shared_material != nullptr &&
            g_tmp_set_shared_material_info != nullptr) {
            g_original_tmp_set_shared_material(
                    tmp_after, zh_base_mat, g_tmp_set_shared_material_info);
        }
        set_tmp_component_font_material(tmp_after, zh_base_mat);
    }

    static std::atomic<uint64_t> lyric_init_logs{0};
    uint64_t n = lyric_init_logs.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 12 || (n % 50 == 0)) {
        LT_LOGI("BattleLyrics Init n=%llu ctrl=%p tmp=%p srcMat=\"%s\" zhMat=%p(\"%s\") dur=%.2f vocal=%d",
                static_cast<unsigned long long>(n), instance, tmp_after,
                src_mat != nullptr && is_unity_object_alive(src_mat) ?
                        read_unity_object_name(src_mat).c_str() : "-",
                zh_base_mat,
                zh_base_mat != nullptr && is_unity_object_alive(zh_base_mat) ?
                        read_unity_object_name(zh_base_mat).c_str() : "-",
                duration, vocal_id);
    }
}

void replacement_battle_lyrics_create_presentation_material(
        void *instance, const void *method) {
    if (g_original_battle_lyrics_create_pres != nullptr) {
        g_original_battle_lyrics_create_pres(instance, method);
    }
    if (!ensure_tmp_font() || g_tmp_font_asset == nullptr) return;
    static const char *const kPresMatFields[] = {"_presentationMaterial"};
    static const char *const kTmpFields[] = {"tmp"};
    void *pres = read_named_object_field(instance, kPresMatFields, 1);
    void *tmp = read_named_object_field(instance, kTmpFields, 1);
    if (pres != nullptr && is_special_effect_tmp_material(pres)) {
        void *calibrated = get_or_create_special_chinese_material(pres, g_tmp_font_asset);
        if (calibrated != nullptr && calibrated != pres && tmp != nullptr) {
            if (g_original_tmp_set_shared_material != nullptr &&
                g_tmp_set_shared_material_info != nullptr) {
                g_original_tmp_set_shared_material(
                        tmp, calibrated, g_tmp_set_shared_material_info);
            }
            set_tmp_component_font_material(tmp, calibrated);
        }
    }
}

void replacement_battle_lyrics_set_presentation_dot(
        void *instance, float dot, const void *method) {
    if (g_original_battle_lyrics_set_dot != nullptr) {
        g_original_battle_lyrics_set_dot(instance, dot, method);
    }
    static const char *const kPresMatFields[] = {"_presentationMaterial"};
    void *pres = read_named_object_field(instance, kPresMatFields, 1);
    if (pres != nullptr) {
        void *clone = find_special_clone_for_source(pres);
        if (clone != nullptr && is_unity_object_alive(clone)) {
            InternalMaterialSyncGuard guard;
            write_material_float_property(clone, "_DotTexels", dot);
        }
    }
}

void replacement_battle_lyrics_reset_presentation_color(
        void *instance, const void *method) {
    if (g_original_battle_lyrics_reset_color != nullptr) {
        g_original_battle_lyrics_reset_color(instance, method);
    }
    static const char *const kTmpFields[] = {"tmp"};
    void *tmp = read_named_object_field(instance, kTmpFields, 1);
    if (tmp != nullptr && is_unity_object_alive(tmp)) {
        register_battle_lyric_tmp(tmp);
        ensure_translated_tmp_material(tmp);
    }
}

void replacement_tmp_set_text_string(void *instance, void *managed_text, bool sync_input,
                                     const void *method) {
    g_suppress_tmp_text_submission = false;
    bool sync_local_font = false;
    font350::Submission diagnostic;
    extract366::Submission extraction(instance, "SetTextString");
    void *replacement = prepare_tmp_text(instance, managed_text, sync_local_font, diagnostic, extraction);
    if (g_suppress_tmp_text_submission) {
        extraction.snapshot("suppressed", true);
        return;
    }
    g_original_tmp_set_text_string(instance, replacement, sync_input, method);
    diagnostic.snapshot("setter");
    extraction.snapshot("setter");
    finalize_tmp_text(instance, replacement, sync_local_font);
    diagnostic.snapshot("final");
    extraction.snapshot("final", true);
}

int32_t replacement_get_language(void *instance, const void *method) {
    uint32_t hits = g_language_hook_hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits <= 5 || hits % 5000 == 0) {
        LT_LOGI("Japanese language getter hit=%u source=LocalGameOptionData instance=%p method=%p",
                hits, instance, method);
    }
    return 2;  // LOCALIZE_LANGUAGE.JP
}

int32_t replacement_global_get_language(void *instance, const void *method) {
    uint32_t hits = g_language_hook_hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hits <= 5 || hits % 5000 == 0) {
        LT_LOGI("Japanese language getter hit=%u source=GlobalGameManager.Lang instance=%p method=%p",
                hits, instance, method);
    }
    return 2;  // LOCALIZE_LANGUAGE.JP
}

bool read_exact(FILE *file, void *buffer, size_t size) {
    return size == 0 || fread(buffer, 1, size, file) == size;
}

bool read_u32(FILE *file, uint32_t *value) {
    uint32_t encoded = 0;
    if (!read_exact(file, &encoded, sizeof(encoded))) return false;
    *value = ntohl(encoded);
    return true;
}

bool read_string(FILE *file, std::string *value) {
    uint32_t size = 0;
    if (!read_u32(file, &size) || size > kMaxStringBytes) return false;
    value->resize(size);
    return read_exact(file, size == 0 ? nullptr : &(*value)[0], size);
}

void rebuild_card_title_line_break_index() {
    g_card_title_line_breaks.clear();
    std::unordered_set<std::string> excluded;
    const auto add_variant = [&excluded](const std::string &flat, const std::string &title) {
        if (flat.empty()) return;
        auto result = g_card_title_line_breaks.emplace(flat, title);
        if (!result.second && result.first->second != title) excluded.insert(flat);
    };
    for (const auto &entry : g_context_index) {
        // 上下文键为 identity + 分隔符 + field + 分隔符 + 日文原文。
        const size_t separator = entry.first.find('\x1f');
        if (separator == std::string::npos ||
            entry.first.compare(separator + 1, 6, "title\x1f") != 0) continue;
        const auto &title = entry.second;
        if (title.find('\n') == std::string::npos) {
            excluded.insert(title);
            continue;
        }
        std::string flat = title;
        std::replace(flat.begin(), flat.end(), '\n', ' ');
        add_variant(flat, title);
        flat = title;
        flat.erase(std::remove(flat.begin(), flat.end(), '\n'), flat.end());
        add_variant(flat, title);
    }
    // 统一排除同名单行和分行冲突，结果与上下文遍历顺序无关。
    for (const auto &key : excluded) g_card_title_line_breaks.erase(key);
}

void rebuild_package_line_break_index(
        const std::unordered_map<std::string, std::string> &translations) {
    g_package_line_breaks.clear();
    std::unordered_set<std::string> ambiguous;
    const auto register_variant = [&ambiguous](const std::string &variant,
                                               const std::string &translation) {
        if (variant == translation || ambiguous.find(variant) != ambiguous.end()) return;
        auto existing = g_package_line_breaks.find(variant);
        if (existing == g_package_line_breaks.end()) {
            g_package_line_breaks.emplace(variant, translation);
        } else if (existing->second != translation) {
            // 展平形式有歧义时宁可保留游戏文本，也不能恢复成另一个人格的换行结构。
            g_package_line_breaks.erase(existing);
            ambiguous.insert(variant);
        }
    };
    for (const auto &entry : translations) {
        const std::string &source_jp = entry.first;
        const std::string &translation = entry.second;
        if (translation.find('\n') != std::string::npos) {
            std::string spaced = translation;
            std::replace(spaced.begin(), spaced.end(), '\n', ' ');
            register_variant(spaced, translation);
            std::string compact = translation;
            compact.erase(std::remove(compact.begin(), compact.end(), '\n'), compact.end());
            register_variant(compact, translation);
        }
        // 展平日文原文并建立回退索引，使得被 UI 压成单行显示的人格头衔与长词条能直接查到对应中文
        if (source_jp.find('\n') != std::string::npos && !translation.empty()) {
            std::string jp_spaced = source_jp;
            std::replace(jp_spaced.begin(), jp_spaced.end(), '\n', ' ');
            std::string zh_spaced = translation;
            std::replace(zh_spaced.begin(), zh_spaced.end(), '\n', ' ');
            if (g_index.find(jp_spaced) == g_index.end() &&
                g_fallback_index.find(jp_spaced) == g_fallback_index.end()) {
                g_fallback_index.emplace(std::move(jp_spaced), std::move(zh_spaced));
            }
            std::string jp_compact = source_jp;
            jp_compact.erase(std::remove(jp_compact.begin(), jp_compact.end(), '\n'), jp_compact.end());
            std::string zh_compact = translation;
            zh_compact.erase(std::remove(zh_compact.begin(), zh_compact.end(), '\n'), zh_compact.end());
            if (g_index.find(jp_compact) == g_index.end() &&
                g_fallback_index.find(jp_compact) == g_fallback_index.end()) {
                g_fallback_index.emplace(std::move(jp_compact), std::move(zh_compact));
            }
        }
    }
}

void rebuild_line_fragment_index(
        const std::unordered_map<std::string, std::string> &primary,
        const std::unordered_map<std::string, std::string> &fallback) {
    g_line_fragment_index.clear();
    std::unordered_set<std::string> ambiguous;
    std::unordered_set<std::string> primary_locked;

    auto register_fragment = [&](const std::string &raw_jp,
                                 const std::string &zh_part,
                                 bool is_primary) {
        if (raw_jp.empty() || zh_part.empty()) return;
        auto put_key = [&](const std::string &key) {
            if (key.empty() || count_utf8_codepoints(key) < 4 ||
                key == zh_part || ambiguous.find(key) != ambiguous.end()) {
                return;
            }
            if (!is_primary && primary_locked.find(key) != primary_locked.end()) {
                return;
            }
            auto existing = g_line_fragment_index.find(key);
            if (existing == g_line_fragment_index.end()) {
                g_line_fragment_index.emplace(key, zh_part);
                if (is_primary) primary_locked.insert(key);
            } else if (existing->second != zh_part) {
                g_line_fragment_index.erase(existing);
                primary_locked.erase(key);
                ambiguous.insert(key);
            }
        };
        put_key(raw_jp);
        std::string stripped;
        bool lead_e = false;
        bool trail_e = false;
        strip_fragment_ellipsis_and_space(raw_jp, &stripped, &lead_e, &trail_e);
        if ((lead_e || trail_e) && stripped != raw_jp) {
            put_key(stripped);
        }
    };

    auto ingest_map = [&](const std::unordered_map<std::string, std::string> &src_map,
                          bool is_primary) {
        std::vector<std::string> jp_lines;
        std::vector<std::string> zh_parts;
        for (const auto &entry : src_map) {
            if (entry.first.find('\n') == std::string::npos || entry.second.empty()) {
                continue;
            }
            // 先剥离整段外层 `<color=...>` 等显示标签，防止第 0 行或末行残留半截标签导致纯文本片段失配与字数比例失真。
            const std::string clean_jp = canonicalize_rich_text_for_lookup(entry.first);
            const std::string clean_zh = canonicalize_rich_text_for_lookup(entry.second);
            if (clean_jp.find('\n') == std::string::npos || clean_zh.empty()) {
                continue;
            }
            if (split_translation_into_line_segments(
                        clean_jp, clean_zh, &jp_lines, &zh_parts)) {
                const size_t n = jp_lines.size();
                for (size_t i = 0; i < n; ++i) {
                    register_fragment(jp_lines[i], zh_parts[i], is_primary);
                }
                // 部分演出会从 3 行及以上台词中截取连续子行块合并展示（如第 2~3 行）。
                if (n >= 3 && n <= 8) {
                    for (size_t i = 0; i < n; ++i) {
                        std::string sub_jp = jp_lines[i];
                        std::string sub_zh = zh_parts[i];
                        for (size_t j = i + 1; j < n; ++j) {
                            if (i == 0 && j + 1 == n) continue;
                            sub_jp.push_back('\n');
                            sub_jp.append(jp_lines[j]);
                            sub_zh.push_back('\n');
                            sub_zh.append(zh_parts[j]);
                            register_fragment(sub_jp, sub_zh, is_primary);
                        }
                    }
                }
            }
        }
    };
    ingest_map(primary, true);
    ingest_map(fallback, false);
}

bool load_index_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        LT_LOGW("Index file is not readable path=%s errno=%d", path, errno);
        return false;
    }
    unsigned char magic[sizeof(kIndexMagic)] = {};
    uint32_t schema = 0;
    uint32_t count = 0;
    uint32_t term_count = 0;
    uint32_t fallback_count = 0;
    uint32_t context_count = 0;
    uint32_t battle_hint_count = 0;
    uint32_t keyword_alias_count = 0;
    uint32_t keyword_name_count = 0;
    bool valid = read_exact(file, magic, sizeof(magic)) &&
                 memcmp(magic, kIndexMagic, sizeof(magic)) == 0 &&
                 read_u32(file, &schema) && schema == kIndexSchema &&
                 read_u32(file, &count) && count <= kMaxEntries &&
                 read_u32(file, &term_count) && term_count <= kMaxEntries &&
                 read_u32(file, &fallback_count) && fallback_count <= kMaxEntries &&
                 read_u32(file, &context_count) && context_count <= kMaxEntries &&
                 read_u32(file, &battle_hint_count) &&
                 battle_hint_count <= kMaxEntries &&
                 read_u32(file, &keyword_alias_count) &&
                 keyword_alias_count <= kMaxEntries &&
                 read_u32(file, &keyword_name_count) &&
                 keyword_name_count <= kMaxEntries;
    std::unordered_map<std::string, std::string> loaded;
    std::unordered_map<std::string, std::string> loaded_terms;
    std::unordered_map<std::string, std::string> loaded_fallback;
    std::unordered_map<std::string, std::string> loaded_context;
    std::unordered_map<std::string, std::string> loaded_battle_hint;
    std::unordered_map<std::string, std::string> loaded_keyword_aliases;
    std::unordered_map<std::string, std::string> loaded_keyword_names;
    if (valid) {
        loaded.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            std::string source;
            std::string translation;
            if (!read_string(file, &source) || !read_string(file, &translation) || source.empty()) {
                valid = false;
                break;
            }
            loaded[source] = translation;
        }
        loaded_terms.reserve(term_count);
        for (uint32_t i = 0; valid && i < term_count; ++i) {
            std::string source;
            std::string translation;
            if (!read_string(file, &source) || !read_string(file, &translation) || source.empty()) {
                valid = false;
                break;
            }
            loaded_terms[source] = translation;
        }
        loaded_fallback.reserve(fallback_count);
        for (uint32_t i = 0; valid && i < fallback_count; ++i) {
            std::string source;
            std::string translation;
            if (!read_string(file, &source) || !read_string(file, &translation) || source.empty()) {
                valid = false;
                break;
            }
            loaded_fallback[source] = translation;
        }
        loaded_context.reserve(context_count);
        for (uint32_t i = 0; valid && i < context_count; ++i) {
            std::string source;
            std::string translation;
            if (!read_string(file, &source) || !read_string(file, &translation) || source.empty()) {
                valid = false;
                break;
            }
            loaded_context[source] = translation;
        }
        loaded_battle_hint.reserve(battle_hint_count);
        for (uint32_t i = 0; valid && i < battle_hint_count; ++i) {
            std::string key;
            std::string translation;
            if (!read_string(file, &key) || !read_string(file, &translation) ||
                key.empty()) {
                valid = false;
                break;
            }
            loaded_battle_hint[key] = translation;
        }
        loaded_keyword_aliases.reserve(keyword_alias_count);
        for (uint32_t i = 0; valid && i < keyword_alias_count; ++i) {
            std::string keyword_id;
            std::string translation;
            if (!read_string(file, &keyword_id) ||
                !read_string(file, &translation) ||
                keyword_id.empty()) {
                valid = false;
                break;
            }
            loaded_keyword_aliases[keyword_id] = translation;
        }
        loaded_keyword_names.reserve(keyword_name_count);
        for (uint32_t i = 0; valid && i < keyword_name_count; ++i) {
            std::string source;
            std::string translation;
            if (!read_string(file, &source) ||
                !read_string(file, &translation) ||
                source.empty()) {
                valid = false;
                break;
            }
            loaded_keyword_names[source] = translation;
        }
    }
    fclose(file);
    if (!valid || loaded.size() != count || loaded_terms.size() != term_count ||
        loaded_fallback.size() != fallback_count || loaded_context.size() != context_count ||
        loaded_battle_hint.size() != battle_hint_count ||
        loaded_keyword_aliases.size() != keyword_alias_count ||
        loaded_keyword_names.size() != keyword_name_count) {
        LT_LOGW("Reject invalid translation index path=%s schema=%u "
                "declared=%u/%u/%u/%u/%u/%u/%u loaded=%zu/%zu/%zu/%zu/%zu/%zu/%zu",
                path, schema, count, term_count, fallback_count, context_count,
                battle_hint_count, keyword_alias_count, keyword_name_count,
                loaded.size(), loaded_terms.size(),
                loaded_fallback.size(), loaded_context.size(),
                loaded_battle_hint.size(), loaded_keyword_aliases.size(),
                loaded_keyword_names.size());
        return false;
    }
    g_index.swap(loaded);
    g_terms.swap(loaded_terms);
    g_fallback_index.swap(loaded_fallback);
    g_context_index.swap(loaded_context);
    for (const auto &entry : g_context_index)
        extract366::catalog.add(entry.first, entry.second);
    LT_LOGI("[Extract369] index keys=%zu", extract366::catalog.exact.size());
    g_skill_titles.clear();
    const std::string skill_key("@skill-title\x1f");
    for (auto it = g_context_index.begin(); it != g_context_index.end();) {
        if (it->first.compare(0, skill_key.size(), skill_key) != 0) {
            ++it;
            continue;
        }
        if (!it->second.empty() && it->first.substr(skill_key.size()) == it->second)
            g_skill_titles.insert(it->second);
        it = g_context_index.erase(it);
    }
    LT_LOGI("[Skill363] titles=%zu", g_skill_titles.size());
    extract_mirror_theme_titles(g_context_index);
    LT_LOGI("Mirror theme translated titles=%zu", g_mirror_theme_titles.size());
    g_subtitle_index.clear();
    for (const auto &entry : g_context_index) g_subtitle_index.add(entry.first, entry.second);
    LT_LOGI("Story subtitle aligned lines=%zu", g_subtitle_index.size());
    g_battle_hint_index.swap(loaded_battle_hint);
    g_keyword_alias_index.swap(loaded_keyword_aliases);
    g_keyword_name_index.swap(loaded_keyword_names);
    limbus_status::rebuild(g_chinese_status_names, g_keyword_alias_index, g_keyword_name_index,
            [](const std::string &name) {
                std::u16string chars;
                return !contains_japanese_kana(name) && utf8_to_utf16(name, &chars) &&
                       std::any_of(chars.begin(), chars.end(), is_cjk_display_character);
            });
    g_story_ruby_lines.clear();
    for (const auto *table : {&g_index, &g_fallback_index, &g_context_index}) {
        for (const auto &entry : *table) {
            if (entry.second.find('<') != std::string::npos && contains_ruby_markup(entry.second))
                g_story_ruby_lines.push_back(entry.second);
        }
    }
    std::sort(g_story_ruby_lines.begin(), g_story_ruby_lines.end());
    g_story_ruby_lines.erase(std::unique(g_story_ruby_lines.begin(), g_story_ruby_lines.end()),
                             g_story_ruby_lines.end());
    // 需在主表与回退表全部就位后再构建规范化及碎片派生索引。
    rebuild_rich_text_canonical_index();
    rebuild_package_line_break_index(g_index);
    rebuild_package_line_break_index(g_fallback_index);
    rebuild_card_title_line_break_index();
    rebuild_line_fragment_index(g_index, g_fallback_index);
    g_event_paragraphs.rebuild(g_context_index, g_index, g_fallback_index,
            [](const std::string &line) {
                std::u16string chars;
                return !contains_japanese_kana(line) && utf8_to_utf16(line, &chars) &&
                       std::any_of(chars.begin(), chars.end(), is_cjk_display_character);
            });
    LT_LOGI("Battle event translated paragraphs=%zu", g_event_paragraphs.size());
    rebuild_term_trie();
    rebuild_keyword_name_trie();
    LT_LOGI("Loaded Japanese full-text translation index entries=%zu terms=%zu fallback=%zu "
            "context=%zu battleHints=%zu keywordAliases=%zu keywordNames=%zu"
            " richTextCanonical=%zu lineBreaks=%zu lineFragments=%zu cardTitleBreaks=%zu path=%s",
            g_index.size(), g_terms.size(), g_fallback_index.size(),
            g_context_index.size(), g_battle_hint_index.size(),
            g_keyword_alias_index.size(),
            g_keyword_name_index.size(),
            g_rich_text_canonical_index.size(),
            g_package_line_breaks.size(),
            g_line_fragment_index.size(), g_card_title_line_breaks.size(), path);
    return true;
}

bool load_active_index() {
    FILE *pointer = fopen(g_active_pointer, "r");
    if (pointer == nullptr) {
        LT_LOGI("No active translation index pointer path=%s", g_active_pointer);
        return false;
    }
    char index_path[PATH_MAX] = {};
    bool valid = fgets(index_path, sizeof(index_path), pointer) != nullptr;
    fclose(pointer);
    if (!valid) {
        LT_LOGW("Active translation index pointer is empty path=%s", g_active_pointer);
        return false;
    }
    index_path[strcspn(index_path, "\r\n")] = 0;
    if (index_path[0] != '/') {
        LT_LOGW("Reject non-absolute translation index path=%s", index_path);
        return false;
    }
    return load_index_file(index_path);
}

class MappedElfResolver {
public:
    MappedElfResolver() : mapping_(MAP_FAILED), size_(0), base_(0), symbols_(nullptr),
                          symbol_count_(0), strings_(nullptr), strings_size_(0) {}

    ~MappedElfResolver() {
        if (mapping_ != MAP_FAILED) munmap(mapping_, size_);
    }

    bool open(const char *path) {
        FILE *maps = fopen("/proc/self/maps", "r");
        char line[PATH_MAX + 160] = {};
        while (maps != nullptr && fgets(line, sizeof(line), maps) != nullptr) {
            unsigned long start = 0;
            unsigned long offset = 1;
            if (strstr(line, path) != nullptr &&
                sscanf(line, "%lx-%*lx %*s %lx", &start, &offset) == 2 && offset == 0) {
                if (static_cast<uintptr_t>(start) > base_) {
                    base_ = static_cast<uintptr_t>(start);
                }
            }
        }
        if (maps != nullptr) fclose(maps);
        int fd = ::open(path, O_RDONLY | O_CLOEXEC);
        struct stat state = {};
        if (base_ == 0 || fd < 0 || fstat(fd, &state) != 0 || state.st_size <= 0) {
            if (fd >= 0) close(fd);
            return false;
        }
        size_ = static_cast<size_t>(state.st_size);
        mapping_ = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (mapping_ == MAP_FAILED || size_ < sizeof(Elf64_Ehdr)) return false;
        const Elf64_Ehdr *header = reinterpret_cast<const Elf64_Ehdr *>(mapping_);
        if (memcmp(header->e_ident, ELFMAG, SELFMAG) != 0 ||
            header->e_ident[EI_CLASS] != ELFCLASS64 || header->e_type != ET_DYN ||
            header->e_shentsize != sizeof(Elf64_Shdr) || header->e_shnum == 0 ||
            header->e_shoff > size_ ||
            header->e_shnum > (size_ - header->e_shoff) / sizeof(Elf64_Shdr)) return false;
        const Elf64_Shdr *sections = reinterpret_cast<const Elf64_Shdr *>(
                reinterpret_cast<const unsigned char *>(mapping_) + header->e_shoff);
        for (size_t i = 0; i < header->e_shnum; ++i) {
            const Elf64_Shdr &section = sections[i];
            if (section.sh_type != SHT_DYNSYM || section.sh_entsize != sizeof(Elf64_Sym) ||
                section.sh_link >= header->e_shnum || section.sh_offset > size_ ||
                section.sh_size > size_ - section.sh_offset) continue;
            const Elf64_Shdr &strings = sections[section.sh_link];
            if (strings.sh_type != SHT_STRTAB || strings.sh_offset > size_ ||
                strings.sh_size > size_ - strings.sh_offset) continue;
            symbols_ = reinterpret_cast<const Elf64_Sym *>(
                    reinterpret_cast<const unsigned char *>(mapping_) + section.sh_offset);
            symbol_count_ = section.sh_size / sizeof(Elf64_Sym);
            strings_ = reinterpret_cast<const char *>(mapping_) + strings.sh_offset;
            strings_size_ = strings.sh_size;
            return true;
        }
        return false;
    }

    template <typename T>
    T resolve(const char *name) const {
        for (size_t i = 0; i < symbol_count_; ++i) {
            const Elf64_Sym &symbol = symbols_[i];
            if (symbol.st_name >= strings_size_ || symbol.st_shndx == SHN_UNDEF) continue;
            if (strcmp(strings_ + symbol.st_name, name) == 0) {
                return reinterpret_cast<T>(base_ + symbol.st_value);
            }
        }
        return nullptr;
    }

    void **resolve_import_slot(const char *name) const {
        if (mapping_ == MAP_FAILED) return nullptr;
        const Elf64_Ehdr *header = reinterpret_cast<const Elf64_Ehdr *>(mapping_);
        const Elf64_Shdr *sections = reinterpret_cast<const Elf64_Shdr *>(
                reinterpret_cast<const unsigned char *>(mapping_) + header->e_shoff);
        for (size_t i = 0; i < header->e_shnum; ++i) {
            const Elf64_Shdr &relocations = sections[i];
            if (relocations.sh_type != SHT_RELA || relocations.sh_entsize != sizeof(Elf64_Rela) ||
                relocations.sh_link >= header->e_shnum || relocations.sh_offset > size_ ||
                relocations.sh_size > size_ - relocations.sh_offset) continue;
            const Elf64_Shdr &symbols = sections[relocations.sh_link];
            if (symbols.sh_type != SHT_DYNSYM || symbols.sh_entsize != sizeof(Elf64_Sym) ||
                symbols.sh_link >= header->e_shnum || symbols.sh_offset > size_ ||
                symbols.sh_size > size_ - symbols.sh_offset) continue;
            const Elf64_Shdr &strings = sections[symbols.sh_link];
            if (strings.sh_type != SHT_STRTAB || strings.sh_offset > size_ ||
                strings.sh_size > size_ - strings.sh_offset) continue;
            const Elf64_Rela *entries = reinterpret_cast<const Elf64_Rela *>(
                    reinterpret_cast<const unsigned char *>(mapping_) + relocations.sh_offset);
            const Elf64_Sym *symbol_table = reinterpret_cast<const Elf64_Sym *>(
                    reinterpret_cast<const unsigned char *>(mapping_) + symbols.sh_offset);
            const char *string_table = reinterpret_cast<const char *>(mapping_) + strings.sh_offset;
            size_t relocation_count = relocations.sh_size / sizeof(Elf64_Rela);
            size_t symbol_count = symbols.sh_size / sizeof(Elf64_Sym);
            for (size_t relocation = 0; relocation < relocation_count; ++relocation) {
                uint32_t type = ELF64_R_TYPE(entries[relocation].r_info);
                size_t symbol_index = ELF64_R_SYM(entries[relocation].r_info);
                if ((type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT) ||
                    symbol_index >= symbol_count || symbol_table[symbol_index].st_name >= strings.sh_size) {
                    continue;
                }
                if (strcmp(string_table + symbol_table[symbol_index].st_name, name) == 0) {
                    return reinterpret_cast<void **>(base_ + entries[relocation].r_offset);
                }
            }
        }
        return nullptr;
    }

private:
    void *mapping_;
    size_t size_;
    uintptr_t base_;
    const Elf64_Sym *symbols_;
    size_t symbol_count_;
    const char *strings_;
    size_t strings_size_;
};

template <typename Fn>
static bool install_method_info_hook(const void *method_info, void *replacement, Fn *original_out) {
    if (method_info == nullptr || replacement == nullptr || original_out == nullptr) {
        return false;
    }
    void *current_pointer = nullptr;
    memcpy(&current_pointer, method_info, sizeof(current_pointer));
    if (current_pointer == nullptr) {
        return false;
    }
    if (current_pointer == replacement) {
        return *original_out != nullptr;
    }
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size > 0) {
        uintptr_t addr = reinterpret_cast<uintptr_t>(method_info);
        uintptr_t page_start = addr & ~static_cast<uintptr_t>(page_size - 1);
        uintptr_t page_end = (addr + sizeof(void *) + static_cast<uintptr_t>(page_size - 1)) &
                ~static_cast<uintptr_t>(page_size - 1);
        mprotect(reinterpret_cast<void *>(page_start), page_end - page_start,
                 PROT_READ | PROT_WRITE);
    }
    *original_out = reinterpret_cast<Fn>(current_pointer);
    void *writable_slot = const_cast<void *>(method_info);
    memcpy(writable_slot, &replacement, sizeof(replacement));
    return true;
}

bool has_inline_hook_space_global(void *klass, void *pointer) {
    if (klass == nullptr || pointer == nullptr || g_class_get_methods == nullptr) return false;
#if defined(__aarch64__)
    // 若函数体在前 3 条指令内已返回，说明不足 16 字节，禁止 inline hook 以防覆写相邻方法入口。
    constexpr uint32_t kArm64RetInsn = 0xD65F03C0U;
    const auto *insns = reinterpret_cast<const uint32_t *>(pointer);
    if (insns[0] == kArm64RetInsn || insns[1] == kArm64RetInsn || insns[2] == kArm64RetInsn) {
        return false;
    }
#endif
    std::vector<uintptr_t> pointers;
    void *iterator = nullptr;
    const void *candidate = nullptr;
    while ((candidate = g_class_get_methods(klass, &iterator)) != nullptr) {
        void *candidate_pointer = nullptr;
        memcpy(&candidate_pointer, candidate, sizeof(candidate_pointer));
        if (candidate_pointer != nullptr) {
            pointers.push_back(reinterpret_cast<uintptr_t>(candidate_pointer));
        }
    }
    std::sort(pointers.begin(), pointers.end());
    pointers.erase(std::unique(pointers.begin(), pointers.end()), pointers.end());
    const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
    auto position = std::lower_bound(pointers.begin(), pointers.end(), address);
    return position != pointers.end() && *position == address &&
            (position + 1 == pointers.end() || *(position + 1) - address >= 16);
}

template <typename Fn>
bool install_il2cpp_method_hook_safe(
        void *klass, const void *method_info, void *replacement, Fn *original_out,
        const char *label) {
    if (klass == nullptr || method_info == nullptr || replacement == nullptr ||
        original_out == nullptr) {
        return false;
    }
    void *pointer = nullptr;
    memcpy(&pointer, method_info, sizeof(pointer));
    if (pointer == nullptr) return false;
    if (has_inline_hook_space_global(klass, pointer)) {
        MSHookFunction(pointer, replacement, reinterpret_cast<void **>(original_out));
        if (*original_out != nullptr) {
            LT_LOGI("Installed hook %s mode=inline ptr=%p orig=%p",
                    label == nullptr ? "-" : label, pointer,
                    reinterpret_cast<void *>(*original_out));
            return true;
        }
    }
    if (install_method_info_hook(method_info, replacement, original_out) &&
        *original_out != nullptr) {
        LT_LOGI("Installed hook %s mode=methodInfo info=%p ptr=%p orig=%p",
                label == nullptr ? "-" : label, method_info, pointer,
                reinterpret_cast<void *>(*original_out));
        return true;
    }
    LT_LOGW("Failed hook %s ptr=%p info=%p",
            label == nullptr ? "-" : label, pointer, method_info);
    return false;
}

void ensure_battle_hint_random_hook(void *list_obj) {
    if (list_obj == nullptr || g_object_get_class == nullptr || g_class_get_method == nullptr ||
        g_method_get_return_type == nullptr || g_type_get_name == nullptr ||
        g_il2cpp_free == nullptr) {
        return;
    }
    if (g_json_data_list_random_hook_attempted.exchange(true)) return;
    void *list_klass = g_object_get_class(list_obj);
    if (list_klass == nullptr) return;
    const char *klass_name =
            g_class_get_name == nullptr ? "-" : g_class_get_name(list_klass);
    const void *method = nullptr;
    int found_argc = -1;
    void *method_owner_klass = list_klass;
    for (void *cur = list_klass; cur != nullptr;
         cur = g_class_get_parent == nullptr ? nullptr : g_class_get_parent(cur)) {
        for (int argc = 0; argc <= 2; ++argc) {
            const void *candidate = g_class_get_method(cur, "GetRandomText", argc);
            if (candidate != nullptr) {
                method = candidate;
                found_argc = argc;
                method_owner_klass = cur;
                break;
            }
        }
        if (method != nullptr) break;
    }
    if (method == nullptr) {
        LT_LOGI("BattleHint collection klass=%p name=%s (no GetRandomText 0..2)",
                list_klass, klass_name == nullptr ? "-" : klass_name);
        return;
    }
    if (found_argc != 0) {
        LT_LOGI("BattleHint JsonDataList.GetRandomText klass=%s argc=%d (expected 0)",
                klass_name == nullptr ? "-" : klass_name, found_argc);
        return;
    }
    char *ret_name = g_type_get_name(g_method_get_return_type(method));
    const bool returns_string = ret_name != nullptr && strcmp(ret_name, "System.String") == 0;
    if (ret_name != nullptr) g_il2cpp_free(ret_name);
    if (!returns_string) {
        LT_LOGW("BattleHint JsonDataList.GetRandomText skipped non-string return klass=%s",
                klass_name == nullptr ? "-" : klass_name);
        return;
    }
    install_il2cpp_method_hook_safe(
            method_owner_klass, method,
            reinterpret_cast<void *>(replacement_json_data_list_get_random_text),
            &g_original_json_data_list_get_random_text,
            "JsonDataList.GetRandomText");
}


bool report_il2cpp_resolver(const MappedElfResolver &resolver, bool query_domain) {
    typedef void *(*domain_get_fn)();
    typedef const void **(*domain_get_assemblies_fn)(const void *, size_t *);
    typedef const void *(*assembly_get_image_fn)(const void *);
    typedef size_t (*image_get_class_count_fn)(const void *);
    typedef void *(*image_get_class_fn)(const void *, size_t);
    typedef const char *(*class_get_name_fn)(void *);
    typedef void *(*class_from_name_fn)(const void *, const char *, const char *);
    typedef const void *(*class_get_method_from_name_fn)(void *, const char *, int);
    typedef const void *(*class_get_methods_fn)(void *, void **);
    typedef const char *(*method_get_name_fn)(const void *);
    typedef uint32_t (*method_get_param_count_fn)(const void *);
    typedef const void *(*method_get_param_fn)(const void *, uint32_t);
    typedef const void *(*method_get_return_type_fn)(const void *);
    typedef char *(*type_get_name_fn)(const void *);
    typedef void (*il2cpp_free_fn)(void *);

    domain_get_fn domain_get = resolver.resolve<domain_get_fn>("il2cpp_domain_get");
    domain_get_assemblies_fn domain_get_assemblies =
            resolver.resolve<domain_get_assemblies_fn>("il2cpp_domain_get_assemblies");
    assembly_get_image_fn assembly_get_image =
            resolver.resolve<assembly_get_image_fn>("il2cpp_assembly_get_image");
    image_get_class_count_fn image_get_class_count =
            resolver.resolve<image_get_class_count_fn>("il2cpp_image_get_class_count");
    image_get_class_fn image_get_class =
            resolver.resolve<image_get_class_fn>("il2cpp_image_get_class");
    class_get_name_fn class_get_name =
            resolver.resolve<class_get_name_fn>("il2cpp_class_get_name");
    class_from_name_fn class_from_name =
            resolver.resolve<class_from_name_fn>("il2cpp_class_from_name");
    class_get_method_from_name_fn class_get_method_from_name =
            resolver.resolve<class_get_method_from_name_fn>("il2cpp_class_get_method_from_name");
    class_get_methods_fn class_get_methods =
            resolver.resolve<class_get_methods_fn>("il2cpp_class_get_methods");
    method_get_name_fn method_get_name =
            resolver.resolve<method_get_name_fn>("il2cpp_method_get_name");
    method_get_param_count_fn method_get_param_count =
            resolver.resolve<method_get_param_count_fn>("il2cpp_method_get_param_count");
    method_get_param_fn method_get_param =
            resolver.resolve<method_get_param_fn>("il2cpp_method_get_param");
    method_get_return_type_fn method_get_return_type =
            resolver.resolve<method_get_return_type_fn>("il2cpp_method_get_return_type");
    method_get_flags_fn method_get_flags =
            resolver.resolve<method_get_flags_fn>("il2cpp_method_get_flags");
    type_get_name_fn type_get_name = resolver.resolve<type_get_name_fn>("il2cpp_type_get_name");
    il2cpp_free_fn il2cpp_free = resolver.resolve<il2cpp_free_fn>("il2cpp_free");
    string_length_fn string_length = resolver.resolve<string_length_fn>("il2cpp_string_length");
    string_chars_fn string_chars = resolver.resolve<string_chars_fn>("il2cpp_string_chars");
    string_new_utf16_fn string_new_utf16 =
            resolver.resolve<string_new_utf16_fn>("il2cpp_string_new_utf16");
    array_addr_with_size_fn array_addr_with_size =
            resolver.resolve<array_addr_with_size_fn>("il2cpp_array_addr_with_size");
    gchandle_new_fn gchandle_new =
            resolver.resolve<gchandle_new_fn>("il2cpp_gchandle_new");
    gchandle_new_weakref_fn gchandle_new_weakref =
            resolver.resolve<gchandle_new_weakref_fn>("il2cpp_gchandle_new_weakref");
    gchandle_get_target_fn gchandle_get_target =
            resolver.resolve<gchandle_get_target_fn>("il2cpp_gchandle_get_target");
    gchandle_free_fn gchandle_free = resolver.resolve<gchandle_free_fn>("il2cpp_gchandle_free");
    runtime_invoke_fn runtime_invoke = resolver.resolve<runtime_invoke_fn>("il2cpp_runtime_invoke");
    object_get_class_fn object_get_class =
            resolver.resolve<object_get_class_fn>("il2cpp_object_get_class");
    object_unbox_fn object_unbox = resolver.resolve<object_unbox_fn>("il2cpp_object_unbox");
    class_get_parent_fn class_get_parent =
            resolver.resolve<class_get_parent_fn>("il2cpp_class_get_parent");
    class_get_fields_fn class_get_fields =
            resolver.resolve<class_get_fields_fn>("il2cpp_class_get_fields");
    field_get_name_fn field_get_name =
            resolver.resolve<field_get_name_fn>("il2cpp_field_get_name");
    field_get_type_fn field_get_type =
            resolver.resolve<field_get_type_fn>("il2cpp_field_get_type");
    field_get_value_fn field_get_value =
            resolver.resolve<field_get_value_fn>("il2cpp_field_get_value");
    field_set_value_fn field_set_value =
            resolver.resolve<field_set_value_fn>("il2cpp_field_set_value");
    field_static_get_value_fn field_static_get_value =
            resolver.resolve<field_static_get_value_fn>("il2cpp_field_static_get_value");
    field_get_flags_fn field_get_flags =
            resolver.resolve<field_get_flags_fn>("il2cpp_field_get_flags");
    class_get_type_fn class_get_type =
            resolver.resolve<class_get_type_fn>("il2cpp_class_get_type");
    type_get_object_fn type_get_object =
            resolver.resolve<type_get_object_fn>("il2cpp_type_get_object");
    class_from_type_fn class_from_type =
            resolver.resolve<class_from_type_fn>("il2cpp_class_from_type");
    class_is_valuetype_fn class_is_valuetype =
            resolver.resolve<class_is_valuetype_fn>("il2cpp_class_is_valuetype");
    class_is_enum_fn class_is_enum =
            resolver.resolve<class_is_enum_fn>("il2cpp_class_is_enum");
    if (domain_get == nullptr || domain_get_assemblies == nullptr || assembly_get_image == nullptr ||
        class_from_name == nullptr || class_get_method_from_name == nullptr) {
        LT_LOGW("IL2CPP exports missing domain=%p assemblies=%p image=%p class=%p method=%p",
                reinterpret_cast<void *>(domain_get), reinterpret_cast<void *>(domain_get_assemblies),
                reinterpret_cast<void *>(assembly_get_image), reinterpret_cast<void *>(class_from_name),
                reinterpret_cast<void *>(class_get_method_from_name));
        return false;
    }
    if (!query_domain) return false;
    void *domain = domain_get();
    size_t assembly_count = 0;
    const void **assemblies = domain == nullptr ? nullptr : domain_get_assemblies(domain, &assembly_count);
    if (assemblies == nullptr || assembly_count == 0) return false;
    const void *tmp_method = nullptr;
    const void *ui_method = nullptr;
    const void *text_mesh_method = nullptr;
    const void *game_object_set_active_method = nullptr;
    const void *tmp_set_font_method = nullptr;
    const void *tmp_get_font_method = nullptr;
    const void *create_tmp_font_method = nullptr;
    const void *create_dynamic_font_method = nullptr;
    const void *tmp_set_text_one_method = nullptr;
    const void *tmp_set_text_string_method = nullptr;
    const void *tmp_set_text_chars_method = nullptr;
    const void *tmp_set_text_chars_range_method = nullptr;
    const void *tmp_set_char_array_method = nullptr;
    const void *tmp_set_char_array_range_method = nullptr;
    void *tmp_text_class = nullptr;
    void *tmp_text_ugui_class = nullptr;
    void *tmp_text_3d_class = nullptr;
    void *custom_ruby_tmp_ugui_class = nullptr;
    void *ruby_tmp_ugui_class = nullptr;
    void *ruby_tmp_3d_class = nullptr;
    void *introduce_desc_class = nullptr;
    void *introduce_effects_class = nullptr;
    void *ui_text_class = nullptr;
    void *text_mesh_class = nullptr;
    void *game_object_class = nullptr;
    void *tmp_font_class = nullptr;
    void *unity_font_class = nullptr;
    void *unity_object_class = nullptr;
    void *component_class = nullptr;
    void *transform_class = nullptr;
    void *rect_transform_class = nullptr;
    void *material_class = nullptr;
    void *shader_class = nullptr;
    void *resources_class = nullptr;
    void *tmp_settings_class = nullptr;
    void *material_ref_mgr_class = nullptr;
    void *tmp_text_utilities_class = nullptr;
    void *shader_utilities_class = nullptr;
    void *battle_lyrics_class = nullptr;
    void *story_manager_class = nullptr;
    void *bgm_lyrics_list_class = nullptr;
    void *text_mat_setter_class = nullptr;
    void *battle_effect_mgr_class = nullptr;
    void *text_data_set_class = nullptr;
    void *text_data_manager_class = nullptr;
    void *loading_scene_manager_class = nullptr;
    void *ask_defeat_popup_class = nullptr;
    void *local_game_option_class = nullptr;
    void *global_game_manager_class = nullptr;
    const void *get_language_method = nullptr;
    const void *get_global_language_method = nullptr;
    struct AcquisitionTarget {
        std::string name;
        void *klass;
    };
    std::vector<AcquisitionTarget> acquisition_targets;
    std::unordered_set<void *> acquisition_classes;
    for (size_t i = 0; assemblies != nullptr && i < assembly_count; ++i) {
        const void *image = assembly_get_image(assemblies[i]);
        if (image == nullptr) continue;
        if (image_get_class_count != nullptr && image_get_class != nullptr &&
            class_get_name != nullptr) {
            size_t class_count = image_get_class_count(image);
            for (size_t class_index = 0; class_index < class_count; ++class_index) {
                void *klass = image_get_class(image, class_index);
                const char *name = klass == nullptr ? nullptr : class_get_name(klass);
                if (name != nullptr && strncmp(name, "TextData_", 9) == 0 &&
                    acquisition_classes.insert(klass).second) {
                    acquisition_targets.push_back({name, klass});
                }
                if (name != nullptr && strcmp(name, "BattleLyricsContoller") == 0) {
                    battle_lyrics_class = klass;
                } else if (name != nullptr && strcmp(name, "BgmLyricsJsonDataList") == 0) {
                    bgm_lyrics_list_class = klass;
                } else if (name != nullptr && strcmp(name, "TextMeshProMaterialSetter") == 0) {
                    text_mat_setter_class = klass;
                } else if (name != nullptr && strcmp(name, "TextDataSet") == 0) {
                    if (text_data_set_class == nullptr ||
                        (class_get_method_from_name != nullptr &&
                         class_get_method_from_name(klass, "get_BattleHint", 0) != nullptr)) {
                        text_data_set_class = klass;
                    }
                } else if (name != nullptr && strcmp(name, "TextDataManager") == 0) {
                    text_data_manager_class = klass;
                } else if (name != nullptr && strcmp(name, "LoadingSceneManager") == 0) {
                    if (loading_scene_manager_class == nullptr ||
                        (class_get_method_from_name != nullptr &&
                         class_get_method_from_name(klass, "SetHintText", 0) != nullptr)) {
                        loading_scene_manager_class = klass;
                    }
                } else if (name != nullptr && strcmp(name, "AskAfterDefeatBattlePopup") == 0) {
                    ask_defeat_popup_class = klass;
                } else if (name != nullptr &&
                           strcmp(name, "StoryIntroduceCharacterDescription") == 0) {
                    introduce_desc_class = klass;
                } else if (name != nullptr &&
                           strcmp(name, "StoryIntroduceCharacterEffects") == 0) {
                    introduce_effects_class = klass;
                } else if (name != nullptr &&
                           (strcmp(name, "OutterGradiantEffectController") == 0 ||
                            strcmp(name, "BattleEffectManager") == 0)) {
                    if (battle_effect_mgr_class == nullptr ||
                        (class_get_method_from_name != nullptr &&
                         class_get_method_from_name(
                                 klass, "ClearDialogMaterialAccent", 0) != nullptr)) {
                        battle_effect_mgr_class = klass;
                    }
                }
            }
        }
        if (story_manager_class == nullptr) {
            story_manager_class = class_from_name(image, "StorySystem", "StoryManager");
        }
        if (tmp_method == nullptr) {
            void *klass = class_from_name(image, "TMPro", "TMP_Text");
            if (klass != nullptr) {
                tmp_text_class = klass;
                tmp_method = class_get_method_from_name(klass, "set_text", 1);
            }
        }
        if (tmp_text_ugui_class == nullptr) {
            tmp_text_ugui_class =
                    class_from_name(image, "TMPro", "TextMeshProUGUI");
        }
        if (tmp_text_3d_class == nullptr) {
            tmp_text_3d_class =
                    class_from_name(image, "TMPro", "TextMeshPro");
        }
        if (custom_ruby_tmp_ugui_class == nullptr) {
            custom_ruby_tmp_ugui_class =
                    class_from_name(image, "TMPro", "CustomRubyTextMeshProUGUI");
        }
        if (ruby_tmp_ugui_class == nullptr) {
            ruby_tmp_ugui_class =
                    class_from_name(image, "TMPro", "RubyTextMeshProUGUI");
        }
        if (ruby_tmp_3d_class == nullptr) {
            ruby_tmp_3d_class =
                    class_from_name(image, "TMPro", "RubyTextMeshPro");
        }
        if (ui_method == nullptr) {
            void *klass = class_from_name(image, "UnityEngine.UI", "Text");
            if (klass != nullptr) {
                ui_text_class = klass;
                ui_method = class_get_method_from_name(klass, "set_text", 1);
            }
        }
        if (text_mesh_method == nullptr) {
            void *klass = class_from_name(image, "UnityEngine", "TextMesh");
            if (klass != nullptr) {
                text_mesh_class = klass;
                text_mesh_method = class_get_method_from_name(klass, "set_text", 1);
            }
        }
        if (game_object_set_active_method == nullptr) {
            void *klass = class_from_name(image, "UnityEngine", "GameObject");
            if (klass != nullptr) {
                game_object_class = klass;
                game_object_set_active_method =
                        class_get_method_from_name(klass, "SetActive", 1);
            }
        }
        if (tmp_font_class == nullptr) {
            tmp_font_class = class_from_name(image, "TMPro", "TMP_FontAsset");
        }
        if (unity_font_class == nullptr) {
            unity_font_class = class_from_name(image, "UnityEngine", "Font");
        }
        if (unity_object_class == nullptr) {
            unity_object_class = class_from_name(image, "UnityEngine", "Object");
        }
        if (component_class == nullptr) {
            component_class = class_from_name(image, "UnityEngine", "Component");
        }
        if (transform_class == nullptr) {
            transform_class = class_from_name(image, "UnityEngine", "Transform");
        }
        if (rect_transform_class == nullptr) {
            rect_transform_class = class_from_name(image, "UnityEngine", "RectTransform");
        }
        if (material_class == nullptr) {
            material_class = class_from_name(image, "UnityEngine", "Material");
        }
        if (shader_class == nullptr) {
            shader_class = class_from_name(image, "UnityEngine", "Shader");
        }
        if (resources_class == nullptr) {
            resources_class = class_from_name(image, "UnityEngine", "Resources");
        }
        if (tmp_settings_class == nullptr) {
            tmp_settings_class = class_from_name(image, "TMPro", "TMP_Settings");
        }
        if (material_ref_mgr_class == nullptr) {
            material_ref_mgr_class =
                    class_from_name(image, "TMPro", "MaterialReferenceManager");
        }
        if (tmp_text_utilities_class == nullptr) {
            tmp_text_utilities_class =
                    class_from_name(image, "TMPro", "TMP_TextUtilities");
        }
        if (shader_utilities_class == nullptr) {
            shader_utilities_class =
                    class_from_name(image, "TMPro", "ShaderUtilities");
        }
        if (get_language_method == nullptr) {
            void *klass = class_from_name(image, "LocalSave", "LocalGameOptionData");
            if (klass != nullptr) {
                local_game_option_class = klass;
                get_language_method = class_get_method_from_name(klass, "GetLanguage", 0);
            }
        }
        if (get_global_language_method == nullptr) {
            void *klass = class_from_name(image, "", "GlobalGameManager");
            if (klass != nullptr) {
                global_game_manager_class = klass;
                get_global_language_method = class_get_method_from_name(klass, "get_Lang", 0);
            }
        }
    }
    std::sort(acquisition_targets.begin(), acquisition_targets.end(),
              [](const AcquisitionTarget &left, const AcquisitionTarget &right) {
                  return left.name < right.name;
              });
    LT_LOGI("Discovered TextData formatter classes=%zu", acquisition_targets.size());
    void *tmp_pointer = nullptr;
    void *ui_pointer = nullptr;
    void *text_mesh_pointer = nullptr;
    void *game_object_set_active_pointer = nullptr;
    if (tmp_method != nullptr) memcpy(&tmp_pointer, tmp_method, sizeof(tmp_pointer));
    if (ui_method != nullptr) memcpy(&ui_pointer, ui_method, sizeof(ui_pointer));
    if (text_mesh_method != nullptr) {
        memcpy(&text_mesh_pointer, text_mesh_method, sizeof(text_mesh_pointer));
    }
    if (game_object_set_active_method != nullptr) {
        memcpy(&game_object_set_active_pointer, game_object_set_active_method,
               sizeof(game_object_set_active_pointer));
    }
    LT_LOGI("IL2CPP diagnostic assemblies=%zu TMP_Text.set_text info=%p pointer=%p"
            " UI.Text.set_text info=%p pointer=%p"
            " TextMesh.set_text info=%p pointer=%p"
            " GameObject.SetActive info=%p pointer=%p indexEntries=%zu",
            assembly_count, tmp_method, tmp_pointer, ui_method, ui_pointer,
            text_mesh_method, text_mesh_pointer, game_object_set_active_method,
            game_object_set_active_pointer, g_index.size());
    auto has_inline_hook_space_probe = [&](void *klass, void *pointer) {
        if (klass == nullptr || pointer == nullptr || class_get_methods == nullptr) {
            return false;
        }
        std::vector<uintptr_t> pointers;
        void *iterator = nullptr;
        const void *candidate = nullptr;
        while ((candidate = class_get_methods(klass, &iterator)) != nullptr) {
            void *candidate_pointer = nullptr;
            memcpy(&candidate_pointer, candidate, sizeof(candidate_pointer));
            if (candidate_pointer != nullptr) {
                pointers.push_back(reinterpret_cast<uintptr_t>(candidate_pointer));
            }
        }
        std::sort(pointers.begin(), pointers.end());
        pointers.erase(std::unique(pointers.begin(), pointers.end()), pointers.end());
        const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
        auto position = std::lower_bound(pointers.begin(), pointers.end(), address);
        return position != pointers.end() && *position == address &&
                (position + 1 == pointers.end() || *(position + 1) - address >= 16);
    };
    if (class_get_methods != nullptr && method_get_name != nullptr &&
        method_get_param_count != nullptr && method_get_param != nullptr &&
        type_get_name != nullptr && il2cpp_free != nullptr) {
        struct TargetClass { const char *label; void *klass; };
        TargetClass targets[] = {
                {"TMP_Text", tmp_text_class},
                {"TextMeshProUGUI", tmp_text_ugui_class},
                {"TextMeshPro", tmp_text_3d_class},
                {"TMP_FontAsset", tmp_font_class},
                {"UnityEngine.Font", unity_font_class},
                {"UnityEngine.TextMesh", text_mesh_class},
                {"UnityEngine.GameObject", game_object_class},
        };
        const char *interesting[] = {
                "set_font", "get_font", "CreateFontAsset", "CreateDynamicFontFromOSFont",
                "SetText", "SetCharArray", "get_material", "get_materials",
                "get_materialArray", "get_MaterialArray", "get_fontMaterial",
                "get_fontMaterials", "get_fontSharedMaterial",
                "get_fontSharedMaterials", "get_fontStyle", "set_fontStyle",
                "HasCharacter", "TryAddCharacters", "TryAddCharacterInternal",
                "ForceMeshUpdate", "UpdateGeometry", "UpdateVertexData",
                "OnPreRenderCanvas", "Rebuild", "PopulateText",
                "GenerateTextMesh", "UpdateMesh", "InternalUpdate"
        };
        for (const TargetClass &target : targets) {
            void *iterator = nullptr;
            const void *method = nullptr;
            while (target.klass != nullptr && (method = class_get_methods(target.klass, &iterator)) != nullptr) {
                const char *method_name = method_get_name(method);
                bool matched = false;
                for (const char *name : interesting) {
                    if (method_name != nullptr && strcmp(method_name, name) == 0) matched = true;
                }
                if (!matched) continue;
                uint32_t parameter_count = method_get_param_count(method);
                std::string signature;
                for (uint32_t parameter = 0; parameter < parameter_count; ++parameter) {
                    char *type_name = type_get_name(method_get_param(method, parameter));
                    if (parameter > 0) signature += ",";
                    signature += type_name == nullptr ? "?" : type_name;
                    if (type_name != nullptr) il2cpp_free(type_name);
                }
                void *pointer = nullptr;
                memcpy(&pointer, method, sizeof(pointer));
                LT_LOGI("IL2CPP method inventory class=%s method=%s params=(%s)"
                        " info=%p pointer=%p hookSpace=%d",
                        target.label, method_name, signature.c_str(), method, pointer,
                        target.klass != nullptr && pointer != nullptr &&
                        has_inline_hook_space_probe(target.klass, pointer) ? 1 : 0);
                if (target.klass == tmp_font_class && strcmp(method_name, "CreateFontAsset") == 0 &&
                    signature.find("System.String,") == 0 && parameter_count == 9) {
                    create_tmp_font_method = method;
                }
                if (target.klass == unity_font_class &&
                    strcmp(method_name, "CreateDynamicFontFromOSFont") == 0 &&
                    signature == "System.String,System.Int32") {
                    create_dynamic_font_method = method;
                }
                if (target.klass == tmp_text_class && strcmp(method_name, "SetText") == 0 &&
                    signature == "System.String") {
                    tmp_set_text_one_method = method;
                }
                if (target.klass == tmp_text_class && strcmp(method_name, "SetText") == 0 &&
                    signature == "System.String,System.Boolean") {
                    tmp_set_text_string_method = method;
                }
                if (target.klass == tmp_text_class && strcmp(method_name, "SetText") == 0 &&
                    signature == "System.Char[]") {
                    tmp_set_text_chars_method = method;
                }
                if (target.klass == tmp_text_class && strcmp(method_name, "SetText") == 0 &&
                    signature == "System.Char[],System.Int32,System.Int32") {
                    tmp_set_text_chars_range_method = method;
                }
                if (target.klass == tmp_text_class &&
                    strcmp(method_name, "SetCharArray") == 0 &&
                    signature == "System.Char[]") {
                    tmp_set_char_array_method = method;
                }
                if (target.klass == tmp_text_class &&
                    strcmp(method_name, "SetCharArray") == 0 &&
                    signature == "System.Char[],System.Int32,System.Int32") {
                    tmp_set_char_array_range_method = method;
                }
            }
        }
    }
    if (tmp_text_class != nullptr) {
        tmp_set_font_method = class_get_method_from_name(tmp_text_class, "set_font", 1);
        tmp_get_font_method = class_get_method_from_name(tmp_text_class, "get_font", 0);
    }
    auto find_method_by_signature = [&](void *klass, const char *expected_name,
                                        const char *expected_signature) -> const void * {
        if (klass == nullptr || class_get_methods == nullptr || method_get_name == nullptr ||
            method_get_param_count == nullptr || method_get_param == nullptr ||
            type_get_name == nullptr || il2cpp_free == nullptr) {
            return nullptr;
        }
        void *iterator = nullptr;
        const void *method = nullptr;
        while ((method = class_get_methods(klass, &iterator)) != nullptr) {
            const char *method_name = method_get_name(method);
            if (method_name == nullptr || strcmp(method_name, expected_name) != 0) continue;
            std::string signature;
            uint32_t parameter_count = method_get_param_count(method);
            for (uint32_t parameter = 0; parameter < parameter_count; ++parameter) {
                char *type_name = type_get_name(method_get_param(method, parameter));
                if (parameter > 0) signature += ",";
                signature += type_name == nullptr ? "?" : type_name;
                if (type_name != nullptr) il2cpp_free(type_name);
            }
            if (signature == expected_signature) return method;
        }
        return nullptr;
    };
    auto find_inherited_method = [&](void *klass, const char *method_name,
                                     int32_t argument_count) -> const void * {
        if (method_name == nullptr || class_get_method_from_name == nullptr) {
            return nullptr;
        }
        for (int32_t depth = 0; klass != nullptr && depth < 16; ++depth) {
            const void *method =
                    class_get_method_from_name(klass, method_name, argument_count);
            if (method != nullptr) return method;
            if (class_get_parent == nullptr) break;
            klass = class_get_parent(klass);
        }
        return nullptr;
    };
    const void *ui_font_has_character_method = find_method_by_signature(
            unity_font_class, "HasCharacter", "System.Char");
    if (ui_font_has_character_method == nullptr && unity_font_class != nullptr) {
        ui_font_has_character_method =
                class_get_method_from_name(unity_font_class, "HasCharacter", 1);
    }
    const void *tmp_font_try_add_characters_method = find_method_by_signature(
            tmp_font_class, "TryAddCharacters",
            "System.String,System.Boolean");
    const void *tmp_get_font_material_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontMaterial", 0);
    const void *tmp_set_font_material_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontMaterial", 1);
    const void *tmp_font_get_material_method = tmp_font_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_font_class, "get_material", 0);
    const void *tmp_font_get_materials_method = tmp_font_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_font_class, "get_materials", 0);
    const void *tmp_font_has_character_method = tmp_font_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_font_class, "HasCharacter", 1);
    const void *tmp_get_font_materials_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontMaterials", 0);
    if (tmp_get_font_materials_method == nullptr && tmp_text_class != nullptr) {
        tmp_get_font_materials_method = class_get_method_from_name(
                tmp_text_class, "get_fontSharedMaterials", 0);
    }
    const void *tmp_get_shared_material_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontSharedMaterial", 0);
    const void *tmp_set_shared_material_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontSharedMaterial", 1);
    const void *tmp_get_line_spacing_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_lineSpacing", 0);
    const void *tmp_set_line_spacing_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_lineSpacing", 1);
    const void *tmp_get_font_size_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontSize", 0);
    const void *tmp_set_font_size_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontSize", 1);
    const void *tmp_get_font_size_min_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontSizeMin", 0);
    const void *tmp_set_font_size_min_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontSizeMin", 1);
    const void *tmp_get_font_size_max_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontSizeMax", 0);
    const void *tmp_set_font_size_max_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontSizeMax", 1);
    const void *tmp_get_auto_sizing_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_enableAutoSizing", 0);
    const void *tmp_set_auto_sizing_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_enableAutoSizing", 1);
    const void *tmp_get_word_wrapping_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_enableWordWrapping", 0);
    const void *tmp_set_word_wrapping_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_enableWordWrapping", 1);
    const void *tmp_get_overflow_mode_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_overflowMode", 0);
    const void *tmp_set_overflow_mode_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_overflowMode", 1);
    const void *tmp_get_font_style_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_fontStyle", 0);
    const void *tmp_set_font_style_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_fontStyle", 1);
    const void *tmp_get_alignment_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_alignment", 0);
    const void *tmp_set_alignment_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_alignment", 1);
    const void *tmp_get_margin_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_margin", 0);
    const void *tmp_set_margin_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_margin", 1);
    const void *tmp_get_alpha_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_alpha", 0);
    const void *tmp_set_alpha_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_alpha", 1);
    const void *tmp_set_max_visible_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_maxVisibleCharacters", 1);
    const void *tmp_set_first_visible_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "set_firstVisibleCharacter", 1);
    const void *tmp_get_text_color_method = find_inherited_method(
            tmp_text_class, "get_color", 0);
    const void *tmp_set_text_color_method = find_inherited_method(
            tmp_text_class, "set_color", 1);
    const void *tmp_get_text_color_gradient_method = find_inherited_method(
            tmp_text_class, "get_colorGradient", 0);
    const void *tmp_set_text_color_gradient_method = find_inherited_method(
            tmp_text_class, "set_colorGradient", 1);
    const void *tmp_get_enable_vertex_gradient_method = find_inherited_method(
            tmp_text_class, "get_enableVertexGradient", 0);
    const void *tmp_set_enable_vertex_gradient_method = find_inherited_method(
            tmp_text_class, "set_enableVertexGradient", 1);
    int32_t tmp_force_mesh_update_arg_count = 0;
    const void *tmp_force_mesh_update_method = nullptr;
    if (tmp_text_class != nullptr) {
        tmp_force_mesh_update_method =
                class_get_method_from_name(tmp_text_class, "ForceMeshUpdate", 2);
        if (tmp_force_mesh_update_method != nullptr) {
            tmp_force_mesh_update_arg_count = 2;
        } else {
            tmp_force_mesh_update_method =
                    class_get_method_from_name(tmp_text_class, "ForceMeshUpdate", 1);
            if (tmp_force_mesh_update_method != nullptr) {
                tmp_force_mesh_update_arg_count = 1;
            } else {
                tmp_force_mesh_update_method =
                        class_get_method_from_name(tmp_text_class, "ForceMeshUpdate", 0);
            }
        }
    }
    const void *tmp_get_rect_transform_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_rectTransform", 0);
    const void *tmp_get_mesh_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_mesh", 0);
    const void *tmp_get_text_value_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_text", 0);
    const void *component_get_game_object_method = component_class == nullptr ? nullptr :
            class_get_method_from_name(component_class, "get_gameObject", 0);
    const void *component_get_component_type_method = find_method_by_signature(
            component_class, "GetComponent", "System.Type");
    const void *game_object_get_active_in_hierarchy_method =
            game_object_class == nullptr ? nullptr :
            class_get_method_from_name(
                    game_object_class, "get_activeInHierarchy", 0);
    const void *ui_get_font_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_font", 0);
    const void *ui_set_font_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_font", 1);
    const void *ui_get_line_spacing_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_lineSpacing", 0);
    const void *ui_set_line_spacing_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_lineSpacing", 1);
    const void *ui_get_font_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_fontSize", 0);
    const void *ui_set_font_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_fontSize", 1);
    const void *ui_get_resize_min_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_resizeTextMinSize", 0);
    const void *ui_set_resize_min_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_resizeTextMinSize", 1);
    const void *ui_get_resize_max_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_resizeTextMaxSize", 0);
    const void *ui_set_resize_max_size_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_resizeTextMaxSize", 1);
    const void *ui_get_resize_best_fit_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_resizeTextForBestFit", 0);
    const void *ui_set_resize_best_fit_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_resizeTextForBestFit", 1);
    const void *ui_get_horizontal_overflow_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_horizontalOverflow", 0);
    const void *ui_set_horizontal_overflow_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_horizontalOverflow", 1);
    const void *ui_get_vertical_overflow_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_verticalOverflow", 0);
    const void *ui_set_vertical_overflow_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "set_verticalOverflow", 1);
    const void *ui_get_rect_transform_method = ui_text_class == nullptr ? nullptr :
            class_get_method_from_name(ui_text_class, "get_rectTransform", 0);
    const void *rect_transform_get_rect_method = rect_transform_class == nullptr ? nullptr :
            class_get_method_from_name(rect_transform_class, "get_rect", 0);
    const void *tmp_get_preferred_width_method = tmp_text_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_text_class, "get_preferredWidth", 0);
    const void *object_get_name_method = unity_object_class == nullptr ? nullptr :
            class_get_method_from_name(unity_object_class, "get_name", 0);
    const void *component_get_transform_method = component_class == nullptr ? nullptr :
            class_get_method_from_name(component_class, "get_transform", 0);
    const void *transform_get_parent_method = transform_class == nullptr ? nullptr :
            class_get_method_from_name(transform_class, "get_parent", 0);
    const void *material_get_float_method = find_method_by_signature(
            material_class, "GetFloat", "System.String");
    const void *material_set_float_method = find_method_by_signature(
            material_class, "SetFloat", "System.String,System.Single");
    const void *material_get_color_method = find_method_by_signature(
            material_class, "GetColor", "System.String");
    const void *material_set_color_method = find_method_by_signature(
            material_class, "SetColor", "System.String,UnityEngine.Color");
    const void *material_get_texture_method = find_method_by_signature(
            material_class, "GetTexture", "System.String");
    const void *material_set_texture_method = find_method_by_signature(
            material_class, "SetTexture", "System.String,UnityEngine.Texture");
    const void *material_enable_keyword_method = find_method_by_signature(
            material_class, "EnableKeyword", "System.String");
    const void *material_disable_keyword_method = find_method_by_signature(
            material_class, "DisableKeyword", "System.String");
    const void *material_is_keyword_enabled_method = find_method_by_signature(
            material_class, "IsKeywordEnabled", "System.String");
    const void *material_has_property_method = find_method_by_signature(
            material_class, "HasProperty", "System.String");
    const void *material_get_shader_method = material_class == nullptr ? nullptr :
            class_get_method_from_name(material_class, "get_shader", 0);
    const void *material_get_vector_method = find_method_by_signature(
            material_class, "GetVector", "System.String");
    const void *material_set_vector_method = find_method_by_signature(
            material_class, "SetVector", "System.String,UnityEngine.Vector4");
    const void *material_set_float_id_method = find_method_by_signature(
            material_class, "SetFloat", "System.Int32,System.Single");
    const void *material_set_color_id_method = find_method_by_signature(
            material_class, "SetColor", "System.Int32,UnityEngine.Color");
    const void *material_set_vector_id_method = find_method_by_signature(
            material_class, "SetVector", "System.Int32,UnityEngine.Vector4");
    const void *shader_property_to_id_method = find_method_by_signature(
            shader_class, "PropertyToID", "System.String");
    const void *object_set_name_method = unity_object_class == nullptr ? nullptr :
            class_get_method_from_name(unity_object_class, "set_name", 1);
    const void *resources_load_method = find_method_by_signature(
            resources_class, "Load", "System.String,System.Type");
    const void *tmp_get_default_font_asset_path_method = tmp_settings_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_settings_class, "get_defaultFontAssetPath", 0);
    const void *material_ref_mgr_get_instance_method = material_ref_mgr_class == nullptr ? nullptr :
            class_get_method_from_name(material_ref_mgr_class, "get_instance", 0);
    const void *material_ref_mgr_add_font_mat_method = material_ref_mgr_class == nullptr ? nullptr :
            find_method_by_signature(
                    material_ref_mgr_class, "AddFontMaterial",
                    "System.Int32,UnityEngine.Material");
    if (material_ref_mgr_add_font_mat_method == nullptr &&
        material_ref_mgr_class != nullptr) {
        material_ref_mgr_add_font_mat_method = find_method_by_signature(
                material_ref_mgr_class, "AddFontMaterialInternal",
                "System.Int32,UnityEngine.Material");
    }
    const void *tmp_get_simple_hash_code_method = tmp_text_utilities_class == nullptr ? nullptr :
            find_method_by_signature(
                    tmp_text_utilities_class, "GetSimpleHashCode", "System.String");
    const void *tmp_get_hash_case_insensitive_method =
            tmp_text_utilities_class == nullptr ? nullptr :
            find_method_by_signature(
                    tmp_text_utilities_class, "GetHashCodeCaseInSensitive", "System.String");
    const void *tmp_get_simple_hash_lower_method =
            tmp_text_utilities_class == nullptr ? nullptr :
            find_method_by_signature(
                    tmp_text_utilities_class, "GetSimpleHashCodeLowercase", "System.String");
    const void *shader_utilities_update_ratios_method = shader_utilities_class == nullptr ? nullptr :
            find_method_by_signature(
                    shader_utilities_class, "UpdateShaderRatios", "UnityEngine.Material");
    const void *battle_lyrics_init_method = find_method_by_signature(
            battle_lyrics_class, "Init",
            "System.String,System.Single,System.Int32,System.Boolean,System.Int32");
    const void *battle_lyrics_create_pres_method = battle_lyrics_class == nullptr ? nullptr :
            class_get_method_from_name(battle_lyrics_class, "CreatePresentationMaterial", 0);
    const void *battle_lyrics_set_dot_method = battle_lyrics_class == nullptr ? nullptr :
            class_get_method_from_name(battle_lyrics_class, "SetPresentationDot", 1);
    const void *battle_lyrics_reset_color_method = battle_lyrics_class == nullptr ? nullptr :
            class_get_method_from_name(battle_lyrics_class, "ResetPresentationColor", 0);
    const void *bgm_lyrics_get_data_method = bgm_lyrics_list_class == nullptr ? nullptr :
            find_method_by_signature(
                    bgm_lyrics_list_class, "GetLyricsData",
                    "System.String,System.Int32,System.Int32&");
    const void *mat_setter_write_props_method = text_mat_setter_class == nullptr ? nullptr :
            class_get_method_from_name(text_mat_setter_class, "WriteMaterialProperty", 0);
    const void *mat_setter_write_method = text_mat_setter_class == nullptr ? nullptr :
            class_get_method_from_name(text_mat_setter_class, "write", 0);
    const void *mat_setter_reset_method = text_mat_setter_class == nullptr ? nullptr :
            class_get_method_from_name(text_mat_setter_class, "ResetProperty", 0);
    const void *mat_setter_reset_material_method = text_mat_setter_class == nullptr ? nullptr :
            class_get_method_from_name(text_mat_setter_class, "ResetMaterial", 0);
    const void *mat_setter_clone_method = text_mat_setter_class == nullptr ? nullptr :
            class_get_method_from_name(text_mat_setter_class, "CloneFontMaterial", 0);
    const void *battle_effect_clear_accent_method = battle_effect_mgr_class == nullptr ? nullptr :
            class_get_method_from_name(battle_effect_mgr_class, "ClearDialogMaterialAccent", 0);
    const void *battle_effect_set_dialog_method = find_method_by_signature(
            battle_effect_mgr_class, "SetDialog",
            "System.String,System.Single,System.Boolean");
    const void *battle_effect_set_dialog_mid_method = find_method_by_signature(
            battle_effect_mgr_class, "SetDialog_Mid",
            "System.String,System.Single");
    const void *battle_effect_set_dialog_upper_method = find_method_by_signature(
            battle_effect_mgr_class, "SetDialog_Upper",
            "System.String,System.Single,System.Single");
    LT_LOGI("Lyrics & SpecialShader APIs battle=%p bgm=%p refMgr=%p/%p hash=%p ratios=%p propToID=%p",
            battle_lyrics_class, bgm_lyrics_list_class,
            material_ref_mgr_get_instance_method, material_ref_mgr_add_font_mat_method,
            tmp_get_simple_hash_code_method, shader_utilities_update_ratios_method,
            shader_property_to_id_method);
    LT_LOGI("TextMeshProMaterialSetter APIs class=%p writeProps=%p write=%p reset=%p resetMat=%p clone=%p getComp=%p",
            text_mat_setter_class, mat_setter_write_props_method,
            mat_setter_write_method, mat_setter_reset_method,
            mat_setter_reset_material_method,
            mat_setter_clone_method, component_get_component_type_method);
    LT_LOGI("BattleEffectManager APIs class=%p clearAccent=%p setDlg=%p mid=%p upper=%p",
            battle_effect_mgr_class, battle_effect_clear_accent_method,
            battle_effect_set_dialog_method, battle_effect_set_dialog_mid_method,
            battle_effect_set_dialog_upper_method);
    const void *unity_object_instantiate_method = find_method_by_signature(
            unity_object_class, "Instantiate", "UnityEngine.Object");
    const void *get_fallback_fonts_method = tmp_settings_class == nullptr ? nullptr :
            class_get_method_from_name(tmp_settings_class, "get_fallbackFontAssets", 0);
    LT_LOGI("TMP fallback getter class=%p method=%p", tmp_settings_class, get_fallback_fonts_method);
    LT_LOGI("TMP style methods material=%p fontAssetMaterial=%p/%p hasCharacter=%p"
            " forceMesh=%p/%d"
            " fontMaterial=%p/%p shared=%p/%p spacing=%p/%p"
            " fontSize=%p/%p min=%p/%p max=%p/%p auto=%p/%p wrap=%p/%p overflow=%p/%p"
            " style=%p/%p rect=%p/%p outline=%p/%p/%p/%p",
            material_class, tmp_font_get_material_method, tmp_font_get_materials_method,
            tmp_font_has_character_method,
            tmp_force_mesh_update_method, tmp_force_mesh_update_arg_count,
            tmp_get_font_material_method, tmp_set_font_material_method,
            tmp_get_shared_material_method,
            tmp_set_shared_material_method, tmp_get_line_spacing_method,
            tmp_set_line_spacing_method, tmp_get_font_size_method, tmp_set_font_size_method,
            tmp_get_font_size_min_method, tmp_set_font_size_min_method,
            tmp_get_font_size_max_method, tmp_set_font_size_max_method,
            tmp_get_auto_sizing_method, tmp_set_auto_sizing_method,
            tmp_get_word_wrapping_method, tmp_set_word_wrapping_method,
            tmp_get_overflow_mode_method, tmp_set_overflow_mode_method,
            tmp_get_font_style_method, tmp_set_font_style_method,
            tmp_get_rect_transform_method, rect_transform_get_rect_method,
            material_get_float_method, material_set_float_method,
            material_get_color_method, material_set_color_method);
    LT_LOGI("UI.Text style methods font=%p/%p hasCharacter=%p"
            " spacing=%p/%p fontSize=%p/%p min=%p/%p"
            " max=%p/%p bestFit=%p/%p horizontal=%p/%p vertical=%p/%p rect=%p/%p",
            ui_get_font_method, ui_set_font_method,
            ui_font_has_character_method,
            ui_get_line_spacing_method, ui_set_line_spacing_method,
            ui_get_font_size_method, ui_set_font_size_method,
            ui_get_resize_min_size_method, ui_set_resize_min_size_method,
            ui_get_resize_max_size_method, ui_set_resize_max_size_method,
            ui_get_resize_best_fit_method, ui_set_resize_best_fit_method,
            ui_get_horizontal_overflow_method, ui_set_horizontal_overflow_method,
            ui_get_vertical_overflow_method, ui_set_vertical_overflow_method,
            ui_get_rect_transform_method, rect_transform_get_rect_method);
    LT_LOGI("TMP vertex style methods color=%p/%p gradient=%p/%p enabled=%p/%p",
            tmp_get_text_color_method, tmp_set_text_color_method,
            tmp_get_text_color_gradient_method, tmp_set_text_color_gradient_method,
            tmp_get_enable_vertex_gradient_method,
            tmp_set_enable_vertex_gradient_method);
    LT_LOGI("Unity hierarchy methods name=%p transform=%p parent=%p",
            object_get_name_method, component_get_transform_method,
            transform_get_parent_method);
    if (tmp_font_class != nullptr && create_tmp_font_method == nullptr) {
        create_tmp_font_method = class_get_method_from_name(tmp_font_class, "CreateFontAsset", 9);
    }
    if (unity_font_class != nullptr && create_dynamic_font_method == nullptr) {
        create_dynamic_font_method =
                class_get_method_from_name(unity_font_class, "CreateDynamicFontFromOSFont", 2);
    }
    void *tmp_set_font_pointer = nullptr;
    void *tmp_get_font_pointer = nullptr;
    void *create_tmp_font_pointer = nullptr;
    void *create_dynamic_font_pointer = nullptr;
    void *get_language_pointer = nullptr;
    void *get_global_language_pointer = nullptr;
    if (tmp_set_font_method != nullptr) memcpy(&tmp_set_font_pointer, tmp_set_font_method, sizeof(void *));
    if (tmp_get_font_method != nullptr) memcpy(&tmp_get_font_pointer, tmp_get_font_method, sizeof(void *));
    if (create_tmp_font_method != nullptr) memcpy(&create_tmp_font_pointer, create_tmp_font_method, sizeof(void *));
    if (create_dynamic_font_method != nullptr) memcpy(&create_dynamic_font_pointer, create_dynamic_font_method, sizeof(void *));
    if (get_language_method != nullptr) memcpy(&get_language_pointer, get_language_method, sizeof(void *));
    if (get_global_language_method != nullptr) {
        memcpy(&get_global_language_pointer, get_global_language_method, sizeof(void *));
    }
    bool hook_ready = tmp_pointer != nullptr && tmp_set_font_pointer != nullptr &&
            tmp_get_font_pointer != nullptr &&
            create_tmp_font_pointer != nullptr && create_dynamic_font_pointer != nullptr &&
            get_global_language_pointer != nullptr &&
            string_length != nullptr && string_chars != nullptr && string_new_utf16 != nullptr &&
            gchandle_new != nullptr &&
            gchandle_new_weakref != nullptr && gchandle_get_target != nullptr && gchandle_free != nullptr &&
            runtime_invoke != nullptr && object_get_class != nullptr && object_unbox != nullptr;
    LT_LOGI("Translation provenance strongHandle=%d weakHandles=%d capacity=%zu",
            gchandle_new != nullptr,
            gchandle_new_weakref != nullptr && gchandle_get_target != nullptr && gchandle_free != nullptr,
            kMaxTranslatedOrigins);
    LT_LOGI("TMP array material accessor=%p",
            reinterpret_cast<void *>(array_addr_with_size));
    if (hook_ready && !g_hook_installed) {
        g_string_length = string_length;
        g_string_chars = string_chars;
        g_string_new_utf16 = string_new_utf16;
        g_array_addr_with_size = array_addr_with_size;
        g_gchandle_new = gchandle_new;
        g_gchandle_new_weakref = gchandle_new_weakref;
        g_gchandle_get_target = gchandle_get_target;
        g_gchandle_free = gchandle_free;
        g_runtime_invoke = runtime_invoke;
        g_object_get_class = object_get_class;
        g_object_unbox = object_unbox;
        g_class_get_method = class_get_method_from_name;
        g_class_get_parent = class_get_parent;
        g_class_get_fields = class_get_fields;
        g_field_get_name = field_get_name;
        g_field_get_type = field_get_type;
        g_field_get_value = field_get_value;
        g_field_set_value = field_set_value;
        g_field_static_get_value = field_static_get_value;
        g_field_get_flags = field_get_flags;
        g_class_get_type = class_get_type;
        g_type_get_object = type_get_object;
        g_class_from_type = class_from_type;
        g_class_is_valuetype = class_is_valuetype;
        g_class_is_enum = class_is_enum;
        g_method_get_flags = method_get_flags;
        g_class_get_name = class_get_name;
        g_class_get_methods = class_get_methods;
        g_method_get_param_count = method_get_param_count;
        g_method_get_param = method_get_param;
        g_method_get_return_type = method_get_return_type;
        g_text_data_set_class = text_data_set_class;
        g_text_data_manager_class = text_data_manager_class;
        g_tmp_text_class = tmp_text_class;
        if (class_get_type != nullptr && type_get_object != nullptr) {
            if (material_class != nullptr) {
                const void *t = class_get_type(material_class);
                if (t != nullptr) g_material_type_object = type_get_object(t);
            }
            if (tmp_text_class != nullptr) {
                const void *t = class_get_type(tmp_text_class);
                if (t != nullptr) g_tmp_text_type_object = type_get_object(t);
            }
        }
        g_type_get_name = type_get_name;
        g_il2cpp_free = il2cpp_free;
        g_create_dynamic_font = reinterpret_cast<create_dynamic_font_fn>(create_dynamic_font_pointer);
        g_create_tmp_font = reinterpret_cast<create_tmp_font_fn>(create_tmp_font_pointer);
        g_tmp_set_font = reinterpret_cast<tmp_set_font_fn>(tmp_set_font_pointer);
        g_tmp_get_font = reinterpret_cast<tmp_get_font_fn>(tmp_get_font_pointer);
        g_create_dynamic_font_info = create_dynamic_font_method;
        g_create_tmp_font_info = create_tmp_font_method;
        g_tmp_set_font_info = tmp_set_font_method;
        g_tmp_get_font_info = tmp_get_font_method;
        g_tmp_set_text_property_info = tmp_method;
        g_tmp_set_text_one_info = tmp_set_text_one_method;
        g_get_fallback_fonts_info = get_fallback_fonts_method;
        g_tmp_font_get_material_info = tmp_font_get_material_method;
        g_tmp_font_get_materials_info = tmp_font_get_materials_method;
        g_tmp_font_has_character_info = tmp_font_has_character_method;
        g_tmp_font_try_add_characters_info = tmp_font_try_add_characters_method;
        g_tmp_get_font_material_info = tmp_get_font_material_method;
        g_tmp_set_font_material_info = tmp_set_font_material_method;
        g_tmp_get_font_materials_info = tmp_get_font_materials_method;
        g_tmp_get_shared_material_info = tmp_get_shared_material_method;
        g_tmp_set_shared_material_info = tmp_set_shared_material_method;
        g_tmp_get_line_spacing_info = tmp_get_line_spacing_method;
        g_tmp_set_line_spacing_info = tmp_set_line_spacing_method;
        g_tmp_get_character_spacing_info = tmp_text_class == nullptr ? nullptr :
                class_get_method_from_name(tmp_text_class, "get_characterSpacing", 0);
        g_tmp_set_character_spacing_info = tmp_text_class == nullptr ? nullptr :
                class_get_method_from_name(tmp_text_class, "set_characterSpacing", 1);
        g_tmp_get_font_size_info = tmp_get_font_size_method;
        g_tmp_set_font_size_info = tmp_set_font_size_method;
        g_tmp_get_font_size_min_info = tmp_get_font_size_min_method;
        g_tmp_set_font_size_min_info = tmp_set_font_size_min_method;
        g_tmp_get_font_size_max_info = tmp_get_font_size_max_method;
        g_tmp_set_font_size_max_info = tmp_set_font_size_max_method;
        g_tmp_get_auto_sizing_info = tmp_get_auto_sizing_method;
        g_tmp_set_auto_sizing_info = tmp_set_auto_sizing_method;
        g_tmp_get_word_wrapping_info = tmp_get_word_wrapping_method;
        g_tmp_set_word_wrapping_info = tmp_set_word_wrapping_method;
        g_tmp_get_overflow_mode_info = tmp_get_overflow_mode_method;
        g_tmp_set_overflow_mode_info = tmp_set_overflow_mode_method;
        g_tmp_get_font_style_info = tmp_get_font_style_method;
        g_tmp_set_font_style_info = tmp_set_font_style_method;
        g_tmp_get_alignment_info = tmp_get_alignment_method;
        g_tmp_set_alignment_info = tmp_set_alignment_method;
        g_tmp_get_margin_info = tmp_get_margin_method;
        g_tmp_set_margin_info = tmp_set_margin_method;
        g_tmp_get_alpha_info = tmp_get_alpha_method;
        g_tmp_set_alpha_info = tmp_set_alpha_method;
        g_tmp_set_max_visible_info = tmp_set_max_visible_method;
        g_tmp_set_first_visible_info = tmp_set_first_visible_method;
        g_tmp_get_text_color_info = tmp_get_text_color_method;
        g_tmp_set_text_color_info = tmp_set_text_color_method;
        g_tmp_get_text_color_gradient_info = tmp_get_text_color_gradient_method;
        g_tmp_set_text_color_gradient_info = tmp_set_text_color_gradient_method;
        g_tmp_get_enable_vertex_gradient_info =
                tmp_get_enable_vertex_gradient_method;
        g_tmp_set_enable_vertex_gradient_info =
                tmp_set_enable_vertex_gradient_method;
        g_tmp_force_mesh_update_info = tmp_force_mesh_update_method;
        g_tmp_force_mesh_update_arg_count = tmp_force_mesh_update_arg_count;
        g_tmp_get_rect_transform_info = tmp_get_rect_transform_method;
        g_tmp_get_preferred_width_info = tmp_get_preferred_width_method;
        g_tmp_get_mesh_info = tmp_get_mesh_method;
        g_tmp_get_text_value_info = tmp_get_text_value_method;
        g_ui_get_font_info = ui_get_font_method;
        g_ui_set_font_info = ui_set_font_method;
        g_ui_font_has_character_info = ui_font_has_character_method;
        g_ui_get_line_spacing_info = ui_get_line_spacing_method;
        g_ui_set_line_spacing_info = ui_set_line_spacing_method;
        g_ui_get_font_size_info = ui_get_font_size_method;
        g_ui_set_font_size_info = ui_set_font_size_method;
        g_ui_get_resize_min_size_info = ui_get_resize_min_size_method;
        g_ui_set_resize_min_size_info = ui_set_resize_min_size_method;
        g_ui_get_resize_max_size_info = ui_get_resize_max_size_method;
        g_ui_set_resize_max_size_info = ui_set_resize_max_size_method;
        g_ui_get_resize_best_fit_info = ui_get_resize_best_fit_method;
        g_ui_set_resize_best_fit_info = ui_set_resize_best_fit_method;
        g_ui_get_horizontal_overflow_info = ui_get_horizontal_overflow_method;
        g_ui_set_horizontal_overflow_info = ui_set_horizontal_overflow_method;
        g_ui_get_vertical_overflow_info = ui_get_vertical_overflow_method;
        g_ui_set_vertical_overflow_info = ui_set_vertical_overflow_method;
        g_ui_get_rect_transform_info = ui_get_rect_transform_method;
        g_rect_transform_get_rect_info = rect_transform_get_rect_method;
        g_object_get_name_info = object_get_name_method;
        g_component_get_transform_info = component_get_transform_method;
        g_component_get_game_object_info = component_get_game_object_method;
        g_component_get_component_type_info = component_get_component_type_method;
        g_game_object_get_active_in_hierarchy_info =
                game_object_get_active_in_hierarchy_method;
        g_transform_get_parent_info = transform_get_parent_method;
        g_material_get_float_info = material_get_float_method;
        g_material_set_float_info = material_set_float_method;
        g_material_get_color_info = material_get_color_method;
        g_material_set_color_info = material_set_color_method;
        g_material_get_texture_info = material_get_texture_method;
        g_material_set_texture_info = material_set_texture_method;
        g_material_enable_keyword_info = material_enable_keyword_method;
        g_material_disable_keyword_info = material_disable_keyword_method;
        g_material_is_keyword_enabled_info = material_is_keyword_enabled_method;
        g_material_has_property_info = material_has_property_method;
        g_material_get_shader_info = material_get_shader_method;
        g_material_get_vector_info = material_get_vector_method;
        g_material_set_vector_info = material_set_vector_method;
        g_material_set_float_id_info = material_set_float_id_method;
        g_material_set_color_id_info = material_set_color_id_method;
        g_material_set_vector_id_info = material_set_vector_id_method;
        g_shader_property_to_id_info = shader_property_to_id_method;
        g_object_set_name_info = object_set_name_method;
        g_tmp_get_default_font_asset_path_info = tmp_get_default_font_asset_path_method;
        g_resources_load_info = resources_load_method;
        g_material_ref_mgr_get_instance_info = material_ref_mgr_get_instance_method;
        g_material_ref_mgr_add_font_mat_info = material_ref_mgr_add_font_mat_method;
        g_tmp_get_simple_hash_code_info = tmp_get_simple_hash_code_method;
        g_tmp_get_hash_case_insensitive_info = tmp_get_hash_case_insensitive_method;
        g_tmp_get_simple_hash_lower_info = tmp_get_simple_hash_lower_method;
        g_shader_utilities_update_ratios_info = shader_utilities_update_ratios_method;
        g_unity_object_class = unity_object_class;
        g_unity_object_instantiate_info = unity_object_instantiate_method;
        MSHookFunction(tmp_pointer, reinterpret_cast<void *>(replacement_tmp_set_text),
                       reinterpret_cast<void **>(&g_original_tmp_set_text));
        auto has_inline_hook_space = [&](void *klass, void *pointer) {
            if (klass == nullptr || pointer == nullptr || class_get_methods == nullptr) return false;
            std::vector<uintptr_t> pointers;
            void *iterator = nullptr;
            const void *candidate = nullptr;
            while ((candidate = class_get_methods(klass, &iterator)) != nullptr) {
                void *candidate_pointer = nullptr;
                memcpy(&candidate_pointer, candidate, sizeof(candidate_pointer));
                if (candidate_pointer != nullptr) {
                    pointers.push_back(reinterpret_cast<uintptr_t>(candidate_pointer));
                }
            }
            std::sort(pointers.begin(), pointers.end());
            pointers.erase(std::unique(pointers.begin(), pointers.end()), pointers.end());
            uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
            auto position = std::lower_bound(pointers.begin(), pointers.end(), address);
            return position != pointers.end() && *position == address &&
                    (position + 1 == pointers.end() || *(position + 1) - address >= 16);
        };

        auto install_optional_hook = [&](void *klass, const void *method_info,
                                         void *replacement, void **original_out,
                                         const char *label) {
            void *pointer = nullptr;
            if (method_info != nullptr) memcpy(&pointer, method_info, sizeof(pointer));
            if (klass == nullptr || pointer == nullptr ||
                !has_inline_hook_space(klass, pointer)) {
                LT_LOGW("Skip unsafe optional hook %s ptr=%p class=%p",
                        label, pointer, klass);
                return;
            }
            MSHookFunction(pointer, replacement, original_out);
            LT_LOGI("Installed optional hook %s ptr=%p orig=%p",
                    label, pointer, original_out == nullptr ? nullptr : *original_out);
        };
        install_optional_hook(
                battle_lyrics_class, battle_lyrics_init_method,
                reinterpret_cast<void *>(replacement_battle_lyrics_init),
                reinterpret_cast<void **>(&g_original_battle_lyrics_init),
                "BattleLyricsContoller.Init");
        install_optional_hook(
                battle_lyrics_class, battle_lyrics_create_pres_method,
                reinterpret_cast<void *>(
                        replacement_battle_lyrics_create_presentation_material),
                reinterpret_cast<void **>(&g_original_battle_lyrics_create_pres),
                "BattleLyricsContoller.CreatePresentationMaterial");
        install_optional_hook(
                battle_lyrics_class, battle_lyrics_set_dot_method,
                reinterpret_cast<void *>(replacement_battle_lyrics_set_presentation_dot),
                reinterpret_cast<void **>(&g_original_battle_lyrics_set_dot),
                "BattleLyricsContoller.SetPresentationDot");
        install_optional_hook(
                battle_lyrics_class, battle_lyrics_reset_color_method,
                reinterpret_cast<void *>(
                        replacement_battle_lyrics_reset_presentation_color),
                reinterpret_cast<void **>(&g_original_battle_lyrics_reset_color),
                "BattleLyricsContoller.ResetPresentationColor");
        install_optional_hook(
                bgm_lyrics_list_class, bgm_lyrics_get_data_method,
                reinterpret_cast<void *>(replacement_bgm_lyrics_get_data),
                reinterpret_cast<void **>(&g_original_bgm_lyrics_get_data),
                "BgmLyricsJsonDataList.GetLyricsData");

        g_custom_ruby_tmp_ugui_class = custom_ruby_tmp_ugui_class;
        g_ruby_tmp_ugui_class = ruby_tmp_ugui_class;
        g_ruby_tmp_3d_class = ruby_tmp_3d_class;
        auto attach_ruby_unedited_hook = [&](void *klass, const void **info_out,
                                             void *replacement, tmp_set_text_fn *orig_out,
                                             const char *label) {
            if (klass == nullptr || class_get_method_from_name == nullptr) return;
            const void *method = class_get_method_from_name(klass, "set_uneditedText", 1);
            if (method == nullptr) return;
            if (method_get_param != nullptr && type_get_name != nullptr && il2cpp_free != nullptr) {
                char *p0 = type_get_name(method_get_param(method, 0));
                const bool is_string = p0 != nullptr && strcmp(p0, "System.String") == 0;
                if (p0 != nullptr) il2cpp_free(p0);
                if (!is_string) return;
            }
            if (info_out != nullptr) *info_out = method;
            install_il2cpp_method_hook_safe(klass, method, replacement, orig_out, label);
        };
        attach_ruby_unedited_hook(
                custom_ruby_tmp_ugui_class, &g_custom_ruby_set_unedited_info,
                reinterpret_cast<void *>(replacement_custom_ruby_set_unedited_text),
                &g_original_custom_ruby_set_unedited,
                "CustomRubyTextMeshProUGUI.set_uneditedText");
        attach_ruby_unedited_hook(
                ruby_tmp_ugui_class, &g_ruby_ugui_set_unedited_info,
                reinterpret_cast<void *>(replacement_ruby_ugui_set_unedited_text),
                &g_original_ruby_ugui_set_unedited,
                "RubyTextMeshProUGUI.set_uneditedText");
        attach_ruby_unedited_hook(
                ruby_tmp_3d_class, &g_ruby_3d_set_unedited_info,
                reinterpret_cast<void *>(replacement_ruby_3d_set_unedited_text),
                &g_original_ruby_3d_set_unedited,
                "RubyTextMeshPro.set_uneditedText");
        LT_LOGI("Ruby TMP hooks custom=%p/%p ugui=%p/%p 3d=%p/%p",
                custom_ruby_tmp_ugui_class,
                reinterpret_cast<void *>(g_original_custom_ruby_set_unedited),
                ruby_tmp_ugui_class,
                reinterpret_cast<void *>(g_original_ruby_ugui_set_unedited),
                ruby_tmp_3d_class,
                reinterpret_cast<void *>(g_original_ruby_3d_set_unedited));

        // This is a static bool method with three by-reference outputs. Refuse
        // a changed signature instead of assuming that the arity is sufficient.
        const void *split_method = story_manager_class == nullptr ? nullptr :
                class_get_method_from_name(story_manager_class, "TrySplitMarkerContent", 4);
        using type_is_byref_fn = bool (*)(const void *);
        const auto is_byref = resolver.resolve<type_is_byref_fn>("il2cpp_type_is_byref");
        auto type_matches = [&](const void *type, const char *expected) {
            if (!type || !type_get_name || !il2cpp_free) return false;
            char *name = type_get_name(type);
            std::string actual = name ? name : "";
            if (name) il2cpp_free(name);
            if (is_byref && is_byref(type) && !actual.empty() && actual.back() != '&')
                actual.push_back('&');
            return actual == expected;
        };
        if (split_method && method_get_flags && method_is_static(split_method) &&
            method_get_return_type && method_get_param && method_get_param_count &&
            method_get_param_count(split_method) == 4 &&
            type_matches(method_get_return_type(split_method), "System.Boolean") &&
            type_matches(method_get_param(split_method, 0), "System.String") &&
            type_matches(method_get_param(split_method, 1), "System.String&") &&
            type_matches(method_get_param(split_method, 2), "System.String&") &&
            type_matches(method_get_param(split_method, 3), "System.Int32&")) {
            install_il2cpp_method_hook_safe(story_manager_class, split_method,
                    reinterpret_cast<void *>(replacement_marker_split),
                    &g_original_marker_split, "StoryManager.TrySplitMarkerContent");
        } else {
            LT_LOGW("Story subtitle split signature unavailable; using subtitle fragments only");
        }

        auto is_safe_pointer_or_scalar_arg0 = [&](const void *method) -> bool {
            if (method == nullptr || method_get_param_count == nullptr ||
                method_get_param == nullptr || type_get_name == nullptr ||
                il2cpp_free == nullptr) {
                return false;
            }
            if (method_get_param_count(method) != 1) return false;
            const void *ptype = method_get_param(method, 0);
            if (ptype == nullptr) return false;
            char *tname = type_get_name(ptype);
            if (tname == nullptr) return false;
            const bool is_float =
                    strcmp(tname, "System.Single") == 0 || strcmp(tname, "System.Double") == 0;
            il2cpp_free(tname);
            if (is_float) return false;
            if (class_from_type != nullptr && class_is_valuetype != nullptr &&
                class_is_enum != nullptr) {
                void *pklass = class_from_type(ptype);
                if (pklass != nullptr && class_is_valuetype(pklass) && !class_is_enum(pklass)) {
                    const char *kname = class_get_name == nullptr ? nullptr : class_get_name(pklass);
                    const bool small_scalar = kname != nullptr &&
                            (strcmp(kname, "Int32") == 0 || strcmp(kname, "UInt32") == 0 ||
                             strcmp(kname, "Int64") == 0 || strcmp(kname, "UInt64") == 0 ||
                             strcmp(kname, "Boolean") == 0);
                    if (!small_scalar) return false;
                }
            }
            return true;
        };
        auto hook_void_0_or_1_method = [&](void *klass, const char *method_name,
                                           void *rep0, il2cpp_void_method0_fn *orig0,
                                           void *rep1, il2cpp_void_method1_fn *orig1,
                                           const char *label) {
            if (klass == nullptr || method_name == nullptr || class_get_methods == nullptr ||
                method_get_name == nullptr || method_get_param_count == nullptr) {
                return;
            }
            void *iterator = nullptr;
            const void *method = nullptr;
            bool hooked = false;
            while ((method = class_get_methods(klass, &iterator)) != nullptr) {
                const char *name = method_get_name(method);
                if (name == nullptr || strcmp(name, method_name) != 0) continue;
                uint32_t argc = method_get_param_count(method);
                if (argc == 0 && orig0 != nullptr && *orig0 == nullptr) {
                    hooked |= install_il2cpp_method_hook_safe(klass, method, rep0, orig0, label);
                } else if (argc == 1 && orig1 != nullptr && *orig1 == nullptr &&
                           is_safe_pointer_or_scalar_arg0(method)) {
                    hooked |= install_il2cpp_method_hook_safe(klass, method, rep1, orig1, label);
                } else {
                    LT_LOGI("BattleHint candidate %s skipped argc=%u", label, argc);
                }
            }
            if (!hooked) {
                LT_LOGW("BattleHint hook not attached label=%s klass=%p", label, klass);
            }
        };
        if (text_data_set_class != nullptr) {
            g_text_data_set_get_battle_hint_info =
                    class_get_method_from_name(text_data_set_class, "get_BattleHint", 0);
            g_text_data_set_get_normal_hint_info =
                    class_get_method_from_name(text_data_set_class, "get_NormalBattleResultHint", 0);
            g_text_data_set_get_ab_hint_info =
                    class_get_method_from_name(text_data_set_class, "get_AbBattleResultHint", 0);
            g_text_data_set_get_introduce_character_info =
                    class_get_method_from_name(text_data_set_class, "get_IntroduceCharacter", 0);
            hook_void_0_or_1_method(
                    text_data_set_class, "LoadLocal",
                    reinterpret_cast<void *>(replacement_text_data_set_load_local0),
                    &g_original_text_data_set_load_local0,
                    reinterpret_cast<void *>(replacement_text_data_set_load_local1),
                    &g_original_text_data_set_load_local1,
                    "TextDataSet.LoadLocal");
            hook_void_0_or_1_method(
                    text_data_set_class, "LoadRemote",
                    reinterpret_cast<void *>(replacement_text_data_set_load_remote0),
                    &g_original_text_data_set_load_remote0,
                    reinterpret_cast<void *>(replacement_text_data_set_load_remote1),
                    &g_original_text_data_set_load_remote1,
                    "TextDataSet.LoadRemote");
            if (g_text_data_set_get_battle_hint_info != nullptr) {
                install_il2cpp_method_hook_safe(
                        text_data_set_class, g_text_data_set_get_battle_hint_info,
                        reinterpret_cast<void *>(replacement_text_data_set_get_battle_hint),
                        &g_original_text_data_set_get_battle_hint,
                        "TextDataSet.get_BattleHint");
            }
            if (g_text_data_set_get_normal_hint_info != nullptr) {
                install_il2cpp_method_hook_safe(
                        text_data_set_class, g_text_data_set_get_normal_hint_info,
                        reinterpret_cast<void *>(replacement_text_data_set_get_normal_battle_hint),
                        &g_original_text_data_set_get_normal_battle_hint,
                        "TextDataSet.get_NormalBattleResultHint");
            }
            if (g_text_data_set_get_ab_hint_info != nullptr) {
                install_il2cpp_method_hook_safe(
                        text_data_set_class, g_text_data_set_get_ab_hint_info,
                        reinterpret_cast<void *>(replacement_text_data_set_get_ab_battle_hint),
                        &g_original_text_data_set_get_ab_battle_hint,
                        "TextDataSet.get_AbBattleResultHint");
            }
            if (g_text_data_set_get_introduce_character_info != nullptr) {
                install_il2cpp_method_hook_safe(
                        text_data_set_class, g_text_data_set_get_introduce_character_info,
                        reinterpret_cast<void *>(replacement_text_data_set_get_introduce_character),
                        &g_original_text_data_set_get_introduce_character,
                        "TextDataSet.get_IntroduceCharacter");
            }
        }
        hook_void_0_or_1_method(
                introduce_desc_class, "StartPrint",
                reinterpret_cast<void *>(replacement_introduce_desc_start_print0),
                &g_original_introduce_desc_start_print0,
                reinterpret_cast<void *>(replacement_introduce_desc_start_print1),
                &g_original_introduce_desc_start_print1,
                "StoryIntroduceCharacterDescription.StartPrint");
        hook_void_0_or_1_method(
                introduce_effects_class, "PlayDescriptionText",
                reinterpret_cast<void *>(replacement_introduce_effects_play_desc0),
                &g_original_introduce_effects_play_desc0,
                reinterpret_cast<void *>(replacement_introduce_effects_play_desc1),
                &g_original_introduce_effects_play_desc1,
                "StoryIntroduceCharacterEffects.PlayDescriptionText");
        hook_void_0_or_1_method(
                introduce_effects_class, "PlayIntroduceText",
                reinterpret_cast<void *>(replacement_introduce_effects_play_intro0),
                &g_original_introduce_effects_play_intro0,
                reinterpret_cast<void *>(replacement_introduce_effects_play_intro1),
                &g_original_introduce_effects_play_intro1,
                "StoryIntroduceCharacterEffects.PlayIntroduceText");
        hook_void_0_or_1_method(
                loading_scene_manager_class, "SetHintText",
                reinterpret_cast<void *>(replacement_loading_set_hint_text0),
                &g_original_loading_set_hint_text0,
                reinterpret_cast<void *>(replacement_loading_set_hint_text1),
                &g_original_loading_set_hint_text1,
                "LoadingSceneManager.SetHintText");
        hook_void_0_or_1_method(
                ask_defeat_popup_class, "ApplyBattleHints",
                reinterpret_cast<void *>(replacement_apply_battle_hints0),
                &g_original_apply_battle_hints0,
                reinterpret_cast<void *>(replacement_apply_battle_hints1),
                &g_original_apply_battle_hints1,
                "AskAfterDefeatBattlePopup.ApplyBattleHints");
        LT_LOGI("BattleHint runtime classes textDataSet=%p textDataMgr=%p"
                " loadingMgr=%p defeatPopup=%p battleHintEntries=%zu",
                text_data_set_class, text_data_manager_class,
                loading_scene_manager_class, ask_defeat_popup_class,
                g_battle_hint_index.size());

        if (tmp_set_font_pointer != nullptr &&
            has_inline_hook_space(tmp_text_class, tmp_set_font_pointer)) {
            void *hooked_tmp_set_font = nullptr;
            MSHookFunction(tmp_set_font_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_font),
                           &hooked_tmp_set_font);
            if (hooked_tmp_set_font != nullptr) {
                g_tmp_set_font = reinterpret_cast<tmp_set_font_fn>(hooked_tmp_set_font);
            }
            LT_LOGI("Installed TMP_Text.set_font hook target=%p original=%p",
                    tmp_set_font_pointer, hooked_tmp_set_font);
        } else if (tmp_set_font_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent TMP_Text.set_font pointer=%p",
                    tmp_set_font_pointer);
        }
        void *set_shared_material_pointer = nullptr;
        if (tmp_set_shared_material_method != nullptr) {
            memcpy(&set_shared_material_pointer, tmp_set_shared_material_method,
                   sizeof(set_shared_material_pointer));
        }
        if (set_shared_material_pointer != nullptr &&
            has_inline_hook_space(tmp_text_class, set_shared_material_pointer)) {
            MSHookFunction(set_shared_material_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_shared_material),
                           reinterpret_cast<void **>(&g_original_tmp_set_shared_material));
        } else if (set_shared_material_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent TMP shared material setter=%p",
                    set_shared_material_pointer);
        }
        void *set_material_pointer = nullptr;
        if (tmp_set_font_material_method != nullptr) {
            memcpy(&set_material_pointer, tmp_set_font_material_method,
                   sizeof(set_material_pointer));
        }
        if (set_material_pointer != nullptr &&
            set_material_pointer != set_shared_material_pointer &&
            has_inline_hook_space(tmp_text_class, set_material_pointer)) {
            MSHookFunction(set_material_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_material),
                           reinterpret_cast<void **>(&g_original_tmp_set_material));
        } else if (set_material_pointer != nullptr &&
                   set_material_pointer != set_shared_material_pointer) {
            LT_LOGW("Skip unsafe adjacent TMP material setter=%p", set_material_pointer);
        }
        LT_LOGI("TMP material hooks shared=%p/%p instance=%p/%p",
                set_shared_material_pointer,
                reinterpret_cast<void *>(g_original_tmp_set_shared_material),
                set_material_pointer,
                reinterpret_cast<void *>(g_original_tmp_set_material));
        void *text_color_class = nullptr;
        for (void *klass = tmp_text_class; klass != nullptr;
             klass = class_get_parent == nullptr ? nullptr : class_get_parent(klass)) {
            if (class_get_method_from_name(klass, "set_color", 1) ==
                tmp_set_text_color_method) {
                text_color_class = klass;
                break;
            }
        }
        void *text_color_pointer = nullptr;
        if (tmp_set_text_color_method != nullptr) {
            memcpy(&text_color_pointer, tmp_set_text_color_method, sizeof(void *));
        }
        if (text_color_pointer != nullptr && text_color_class != nullptr &&
            has_inline_hook_space(text_color_class, text_color_pointer)) {
            MSHookFunction(text_color_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_text_color),
                           reinterpret_cast<void **>(&g_original_tmp_set_color));
        } else if (text_color_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent TMP_Text.set_color pointer=%p",
                    text_color_pointer);
        }
        void *material_set_color_pointer = nullptr;
        if (material_set_color_method != nullptr) {
            memcpy(&material_set_color_pointer, material_set_color_method,
                   sizeof(void *));
        }
        if (material_set_color_pointer != nullptr &&
            has_inline_hook_space(material_class, material_set_color_pointer)) {
            MSHookFunction(material_set_color_pointer,
                           reinterpret_cast<void *>(replacement_material_set_color),
                           reinterpret_cast<void **>(&g_original_material_set_color));
        } else if (material_set_color_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent Material.SetColor pointer=%p",
                    material_set_color_pointer);
        }
        void *material_set_float_pointer = nullptr;
        if (material_set_float_method != nullptr) {
            memcpy(&material_set_float_pointer, material_set_float_method,
                   sizeof(void *));
        }
        if (material_set_float_pointer != nullptr &&
            has_inline_hook_space(material_class, material_set_float_pointer)) {
            MSHookFunction(material_set_float_pointer,
                           reinterpret_cast<void *>(replacement_material_set_float),
                           reinterpret_cast<void **>(&g_original_material_set_float));
        } else if (material_set_float_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent Material.SetFloat pointer=%p",
                    material_set_float_pointer);
        }
        std::unordered_set<void *> hooked_mat_ptrs;
        if (material_set_color_pointer != nullptr) {
            hooked_mat_ptrs.insert(material_set_color_pointer);
        }
        if (material_set_float_pointer != nullptr) {
            hooked_mat_ptrs.insert(material_set_float_pointer);
        }
        auto install_mat_hook = [&](const void *method_info, void *replacement,
                                    void **original_out, const char *label) {
            void *pointer = nullptr;
            if (method_info != nullptr) memcpy(&pointer, method_info, sizeof(pointer));
            if (pointer == nullptr || !hooked_mat_ptrs.insert(pointer).second) return;
            if (!has_inline_hook_space(material_class, pointer)) {
                LT_LOGW("Skip unsafe adjacent %s pointer=%p", label, pointer);
                return;
            }
            MSHookFunction(pointer, replacement, original_out);
            LT_LOGI("Installed %s ptr=%p orig=%p",
                    label, pointer, original_out == nullptr ? nullptr : *original_out);
        };
        install_mat_hook(
                material_set_vector_method,
                reinterpret_cast<void *>(replacement_material_set_vector),
                reinterpret_cast<void **>(&g_original_material_set_vector),
                "Material.SetVector(string)");
        install_mat_hook(
                material_set_float_id_method,
                reinterpret_cast<void *>(replacement_material_set_float_id),
                reinterpret_cast<void **>(&g_original_material_set_float_id),
                "Material.SetFloat(int)");
        install_mat_hook(
                material_set_color_id_method,
                reinterpret_cast<void *>(replacement_material_set_color_id),
                reinterpret_cast<void **>(&g_original_material_set_color_id),
                "Material.SetColor(int)");
        install_mat_hook(
                material_set_vector_id_method,
                reinterpret_cast<void *>(replacement_material_set_vector_id),
                reinterpret_cast<void **>(&g_original_material_set_vector_id),
                "Material.SetVector(int)");
        install_mat_hook(
                material_enable_keyword_method,
                reinterpret_cast<void *>(replacement_material_enable_keyword),
                reinterpret_cast<void **>(&g_original_material_enable_keyword),
                "Material.EnableKeyword");
        install_mat_hook(
                material_disable_keyword_method,
                reinterpret_cast<void *>(replacement_material_disable_keyword),
                reinterpret_cast<void **>(&g_original_material_disable_keyword),
                "Material.DisableKeyword");
        std::unordered_set<void *> hooked_setter_ptrs;
        auto install_setter_hook = [&](const void *method_info, void *replacement,
                                       void **original_out, const char *label) {
            void *pointer = nullptr;
            if (method_info != nullptr) memcpy(&pointer, method_info, sizeof(pointer));
            if (pointer == nullptr || !hooked_setter_ptrs.insert(pointer).second) return;
            install_optional_hook(
                    text_mat_setter_class, method_info, replacement,
                    original_out, label);
        };
        install_setter_hook(
                mat_setter_write_props_method,
                reinterpret_cast<void *>(replacement_mat_setter_write_props),
                reinterpret_cast<void **>(&g_original_mat_setter_write_props),
                "TextMeshProMaterialSetter.WriteMaterialProperty");
        install_setter_hook(
                mat_setter_write_method,
                reinterpret_cast<void *>(replacement_mat_setter_write),
                reinterpret_cast<void **>(&g_original_mat_setter_write),
                "TextMeshProMaterialSetter.write");
        install_setter_hook(
                mat_setter_reset_method,
                reinterpret_cast<void *>(replacement_mat_setter_reset),
                reinterpret_cast<void **>(&g_original_mat_setter_reset),
                "TextMeshProMaterialSetter.ResetProperty");
        install_setter_hook(
                mat_setter_reset_material_method,
                reinterpret_cast<void *>(replacement_mat_setter_reset_material),
                reinterpret_cast<void **>(&g_original_mat_setter_reset_material),
                "TextMeshProMaterialSetter.ResetMaterial");
        install_setter_hook(
                mat_setter_clone_method,
                reinterpret_cast<void *>(replacement_mat_setter_clone),
                reinterpret_cast<void **>(&g_original_mat_setter_clone),
                "TextMeshProMaterialSetter.CloneFontMaterial");
        std::unordered_set<void *> hooked_battle_effect_ptrs;
        auto install_battle_effect_hook = [&](const void *method_info, void *replacement,
                                              void **original_out, const char *label) {
            void *pointer = nullptr;
            if (method_info != nullptr) memcpy(&pointer, method_info, sizeof(pointer));
            if (pointer == nullptr || !hooked_battle_effect_ptrs.insert(pointer).second) return;
            install_optional_hook(
                    battle_effect_mgr_class, method_info, replacement,
                    original_out, label);
        };
        install_battle_effect_hook(
                battle_effect_clear_accent_method,
                reinterpret_cast<void *>(replacement_battle_effect_clear_accent),
                reinterpret_cast<void **>(&g_original_battle_effect_clear_accent),
                "BattleEffectManager.ClearDialogMaterialAccent");
        install_battle_effect_hook(
                battle_effect_set_dialog_method,
                reinterpret_cast<void *>(replacement_battle_effect_set_dialog),
                reinterpret_cast<void **>(&g_original_battle_effect_set_dialog),
                "BattleEffectManager.SetDialog");
        install_battle_effect_hook(
                battle_effect_set_dialog_mid_method,
                reinterpret_cast<void *>(replacement_battle_effect_set_dialog_mid),
                reinterpret_cast<void **>(&g_original_battle_effect_set_dialog_mid),
                "BattleEffectManager.SetDialog_Mid");
        install_battle_effect_hook(
                battle_effect_set_dialog_upper_method,
                reinterpret_cast<void *>(replacement_battle_effect_set_dialog_upper),
                reinterpret_cast<void **>(&g_original_battle_effect_set_dialog_upper),
                "BattleEffectManager.SetDialog_Upper");
        LT_LOGI("TMP vertex and material mutation hooks color=%p/%p"
                " materialColor=%p/%p materialFloat=%p/%p",
                text_color_pointer,
                reinterpret_cast<void *>(g_original_tmp_set_color),
                material_set_color_pointer,
                reinterpret_cast<void *>(g_original_material_set_color),
                material_set_float_pointer,
                reinterpret_cast<void *>(g_original_material_set_float));
        if (ui_pointer != nullptr && has_inline_hook_space(ui_text_class, ui_pointer)) {
            MSHookFunction(ui_pointer, reinterpret_cast<void *>(replacement_ui_set_text),
                           reinterpret_cast<void **>(&g_original_ui_set_text));
        } else if (ui_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent UI.Text.set_text pointer=%p", ui_pointer);
        }
        if (text_mesh_pointer != nullptr &&
            has_inline_hook_space(text_mesh_class, text_mesh_pointer)) {
            MSHookFunction(
                    text_mesh_pointer,
                    reinterpret_cast<void *>(replacement_text_mesh_set_text),
                    reinterpret_cast<void **>(&g_original_text_mesh_set_text));
        } else if (text_mesh_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent TextMesh.set_text pointer=%p",
                    text_mesh_pointer);
        }
        if (game_object_set_active_pointer != nullptr &&
            has_inline_hook_space(game_object_class, game_object_set_active_pointer)) {
            MSHookFunction(
                    game_object_set_active_pointer,
                    reinterpret_cast<void *>(replacement_game_object_set_active),
                    reinterpret_cast<void **>(&g_original_game_object_set_active));
        } else if (game_object_set_active_pointer != nullptr) {
            LT_LOGW("Skip unsafe adjacent GameObject.SetActive pointer=%p",
                    game_object_set_active_pointer);
        }
        void *set_text_one_pointer = nullptr;
        if (tmp_set_text_one_method != nullptr) {
            memcpy(&set_text_one_pointer, tmp_set_text_one_method, sizeof(void *));
            MSHookFunction(set_text_one_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_text_one),
                           reinterpret_cast<void **>(&g_original_tmp_set_text_one));
        }
        void *set_text_string_pointer = nullptr;
        if (tmp_set_text_string_method != nullptr) {
            memcpy(&set_text_string_pointer, tmp_set_text_string_method, sizeof(void *));
            MSHookFunction(set_text_string_pointer,
                           reinterpret_cast<void *>(replacement_tmp_set_text_string),
                           reinterpret_cast<void **>(&g_original_tmp_set_text_string));
        }
        void *set_text_chars_pointer = nullptr;
        if (tmp_set_text_chars_method != nullptr) {
            memcpy(&set_text_chars_pointer, tmp_set_text_chars_method, sizeof(void *));
            if (has_inline_hook_space(tmp_text_class, set_text_chars_pointer)) {
                MSHookFunction(
                        set_text_chars_pointer,
                        reinterpret_cast<void *>(replacement_tmp_set_text_chars),
                        reinterpret_cast<void **>(&g_original_tmp_set_text_chars));
            }
        }
        void *set_text_chars_range_pointer = nullptr;
        if (tmp_set_text_chars_range_method != nullptr) {
            memcpy(&set_text_chars_range_pointer, tmp_set_text_chars_range_method, sizeof(void *));
            if (has_inline_hook_space(tmp_text_class, set_text_chars_range_pointer)) {
                MSHookFunction(
                        set_text_chars_range_pointer,
                        reinterpret_cast<void *>(replacement_tmp_set_text_chars_range),
                        reinterpret_cast<void **>(&g_original_tmp_set_text_chars_range));
            }
        }
        void *set_char_array_pointer = nullptr;
        if (tmp_set_char_array_method != nullptr) {
            memcpy(&set_char_array_pointer, tmp_set_char_array_method, sizeof(void *));
            if (has_inline_hook_space(tmp_text_class, set_char_array_pointer)) {
                MSHookFunction(
                        set_char_array_pointer,
                        reinterpret_cast<void *>(replacement_tmp_set_char_array),
                        reinterpret_cast<void **>(&g_original_tmp_set_char_array));
            }
        }
        void *set_char_array_range_pointer = nullptr;
        if (tmp_set_char_array_range_method != nullptr) {
            memcpy(&set_char_array_range_pointer, tmp_set_char_array_range_method, sizeof(void *));
            if (has_inline_hook_space(tmp_text_class, set_char_array_range_pointer)) {
                MSHookFunction(
                        set_char_array_range_pointer,
                        reinterpret_cast<void *>(replacement_tmp_set_char_array_range),
                        reinterpret_cast<void **>(&g_original_tmp_set_char_array_range));
            }
        }
        if (get_language_method != nullptr && local_game_option_class != nullptr) {
            install_il2cpp_method_hook_safe(
                    local_game_option_class,
                    get_language_method,
                    reinterpret_cast<void *>(replacement_get_language),
                    &g_original_get_language,
                    "LocalGameOptionData.GetLanguage");
        }
        if (get_global_language_method != nullptr && global_game_manager_class != nullptr) {
            install_il2cpp_method_hook_safe(
                    global_game_manager_class,
                    get_global_language_method,
                    reinterpret_cast<void *>(replacement_global_get_language),
                    &g_original_global_get_language,
                    "GlobalGameManager.get_Lang");
        }
        size_t acquisition_counts[] = {0, 0, 0};
        size_t keyword_text_getter_count = 0;
        std::unordered_set<void *> acquisition_pointers;
        bool acquisition_ready = class_get_methods != nullptr && method_get_name != nullptr &&
                method_get_param_count != nullptr && method_get_return_type != nullptr &&
                method_get_param != nullptr &&
                type_get_name != nullptr && il2cpp_free != nullptr &&
                class_get_parent != nullptr && class_get_fields != nullptr &&
                field_get_name != nullptr && field_get_type != nullptr &&
                field_get_value != nullptr && field_set_value != nullptr;
        if (acquisition_ready) {
            for (const AcquisitionTarget &target : acquisition_targets) {
                const bool allow_zero_arg_getters =
                        target.name == "TextData_IntroduceCharacter";
                for (void *cur_klass = target.klass; cur_klass != nullptr;
                     cur_klass = allow_zero_arg_getters ? class_get_parent(cur_klass) : nullptr) {
                    const char *cur_name =
                            class_get_name == nullptr ? nullptr : class_get_name(cur_klass);
                    if (cur_name != nullptr && strcmp(cur_name, "Object") == 0) break;
                    void *iterator = nullptr;
                    const void *method = nullptr;
                    while ((method = class_get_methods(cur_klass, &iterator)) != nullptr) {
                        const char *method_name = method_get_name(method);
                        if (method_name == nullptr ||
                            (strncmp(method_name, "Get", 3) != 0 &&
                             strncmp(method_name, "get_", 4) != 0)) {
                            continue;
                        }
                        char *return_name = type_get_name(method_get_return_type(method));
                        bool returns_string = return_name != nullptr &&
                                strcmp(return_name, "System.String") == 0;
                        if (return_name != nullptr) il2cpp_free(return_name);
                        uint32_t parameter_count = method_get_param_count(method);
                        bool selected_formatter =
                                (parameter_count >= 1 && parameter_count <= 2) ||
                                (allow_zero_arg_getters && parameter_count == 0);
                        if (!returns_string || !selected_formatter) continue;
                        std::string first_param_type;
                        if (parameter_count >= 1) {
                            char *first_param_name =
                                    type_get_name(method_get_param(method, 0));
                            if (first_param_name != nullptr) {
                                first_param_type = first_param_name;
                                il2cpp_free(first_param_name);
                            }
                        }
                        std::string battle_hint_table;
                        bool battle_hint_id_method = false;
                        if (battle_hint_table_name(target.name, &battle_hint_table)) {
                            battle_hint_id_method = first_param_type == "System.Int32";
                        }
                        const bool keyword_text_id_method =
                                keyword_text_formatter_class(target.name) &&
                                strcmp(method_name, "GetText") == 0 &&
                                parameter_count == 1 &&
                                (first_param_type == "System.String" ||
                                 first_param_type == "System.Object[]");
                        void *pointer = nullptr;
                        memcpy(&pointer, method, sizeof(pointer));
                        if (pointer == nullptr || acquisition_pointers.count(pointer) != 0 ||
                            acquisition_counts[parameter_count] >= kAcquisitionSlots) {
                            continue;
                        }
                        if (!has_inline_hook_space(cur_klass, pointer)) {
                            if (keyword_text_id_method) {
                                if (keyword_text_getter_count >=
                                    kKeywordTextGetterSlots) {
                                    LT_LOGW("Text keyword GetText slot capacity full class=%s",
                                            target.name.c_str());
                                } else {
                                    const size_t keyword_slot =
                                            keyword_text_getter_count;
                                    const bool slot_hooked =
                                            install_method_info_hook(
                                                    method,
                                                    reinterpret_cast<void *>(
                                                            kKeywordTextGetterReplacements[
                                                                    keyword_slot]),
                                                    &g_keyword_text_getters[
                                                            keyword_slot]);
                                    LT_LOGI("Text keyword GetText slot install class=%s"
                                            " method=%s param0=%s success=%d"
                                            " slot=%zu original=%p",
                                            target.name.c_str(), method_name,
                                            first_param_type.c_str(), slot_hooked,
                                            keyword_slot,
                                            reinterpret_cast<void *>(
                                                    g_keyword_text_getters[
                                                            keyword_slot]));
                                    if (slot_hooked &&
                                        g_keyword_text_getters[keyword_slot] !=
                                                nullptr) {
                                        keyword_text_getter_count++;
                                        g_keyword_text_getter_classes[keyword_slot] =
                                                target.name;
                                        g_keyword_text_getter_object_arrays[keyword_slot] =
                                                first_param_type == "System.Object[]";
                                        acquisition_pointers.insert(pointer);
                                        continue;
                                    }
                                }
                            }
                            LT_LOGW("Skip unsafe adjacent text formatter class=%s method=%s"
                                    " argc=%u param0=%s pointer=%p",
                                    target.name.c_str(), method_name, parameter_count,
                                    first_param_type.c_str(), pointer);
                            continue;
                        }
                        size_t slot = acquisition_counts[parameter_count];
                        if (parameter_count == 0) {
                            MSHookFunction(pointer,
                                    reinterpret_cast<void *>(kAcquisition0Replacements[slot]),
                                    reinterpret_cast<void **>(&g_acquisition0[slot]));
                            if (g_acquisition0[slot] == nullptr) continue;
                        } else if (parameter_count == 1) {
                            MSHookFunction(pointer,
                                    reinterpret_cast<void *>(kAcquisition1Replacements[slot]),
                                    reinterpret_cast<void **>(&g_acquisition1[slot]));
                            if (g_acquisition1[slot] == nullptr) continue;
                        } else {
                            MSHookFunction(pointer,
                                    reinterpret_cast<void *>(kAcquisition2Replacements[slot]),
                                    reinterpret_cast<void **>(&g_acquisition2[slot]));
                            if (g_acquisition2[slot] == nullptr) continue;
                        }
                        if (battle_hint_id_method) {
                            if (parameter_count == 1) {
                                g_acquisition1_battle_hint_tables[slot] = battle_hint_table;
                            } else {
                                g_acquisition2_battle_hint_tables[slot] = battle_hint_table;
                            }
                        }
                        if (target.name == "TextData_Lyrics") {
                            if (parameter_count == 1) {
                                g_acquisition1_is_lyrics[slot] = true;
                            } else {
                                g_acquisition2_is_lyrics[slot] = true;
                            }
                        }
                        acquisition_pointers.insert(pointer);
                        acquisition_counts[parameter_count]++;
                        LT_LOGI("Text acquisition hook class=%s method=%s argc=%u pointer=%p"
                                " battleHint=%s",
                                target.name.c_str(), method_name, parameter_count, pointer,
                                battle_hint_id_method ? battle_hint_table.c_str() : "-");
                    }
                }
            }
        }
        g_hook_installed = g_original_tmp_set_text != nullptr;
        LT_LOGI("TMP translation hook installed=%d setter=%p/%p SetText1=%p/%p"
                " SetText2=%p/%p CharText=%p/%p CharTextRange=%p/%p"
                " CharArray=%p/%p CharArrayRange=%p/%p",
                g_hook_installed, tmp_pointer, reinterpret_cast<void *>(g_original_tmp_set_text),
                set_text_one_pointer, reinterpret_cast<void *>(g_original_tmp_set_text_one),
                set_text_string_pointer, reinterpret_cast<void *>(g_original_tmp_set_text_string),
                set_text_chars_pointer, reinterpret_cast<void *>(g_original_tmp_set_text_chars),
                set_text_chars_range_pointer,
                reinterpret_cast<void *>(g_original_tmp_set_text_chars_range),
                set_char_array_pointer, reinterpret_cast<void *>(g_original_tmp_set_char_array),
                set_char_array_range_pointer,
                reinterpret_cast<void *>(g_original_tmp_set_char_array_range));
        LT_LOGI("UI.Text translation hook setter=%p/%p",
                ui_pointer, reinterpret_cast<void *>(g_original_ui_set_text));
        LT_LOGI("TextMesh diagnostic hook setter=%p/%p",
                text_mesh_pointer,
                reinterpret_cast<void *>(g_original_text_mesh_set_text));
        LT_LOGI("GameObject activation refresh hook setter=%p/%p",
                game_object_set_active_pointer,
                reinterpret_cast<void *>(g_original_game_object_set_active));
        LT_LOGI("Japanese language hooks installed option=%p/%p global=%p/%p",
                get_language_pointer, reinterpret_cast<void *>(g_original_get_language),
                get_global_language_pointer,
                reinterpret_cast<void *>(g_original_global_get_language));
        LT_LOGI("Text acquisition hooks installed argc0=%zu argc1=%zu argc2=%zu ready=%d",
                acquisition_counts[0], acquisition_counts[1], acquisition_counts[2],
                acquisition_ready);
    } else if (!hook_ready) {
        LT_LOGW("TMP translation hook prerequisites missing text=%p setFont=%p createTmp=%p"
                " createDynamic=%p language=%p/%p strings=%p/%p/%p invoke=%p",
                tmp_pointer, tmp_set_font_pointer, create_tmp_font_pointer,
                create_dynamic_font_pointer, get_language_pointer, get_global_language_pointer,
                reinterpret_cast<void *>(string_length),
                reinterpret_cast<void *>(string_chars), reinterpret_cast<void *>(string_new_utf16),
                reinterpret_cast<void *>(runtime_invoke));
    }
    return tmp_method != nullptr && tmp_pointer != nullptr;
}

void *replacement_il2cpp_init(const char *domain_name) {
    void *domain = g_original_il2cpp_init(domain_name);
    MappedElfResolver resolver;
    bool resolved = resolver.open(g_il2cpp_path) && report_il2cpp_resolver(resolver, true);
    pthread_mutex_lock(&g_lock);
    g_resolver_reported = resolved;
    pthread_mutex_unlock(&g_lock);
    LT_LOGI("IL2CPP init boundary domain=%p translationReady=%d path=%s",
            domain, resolved, g_il2cpp_path);
    return domain;
}

void *replacement_unity_dlsym(void *handle, const char *name) {
    void *resolved = g_original_unity_dlsym(handle, name);
    if (name != nullptr && strcmp(name, "il2cpp_init") == 0 && resolved != nullptr) {
        g_original_il2cpp_init = reinterpret_cast<il2cpp_init_fn>(resolved);
        LT_LOGI("Unity requested il2cpp_init original=%p replacement=%p",
                resolved, reinterpret_cast<void *>(replacement_il2cpp_init));
        return reinterpret_cast<void *>(replacement_il2cpp_init);
    }
    return resolved;
}

bool install_global_dlsym_lifecycle_hook() {
    pthread_mutex_lock(&g_lock);
    if (g_probe_started) {
        pthread_mutex_unlock(&g_lock);
        return true;
    }
    pthread_mutex_unlock(&g_lock);
    void *target = dlsym(RTLD_DEFAULT, "dlsym");
    if (target == nullptr) return false;
    MSHookFunction(target, reinterpret_cast<void *>(replacement_unity_dlsym),
                   reinterpret_cast<void **>(&g_original_unity_dlsym));
    if (g_original_unity_dlsym == nullptr) {
        LT_LOGW("Unable to hook dlsym lifecycle target=%p", target);
        return false;
    }
    pthread_mutex_lock(&g_lock);
    g_probe_started = true;
    const char *real_lib_dir = getenv("V_LIMBUS_REAL_LIB_DIR");
    if (real_lib_dir != nullptr) {
        snprintf(g_il2cpp_path, sizeof(g_il2cpp_path), "%s/libil2cpp.so", real_lib_dir);
    }
    pthread_mutex_unlock(&g_lock);
    LT_LOGI("Hooked dlsym lifecycle target=%p trampoline=%p",
            target, reinterpret_cast<void *>(g_original_unity_dlsym));
    return true;
}

int mapping_protection(void *address) {
    FILE *maps = fopen("/proc/self/maps", "r");
    char line[PATH_MAX + 160] = {};
    uintptr_t target = reinterpret_cast<uintptr_t>(address);
    int protection = PROT_READ;
    while (maps != nullptr && fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long start = 0;
        unsigned long end = 0;
        char permissions[5] = {};
        if (sscanf(line, "%lx-%lx %4s", &start, &end, permissions) == 3 &&
            target >= start && target < end) {
            protection = 0;
            if (permissions[0] == 'r') protection |= PROT_READ;
            if (permissions[1] == 'w') protection |= PROT_WRITE;
            if (permissions[2] == 'x') protection |= PROT_EXEC;
            break;
        }
    }
    if (maps != nullptr) fclose(maps);
    return protection;
}

bool install_unity_dlsym_redirect(const char *il2cpp_path) {
    if (il2cpp_path == nullptr) return false;
    pthread_mutex_lock(&g_lock);
    if (g_probe_started) {
        pthread_mutex_unlock(&g_lock);
        return true;
    }
    pthread_mutex_unlock(&g_lock);
    std::string unity_path(il2cpp_path);
    size_t slash = unity_path.rfind('/');
    if (slash == std::string::npos) return false;
    unity_path.replace(slash + 1, std::string::npos, "libunity.so");
    MappedElfResolver resolver;
    if (!resolver.open(unity_path.c_str())) return false;
    void **slot = resolver.resolve_import_slot("dlsym");
    if (slot == nullptr || *slot == nullptr) return false;
    long page_size = sysconf(_SC_PAGESIZE);
    uintptr_t page = reinterpret_cast<uintptr_t>(slot) & ~(static_cast<uintptr_t>(page_size) - 1);
    int original_protection = mapping_protection(slot);
    if (mprotect(reinterpret_cast<void *>(page), static_cast<size_t>(page_size),
                 original_protection | PROT_WRITE) != 0) {
        LT_LOGW("Unable to write Unity dlsym import slot=%p errno=%d", slot, errno);
        return false;
    }
    g_original_unity_dlsym = reinterpret_cast<dlsym_fn>(*slot);
    __atomic_store_n(slot, reinterpret_cast<void *>(replacement_unity_dlsym), __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void *>(page), static_cast<size_t>(page_size), original_protection);
    pthread_mutex_lock(&g_lock);
    g_probe_started = true;
    snprintf(g_il2cpp_path, sizeof(g_il2cpp_path), "%s", il2cpp_path);
    pthread_mutex_unlock(&g_lock);
    LT_LOGI("Redirected Unity dlsym import slot=%p original=%p replacement=%p",
            slot, reinterpret_cast<void *>(g_original_unity_dlsym),
            reinterpret_cast<void *>(replacement_unity_dlsym));
    return true;
}

}  // namespace

void configure_limbus_translation_runtime(const char *active_index_pointer) {
    if (active_index_pointer == nullptr || active_index_pointer[0] != '/') {
        LT_LOGW("Reject invalid active index pointer");
        return;
    }
    pthread_mutex_lock(&g_lock);
    snprintf(g_active_pointer, sizeof(g_active_pointer), "%s", active_index_pointer);
    limbus_trace::configure(active_index_pointer);
    g_resolver_reported = false;
    g_probe_started = false;
    g_il2cpp_path[0] = 0;
    g_index.clear();
    g_rich_text_canonical_index.clear();
    g_terms.clear();
    g_fallback_index.clear();
    g_context_index.clear();
    extract366::catalog = limbus_extract::Index{};
    g_skill_titles.clear();
    g_event_paragraphs.clear();
    g_subtitle_index.clear();
    g_battle_hint_index.clear();
    g_keyword_alias_index.clear();
    g_keyword_name_index.clear();
    g_chinese_status_names.clear();
    g_package_line_breaks.clear();
    g_card_title_line_breaks.clear();
    g_line_fragment_index.clear();
    g_term_trie.clear();
    g_keyword_name_trie.clear();
    bool index_loaded = load_active_index();
    g_configured = index_loaded &&
            (!g_index.empty() || !g_terms.empty() || !g_fallback_index.empty() ||
             !g_context_index.empty() || !g_battle_hint_index.empty() ||
             !g_keyword_alias_index.empty() || !g_keyword_name_index.empty());
    if (!g_configured) {
        LT_LOGI("Pure vanilla mode active (no translation index loaded); skipping dlsym and IL2CPP inline hooks");
    }
    pthread_mutex_unlock(&g_lock);
}

void activate_limbus_translation_lifecycle_hook() {
    pthread_mutex_lock(&g_lock);
    bool active = g_configured &&
            (!g_index.empty() || !g_terms.empty() || !g_fallback_index.empty() ||
             !g_context_index.empty() || !g_battle_hint_index.empty() ||
             !g_keyword_alias_index.empty() || !g_keyword_name_index.empty());
    pthread_mutex_unlock(&g_lock);
    if (!active) return;
    install_global_dlsym_lifecycle_hook();
}

void on_limbus_translation_library_loaded(const char *name, void *handle) {
    if (handle != nullptr) probe_limbus_translation_runtime(name);
}

void probe_limbus_translation_runtime(const char *library_path) {
    if (!g_configured || library_path == nullptr || library_path[0] != '/' ||
        strstr(library_path, "libil2cpp.so") == nullptr) return;
    pthread_mutex_lock(&g_lock);
    snprintf(g_il2cpp_path, sizeof(g_il2cpp_path), "%s", library_path);
    pthread_mutex_unlock(&g_lock);
}
