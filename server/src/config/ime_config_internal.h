#pragma once

// ime_config*.cpp 之间共享的内部声明：拆分前同在 ime_config.cpp 匿名命名空间里、
// 现在跨文件使用的配置状态、常量与辅助函数。只给 server/src/config/ime_config*.cpp 包含，
// 其他地方不要引用。

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>
#include "config/ime_config.h"

namespace ime_config_detail
{
constexpr int kCandidateFontSizeMin = 12;
constexpr int kCandidateFontSizeMax = 32;
constexpr double kFloatingToolbarScaleMin = 0.75;
constexpr double kFloatingToolbarScaleMax = 1.5;
constexpr int kFloatingToolbarFontSizeMin = 16;
constexpr int kFloatingToolbarFontSizeMax = 28;
constexpr int kFloatingToolbarFontSizeDefault = 22;
constexpr int kFloatingToolbarAutoHideDelayMin = 1;
constexpr int kFloatingToolbarAutoHideDelayMax = 60;
constexpr int kFloatingToolbarAutoHideDelayDefault = 5;

// Config key ↔ engine rule bit. The key mirrors the enumerator name lowercased, so the
// only mapping to review is this table; the bit position lives in the enum itself.
struct FuzzyPinyinRuleKey
{
    const char *key;
    metasequoia::FuzzyPinyinRule rule;
};
constexpr FuzzyPinyinRuleKey kFuzzyPinyinRuleKeys[] = {
    {"fuzzy_z_zh", metasequoia::FuzzyPinyinRule::Z_ZH},
    {"fuzzy_c_ch", metasequoia::FuzzyPinyinRule::C_CH},
    {"fuzzy_s_sh", metasequoia::FuzzyPinyinRule::S_SH},
    {"fuzzy_n_l", metasequoia::FuzzyPinyinRule::N_L},
    {"fuzzy_f_h", metasequoia::FuzzyPinyinRule::F_H},
    {"fuzzy_r_l", metasequoia::FuzzyPinyinRule::R_L},
    {"fuzzy_an_ang", metasequoia::FuzzyPinyinRule::AN_ANG},
    {"fuzzy_en_eng", metasequoia::FuzzyPinyinRule::EN_ENG},
    {"fuzzy_in_ing", metasequoia::FuzzyPinyinRule::IN_ING},
    {"fuzzy_ian_iang", metasequoia::FuzzyPinyinRule::IAN_IANG},
    {"fuzzy_uan_uang", metasequoia::FuzzyPinyinRule::UAN_UANG},
};

class ConfigFileLock
{
  public:
    ConfigFileLock()
    {
        handle_ = CreateMutexW(nullptr, FALSE, L"Local\\MetasequoiaIme.ConfigFile");
        if (handle_)
        {
            const DWORD result = WaitForSingleObject(handle_, 5000);
            locked_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        }
    }

    ~ConfigFileLock()
    {
        if (locked_)
            ReleaseMutex(handle_);
        if (handle_)
            CloseHandle(handle_);
    }

    explicit operator bool() const
    {
        return locked_;
    }

