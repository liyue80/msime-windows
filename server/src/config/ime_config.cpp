#include "ime_config.h"
#include "config/ime_config_internal.h"
#include "window/caret_state_indicator_policy.h"
#include "window/candidate_view_model.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>
#include "utils/common_utils.h"
#include "global/globals.h"
#include "engine/core/data_path.h"
#include "engine/contracts/input_state_shortcuts.h"

using namespace ime_config_detail;

namespace ime_config_detail
{
std::string g_character_set = "simplified";
std::string g_default_ime_mode = "chinese";
std::string g_ime_mode_scope = "app";
bool g_switch_language_shift_enabled = true;
bool g_switch_language_ctrl_enabled = false;
bool g_switch_language_ctrl_alt_space_enabled = true;
bool g_character_set_shortcut_enabled = true;
bool g_commit_pinyin_shift_enter_enabled = true;
InputStateShortcutValues g_input_state_shortcuts = [] {
    InputStateShortcutValues values;
    const auto defaults = FanyImeInputStateShortcuts::Defaults();
    for (std::size_t i = 0; i < values.size(); ++i)
        values[i] = defaults[i];
    return values;
}();
int g_candidate_page_size = 6;
std::string g_candidate_font = "Noto Sans SC";
std::string g_candidate_default_font = "Microsoft YaHei";
std::vector<std::string> g_candidate_fallback_fonts = {"Noto Sans SC", "Microsoft YaHei"};
int g_candidate_font_size = 18;
int g_candidate_window_preedit_font_size = 15;
std::atomic_bool g_diagnostic_log_enabled{false};
std::atomic_bool g_tsf_diagnostic_log_enabled{false};
std::string g_candidate_text_color = "auto";
bool g_escape_keeps_selected_word = false;
std::string g_tsf_preedit_style = "raw";
bool g_quanpin_autocorrect_transposition = false;
bool g_quanpin_autocorrect_neighbor = false;
bool g_quanpin_autocorrect_deletion = false;
bool g_quanpin_autocorrect_insertion = false;
bool g_quanpin_autocorrect_marker = true;
std::uint32_t g_fuzzy_pinyin_rules = 0;
bool g_fuzzy_pinyin_enabled = false;
bool g_fuzzy_seeded = false;
bool g_floating_toolbar_enabled = true;
bool g_caret_state_indicator_enabled = false;
bool g_caret_state_indicator_on_focus = false;
std::string g_caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
FloatingToolbarItemsConfig g_floating_toolbar_items;
double g_floating_toolbar_scale = 1.0;
int g_floating_toolbar_font_size = kFloatingToolbarFontSizeDefault;
bool g_floating_toolbar_auto_hide = false;
int g_floating_toolbar_auto_hide_delay = kFloatingToolbarAutoHideDelayDefault;
bool g_floating_toolbar_shadow = true;
std::atomic<bool> g_dr_dict_enabled{false};
std::atomic<bool> g_dr_dict_english_popup{true};
std::atomic<bool> g_dr_dict_lookup_candidate_hotkey{false};
std::atomic<bool> g_dr_dict_lookup_preedit_hotkey{false};
bool g_paging_minus_equal_enabled = true;
bool g_paging_comma_period_enabled = false;
bool g_paging_brackets_enabled = false;
bool g_paging_tab_enabled = true;
bool g_paging_page_up_down_enabled = true;
bool g_paging_mouse_wheel_enabled = false;
bool g_candidate_arrow_navigation_enabled = true;
bool g_candidate_horizontal_arrow_navigation_enabled = false;
bool g_word_to_character_enabled = false;
std::string g_word_to_character_keys = "brackets";
bool g_smart_punctuation_enabled = false;
bool g_smart_punctuation_space_convert_enabled = false;
bool g_smart_punctuation_direct_digit_enabled = false;
bool g_smart_punctuation_direct_letter_enabled = false;
bool g_smart_punctuation_repeat_to_chinese_enabled = false;
bool g_paired_punctuation_enabled = true;
bool g_enumeration_comma_backslash_enabled = true;
bool g_enumeration_comma_slash_enabled = true;
std::string g_punctuation_lock = "follow";
std::string g_candidate_window_layout = "horizontal";
bool g_candidate_window_follow_cursor = true;
bool g_candidate_window_fit_content = false;
bool g_candidate_window_single_line = false;
bool g_candidate_window_fixed_width = false;
double g_candidate_window_fixed_width_ratio = kCandidateWindowFixedWidthRatioDefault;
bool g_candidate_window_fixed_height = false;
std::string g_candidate_skin = "fluent";
std::string g_candidate_window_preedit_style = "pinyin";
bool g_candidate_fixed_badge = true;
std::string g_candidate_fixed_badge_style = "paperclip";
std::string g_settings_window_linger = "off";
bool g_settings_launch_animation = true;
std::string g_theme_mode = "system";
std::string g_theme_settings = "follow";
std::string g_theme_cand = "follow";
std::string g_theme_ftb = "follow";
std::string g_theme_menu = "follow";
std::string g_theme_emoji = "follow";
std::string g_theme_voice = "follow";
std::shared_mutex g_voice_input_mutex;
VoiceInputConfig g_voice_input;
std::mutex g_network_proxy_mutex;
NetworkProxyConfig g_network_proxy;
FrequencyAdjustmentConfig g_frequency_adjustment;
std::filesystem::path g_config_path;
} // namespace ime_config_detail