  private:
    HANDLE handle_ = nullptr;
    bool locked_ = false;
};


// 安装包装入的本版出厂模板，以及上次合并时用的那份模板（升级基线）。
const char *const kConfigTemplateFileName = "config.default.toml";
const char *const kConfigBaselineFileName = "config.base.toml";

using TomlAssignmentVisitor =
    std::function<void(const std::string &section, const std::string &key, size_t value_begin, size_t value_end)>;

struct ConfigValueUpdate
{
    std::string section;
    std::string key;
    std::string value;
};

// The key thread reads the language without the config lock.
extern std::string g_character_set;
extern std::string g_default_ime_mode;
extern std::string g_ime_mode_scope;
extern bool g_switch_language_shift_enabled;
extern bool g_switch_language_ctrl_enabled;
extern bool g_switch_language_ctrl_alt_space_enabled;
extern bool g_character_set_shortcut_enabled;
extern bool g_commit_pinyin_shift_enter_enabled;
extern InputStateShortcutValues g_input_state_shortcuts;
extern int g_candidate_page_size;
extern std::string g_candidate_font;
extern std::string g_candidate_default_font;
extern std::vector<std::string> g_candidate_fallback_fonts;
extern int g_candidate_font_size;
extern int g_candidate_window_preedit_font_size;
extern std::atomic_bool g_diagnostic_log_enabled;
extern std::atomic_bool g_tsf_diagnostic_log_enabled;
extern std::string g_candidate_text_color;
extern bool g_escape_keeps_selected_word;
extern std::string g_tsf_preedit_style;
extern bool g_quanpin_autocorrect_transposition;
extern bool g_quanpin_autocorrect_neighbor;
extern bool g_quanpin_autocorrect_deletion;
extern bool g_quanpin_autocorrect_insertion;
extern bool g_quanpin_autocorrect_marker;
extern std::uint32_t g_fuzzy_pinyin_rules;
extern bool g_fuzzy_pinyin_enabled;
extern bool g_fuzzy_seeded;
extern bool g_floating_toolbar_enabled;
extern bool g_caret_state_indicator_enabled;
extern bool g_caret_state_indicator_on_focus;
extern std::string g_caret_state_indicator_position;
extern FloatingToolbarItemsConfig g_floating_toolbar_items;
extern double g_floating_toolbar_scale;
extern int g_floating_toolbar_font_size;
extern bool g_floating_toolbar_auto_hide;
extern int g_floating_toolbar_auto_hide_delay;
extern bool g_floating_toolbar_shadow;
extern std::atomic<bool> g_dr_dict_enabled;
extern std::atomic<bool> g_dr_dict_english_popup;
extern std::atomic<bool> g_dr_dict_lookup_candidate_hotkey;
extern std::atomic<bool> g_dr_dict_lookup_preedit_hotkey;
extern bool g_paging_minus_equal_enabled;
extern bool g_paging_comma_period_enabled;
extern bool g_paging_brackets_enabled;
extern bool g_paging_tab_enabled;
extern bool g_paging_page_up_down_enabled;
extern bool g_paging_mouse_wheel_enabled;
extern bool g_candidate_arrow_navigation_enabled;
extern bool g_candidate_horizontal_arrow_navigation_enabled;
extern bool g_word_to_character_enabled;
extern std::string g_word_to_character_keys;
extern bool g_smart_punctuation_enabled;
extern bool g_smart_punctuation_space_convert_enabled;
extern bool g_smart_punctuation_direct_digit_enabled;
extern bool g_smart_punctuation_direct_letter_enabled;
extern bool g_smart_punctuation_repeat_to_chinese_enabled;
extern bool g_paired_punctuation_enabled;
extern bool g_enumeration_comma_backslash_enabled;
extern bool g_enumeration_comma_slash_enabled;
extern std::string g_punctuation_lock;
extern std::string g_candidate_window_layout;
extern bool g_candidate_window_follow_cursor;
extern bool g_candidate_window_fit_content;
extern bool g_candidate_window_single_line;
extern bool g_candidate_window_fixed_width;
extern double g_candidate_window_fixed_width_ratio;
extern bool g_candidate_window_fixed_height;
extern std::string g_candidate_skin;
extern std::string g_candidate_window_preedit_style;
extern bool g_candidate_fixed_badge;
extern std::string g_candidate_fixed_badge_style;
extern std::string g_settings_window_linger;
extern bool g_settings_launch_animation;
extern std::string g_theme_mode;
extern std::string g_theme_settings;
extern std::string g_theme_cand;
extern std::string g_theme_ftb;
extern std::string g_theme_menu;
extern std::string g_theme_emoji;
extern std::string g_theme_voice;
extern std::shared_mutex g_voice_input_mutex;
extern VoiceInputConfig g_voice_input;
extern std::mutex g_network_proxy_mutex;
extern NetworkProxyConfig g_network_proxy; // guarded by g_network_proxy_mutex
extern FrequencyAdjustmentConfig g_frequency_adjustment;
extern std::filesystem::path g_config_path;

// ime_config_input.cpp：把用户选的行内预编辑样式写进 GlobalSettings。
void RefreshEffectiveTsfPreeditStyle();
VoiceInputConfig SnapshotVoiceInput();
bool IsValidCandidateSkinId(const std::string &skin);
bool IsValidCandidateFixedBadgeStyle(const std::string &style);
void RememberConfigWriteTime();

// ime_config_toml.cpp
std::string EscapeTomlBasicString(const std::string &value);
bool ReplaceTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                          const std::string &replacement);
bool InsertTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                         const std::string &value);
std::string ReadFileText(const std::filesystem::path &path);
bool WriteFileBytes(const std::filesystem::path &path, const std::string &text);
bool WriteFileTextAtomically(const std::filesystem::path &path, const std::string &text);
bool TomlTextIsParseable(const std::string &text);
void ForEachTomlAssignment(const std::string &text, const TomlAssignmentVisitor &visit);
std::string MakeTomlAssignmentId(const std::string &section, const std::string &key);
std::map<std::string, std::string> ParseTomlAssignments(const std::string &text);


// ime_config_template.cpp
void RecoverLegacyAcpMangledConfig();
void SyncConfigWithInstalledTemplate();

// 配置文件的 FNV-1a 64 位摘要，用来在修改时间不可靠时判断内容是否真的变了。
uint64_t HashFileContents(const std::filesystem::path &path);

// ime_config_write.cpp
bool WriteConfiguredValues(const std::vector<ConfigValueUpdate> &updates);
bool WriteConfiguredValue(const std::string &section, const std::string &key, const std::string &replacement);
void NotifyImeServer(UINT windowMessage, const wchar_t *auxMessage, WPARAM wParam = 0);
} // namespace ime_config_detail