namespace
{
std::optional<std::filesystem::file_time_type> g_config_last_write_time;
std::optional<std::uintmax_t> g_config_last_size;
std::optional<uint64_t> g_config_last_content_hash;
} // namespace

namespace ime_config_detail
{
VoiceInputConfig SnapshotVoiceInput()
{
    std::shared_lock<std::shared_mutex> lock(g_voice_input_mutex);
    return g_voice_input;
}

uint64_t HashFileContents(const std::filesystem::path &path)
{
    const std::string text = ReadFileText(path);
    uint64_t hash = 1469598103934665603ull;
    for (const unsigned char byte : text)
    {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

void RememberConfigWriteTime()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(g_config_path, error);
    if (!error)
        g_config_last_write_time = write_time;
    std::error_code size_error;
    const auto size = std::filesystem::file_size(g_config_path, size_error);
    if (!size_error)
    {
        g_config_last_size = size;
        g_config_last_content_hash = HashFileContents(g_config_path);
    }
    else
    {
        g_config_last_size.reset();
        g_config_last_content_hash.reset();
    }
}
} // namespace ime_config_detail

namespace
{
void PublishVoiceInput(VoiceInputConfig voice)
{
    std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
    g_voice_input = std::move(voice);
}

bool LoadImeConfig()
{
    try
    {
        std::ifstream input(g_config_path, std::ios::binary);
        if (!input)
            return false;
        const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (text.empty())
            return false;
        const toml::table tbl = toml::parse(text);

        const std::string character_set = tbl["input"]["character_set"].value_or(std::string("simplified"));
        g_character_set = character_set == "traditional" ? "traditional" : "simplified";
        const std::string mode = tbl["input"]["default_ime_mode"].value_or(std::string("chinese"));
        g_default_ime_mode = mode == "english" ? "english" : "chinese";
        const std::string scope = tbl["input"]["ime_mode_scope"].value_or(std::string("app"));
        g_ime_mode_scope = scope == "global" ? "global" : "app";

        g_quanpin_autocorrect_transposition = tbl["quanpin"]["autocorrect_transposition"].value_or(false);
        g_quanpin_autocorrect_neighbor = tbl["quanpin"]["autocorrect_neighbor"].value_or(false);
        g_quanpin_autocorrect_deletion = tbl["quanpin"]["autocorrect_deletion"].value_or(false);
        g_quanpin_autocorrect_insertion = tbl["quanpin"]["autocorrect_insertion"].value_or(false);
        g_quanpin_autocorrect_marker = tbl["quanpin"]["autocorrect_marker"].value_or(true);
        g_fuzzy_pinyin_enabled = tbl["input"]["fuzzy_pinyin"].value_or(false);
        g_fuzzy_seeded = tbl["input"]["fuzzy_seeded"].value_or(false);
        g_fuzzy_pinyin_rules = 0;
        for (const auto &entry : kFuzzyPinyinRuleKeys)
            if (tbl["input"][entry.key].value_or(false))
                g_fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);

        g_floating_toolbar_enabled = tbl["general"]["floating_toolbar"].value_or(true);
        g_caret_state_indicator_enabled = tbl["general"]["caret_state_indicator"].value_or(false);
        g_caret_state_indicator_on_focus = tbl["general"]["caret_state_indicator_on_focus"].value_or(false);
        g_caret_state_indicator_position = tbl["general"]["caret_state_indicator_position"].value_or(
            std::string(FanyImeUi::kDefaultCaretStatePosition));
        if (!FanyImeUi::IsValidCaretStatePosition(g_caret_state_indicator_position))
            g_caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
        g_diagnostic_log_enabled.store(tbl["general"]["diagnostic_log"].value_or(
                                           tbl["general"]["candidate_window_diagnostic_log"].value_or(false)),
                                       std::memory_order_relaxed);
        g_tsf_diagnostic_log_enabled.store(tbl["general"]["tsf_diagnostic_log"].value_or(false),
                                           std::memory_order_relaxed);
        g_floating_toolbar_items.fullwidth = tbl["general"]["floating_toolbar_fullwidth"].value_or(true);
        g_floating_toolbar_items.punctuation = tbl["general"]["floating_toolbar_punctuation"].value_or(true);
        g_floating_toolbar_items.character_set = tbl["general"]["floating_toolbar_character_set"].value_or(true);
        g_floating_toolbar_items.emoji = tbl["general"]["floating_toolbar_emoji"].value_or(true);
        g_floating_toolbar_items.settings = tbl["general"]["floating_toolbar_settings"].value_or(true);
        g_floating_toolbar_auto_hide = tbl["general"]["floating_toolbar_auto_hide"].value_or(false);
        const int auto_hide_delay =
            tbl["general"]["floating_toolbar_auto_hide_delay"].value_or(kFloatingToolbarAutoHideDelayDefault);
        g_floating_toolbar_auto_hide_delay = auto_hide_delay >= kFloatingToolbarAutoHideDelayMin &&
                                                     auto_hide_delay <= kFloatingToolbarAutoHideDelayMax
                                                 ? auto_hide_delay
                                                 : kFloatingToolbarAutoHideDelayDefault;

        g_dr_dict_enabled.store(tbl["dr_dict"]["enabled"].value_or(false), std::memory_order_relaxed);
        g_dr_dict_lookup_candidate_hotkey.store(tbl["dr_dict"]["lookup_candidate_ctrl_shift_enter"].value_or(false),
                                                std::memory_order_relaxed);
        g_dr_dict_lookup_preedit_hotkey.store(tbl["dr_dict"]["lookup_preedit_ctrl_alt_enter"].value_or(false),
                                              std::memory_order_relaxed);
        g_dr_dict_english_popup.store(tbl["dr_dict"]["english_popup"].value_or(true), std::memory_order_relaxed);

        const auto legacy_paging_mode = tbl["general"]["paging_mode"].value<std::string>();
        g_paging_minus_equal_enabled =
            tbl["general"]["paging_minus_equal"].value_or(!legacy_paging_mode || *legacy_paging_mode == "-/=");
        g_paging_comma_period_enabled =
            tbl["general"]["paging_comma_period"].value_or(legacy_paging_mode && *legacy_paging_mode == ",/.");
        g_paging_brackets_enabled = tbl["general"]["paging_brackets"].value_or(false);
        g_paging_tab_enabled =
            tbl["general"]["paging_tab"].value_or(legacy_paging_mode && *legacy_paging_mode == "Shift+Tab/Tab");
        g_paging_page_up_down_enabled = tbl["general"]["paging_page_up_down"].value_or(true);
        g_paging_mouse_wheel_enabled = tbl["general"]["paging_mouse_wheel"].value_or(false);
        g_candidate_arrow_navigation_enabled = tbl["general"]["candidate_arrow_navigation"].value_or(true);
        g_candidate_horizontal_arrow_navigation_enabled =
            tbl["general"]["candidate_horizontal_arrow_navigation"].value_or(false);

        g_word_to_character_enabled = tbl["input"]["word_to_character"].value_or(false);
        g_word_to_character_keys = tbl["input"]["word_to_character_keys"].value_or(std::string("brackets"));
        if (g_word_to_character_keys != "minus_equal")
            g_word_to_character_keys = "brackets";
        if ((g_word_to_character_keys == "brackets" ? g_paging_brackets_enabled : g_paging_minus_equal_enabled) &&
            g_word_to_character_enabled)
            g_word_to_character_enabled = false;
        g_smart_punctuation_enabled = tbl["input"]["smart_punctuation"].value_or(false);
        g_smart_punctuation_space_convert_enabled = tbl["input"]["smart_punctuation_space_convert"].value_or(false);
        g_smart_punctuation_direct_digit_enabled = tbl["input"]["smart_punctuation_direct_digit"].value_or(false);
        g_smart_punctuation_direct_letter_enabled = tbl["input"]["smart_punctuation_direct_letter"].value_or(false);
        g_smart_punctuation_repeat_to_chinese_enabled =
            tbl["input"]["smart_punctuation_repeat_to_chinese"].value_or(false);
        g_paired_punctuation_enabled = tbl["input"]["paired_punctuation"].value_or(true);
        g_enumeration_comma_backslash_enabled = tbl["input"]["enumeration_comma_backslash"].value_or(true);
        g_enumeration_comma_slash_enabled = tbl["input"]["enumeration_comma_slash"].value_or(true);
        if (!g_enumeration_comma_backslash_enabled && !g_enumeration_comma_slash_enabled)
        {
            g_enumeration_comma_backslash_enabled = true;
            g_enumeration_comma_slash_enabled = true;
        }
        const std::string punctuation_lock = tbl["input"]["punctuation_lock"].value_or(std::string("follow"));
        g_punctuation_lock = punctuation_lock == "chinese" || punctuation_lock == "english" ? punctuation_lock : "follow";
        g_escape_keeps_selected_word = tbl["input"]["escape_keeps_selected_word"].value_or(false);

        const auto legacy = tbl["keybindings"]["switch_language"].as_array();
        bool legacy_shift = true;
        bool legacy_ctrl_alt_space = true;
        if (legacy)
        {
            legacy_shift = false;
            legacy_ctrl_alt_space = false;
            for (const auto &item : *legacy)
            {
                const auto value = item.value<std::string>();
                if (!value)
                    continue;
                if (*value == "Shift")
                    legacy_shift = true;
                else if (*value == "Ctrl+Alt+Space")
                    legacy_ctrl_alt_space = true;
            }
        }
        g_switch_language_shift_enabled = tbl["keybindings"]["switch_language_shift"].value_or(legacy_shift);
        g_switch_language_ctrl_enabled = tbl["keybindings"]["switch_language_ctrl"].value_or(false);
        g_switch_language_ctrl_alt_space_enabled =
            tbl["keybindings"]["switch_language_ctrl_alt_space"].value_or(legacy_ctrl_alt_space);
        g_character_set_shortcut_enabled = tbl["keybindings"]["toggle_character_set_ctrl_shift_f"].value_or(true);
        g_commit_pinyin_shift_enter_enabled = tbl["keybindings"]["commit_pinyin_shift_enter"].value_or(true);
        for (std::size_t i = 0; i < g_input_state_shortcuts.size(); ++i)
        {
            const auto &definition = FanyImeInputStateShortcuts::Definitions[i];
            const auto value = tbl["keybindings"][definition.key];
            g_input_state_shortcuts[i] = value ? value.value_or(std::string(FanyImeKeyChord::InvalidValue))
                                               : std::string(definition.defaultBinding);
        }
        const auto valid_mode = [](const std::string &mode) {
            return mode == "disabled" || mode == "pin" || mode == "halve" || mode == "linear" || mode == "promote";
        };
        const std::string freq_mode = tbl["frequency_adjustment"]["mode"].value_or(std::string("promote"));
        g_frequency_adjustment.mode = valid_mode(freq_mode) ? freq_mode : "promote";
        const int trigger = tbl["frequency_adjustment"]["trigger_count"].value_or(1);
        const int step = tbl["frequency_adjustment"]["linear_step"].value_or(1);
        g_frequency_adjustment.trigger_count = trigger >= 1 && trigger <= 10 ? trigger : 1;
        g_frequency_adjustment.linear_step = step >= 1 && step <= 10 ? step : 1;

        g_tsf_preedit_style = "raw";
        RefreshEffectiveTsfPreeditStyle();

        VoiceInputConfig voice;
        voice.enabled = tbl["voice_input"]["voice_input"].value_or(false);
        voice.hotkey_ralt = tbl["voice_input"]["hotkey_ralt"].value_or(true);
        voice.hotkey_ctrl_f9 = tbl["voice_input"]["hotkey_ctrl_f9"].value_or(true);
        voice.hotkey_ctrl_win = tbl["voice_input"]["hotkey_ctrl_win"].value_or(false);
        voice.hotkey_rctrl_ralt = tbl["voice_input"]["hotkey_rctrl_ralt"].value_or(false);
        voice.hotkey_hold_space_lock = tbl["voice_input"]["hotkey_hold_space_lock"].value_or(true);
        voice.local_asr_model =
            tbl["voice_input"]["local_asr_model"].value_or(std::string("x-asr-zh-en-streaming"));
        voice.language = tbl["voice_input"]["language"].value_or(std::string("zh-cn"));
        const bool legacy_notification_sound = tbl["voice_input"]["notification_sound"].value_or(true);
        voice.start_sound = tbl["voice_input"]["start_sound"].value_or(legacy_notification_sound);
        voice.end_sound = tbl["voice_input"]["end_sound"].value_or(legacy_notification_sound);
        voice.mute_system_audio = tbl["voice_input"]["mute_system_audio"].value_or(false);
        voice.stream_inline_preedit = tbl["voice_input"]["stream_inline_preedit"].value_or(false);
        voice.commit_mode = tbl["voice_input"]["commit_mode"].value_or(std::string("tsf"));
        if (voice.commit_mode != "tsf" && voice.commit_mode != "sendinput" && voice.commit_mode != "ctrl_v")
            voice.commit_mode = "tsf";
        PublishVoiceInput(std::move(voice));

        {
            NetworkProxyConfig proxy;
            proxy.mode = tbl["network"]["proxy_mode"].value_or(std::string("system"));
            if (proxy.mode != "system" && proxy.mode != "none" && proxy.mode != "custom")
                proxy.mode = "system";
            proxy.server = NormalizeNetworkProxyServer(tbl["network"]["proxy_server"].value_or(std::string()));
            std::lock_guard<std::mutex> proxy_lock(g_network_proxy_mutex);
            g_network_proxy = std::move(proxy);
        }
        RememberConfigWriteTime();
        return true;
    }
    catch (const toml::parse_error &)
    {
        return false;
    }
}
} // namespace

namespace ime_config_detail
{
} // namespace ime_config_detail

void InvalidateImeConfigWriteTime()
{
    g_config_last_write_time.reset();
}

void InitImeConfig()
{
    g_config_path = std::filesystem::path(CommonUtils::get_ime_config_dir_w()) / L"config.toml";
    std::error_code create_error;
    std::filesystem::create_directories(g_config_path.parent_path(), create_error);
    CommonUtils::ensure_ime_data_writable();
    RecoverLegacyAcpMangledConfig();
    SyncConfigWithInstalledTemplate();
    (void)LoadImeConfig();
}

bool ReloadImeConfigIfChanged()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(g_config_path, error);
    bool config_changed = !error && !(g_config_last_write_time && write_time == *g_config_last_write_time);
    if (!error && !config_changed)
    {
        std::error_code size_error;
        const auto size = std::filesystem::file_size(g_config_path, size_error);
        if (!size_error && g_config_last_size && size != *g_config_last_size)
            config_changed = true;
        else if (!size_error && g_config_last_content_hash && g_config_last_size && size == *g_config_last_size &&
                 HashFileContents(g_config_path) != *g_config_last_content_hash)
            config_changed = true;
    }
    if (!config_changed)
        return false;
    return LoadImeConfig();
}

const std::filesystem::path &GetImeConfigPath()
{
    return g_config_path;
}
