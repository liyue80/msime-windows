#include "engine/contracts/webview/validator.h"
#include "config/ime_config.h"
#include "engine/core/data_path.h"
#include "global/globals.h"
#include "resource/resource.h"
#include "settings/settings_launcher.h"
#include "settings/local_asr_download.h"
#include "voice-input/local_asr_catalog.h"
#include "settings/default_input_method.h"
#include "settings/game_compat_name.h"
#include "settings/profile_icon.h"
#include "settings/input_method_install.h"
#include "settings/dictionary_manager.h"
#include "settings/native/native_settings_window.h"
#include "settings/user_data_backup.h"

#include "msimeui/DeviceResources.h"
#include "settings/serial_task_queue.h"
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include "utils/common_utils.h"
#include "utils/single_instance.h"

#include <boost/json.hpp>
#include <dwmapi.h>
#include <nlohmann/json.hpp>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")

namespace json = boost::json;

namespace
{
constexpr wchar_t kWindowClass[] = L"MetasequoiaImeSettingsWindow";
constexpr wchar_t kWindowTitle[] = L"Metasequoia IME Settings";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\MetasequoiaImeSettings.SingleInstance";
constexpr UINT kActivateExistingWindow = WM_APP + 1;
constexpr UINT kOpenAboutSection = WM_APP + 2;
constexpr UINT kScanSkinCatalog = WM_APP + 3;
constexpr UINT kWorkerCompleted = WM_APP + 4;
// Sent by settings_launcher.cpp (the Server exiting) and by the installer: close for real.
constexpr UINT kQuitSettings = WM_APP + 5;
// Server 的语音提示框点了「打开设置」：激活并停在语音输入页。与 settings_launcher.cpp 同值。
constexpr UINT kOpenVoiceSection = WM_APP + 7;
// Timer 1 is msimeui's caret blink in the Direct2D window, so ours start elsewhere.
constexpr UINT_PTR kConfigReloadTimer = 0x5301;
constexpr UINT_PTR kLingerTimer = 0x5302;
// Server 重启后主动刷新快照的短时定时器；不重启设置进程。
constexpr UINT_PTR kRestartRefreshTimer = 0x5303;
constexpr int kRestartRefreshTicks = 10; // 500ms × 10 = 5s，覆盖 Watchdog 拉起 Server 的时间

// The Direct2D settings window (msimeui). Null until wWinMain builds it.
std::unique_ptr<native_settings::SettingsWindow> g_native;

bool g_window_minimized = false;
// 启动参数指定的首页（--about / --voice），空串表示默认页。窗口建好后清空。
std::string g_initial_page;
HWND g_settings_hwnd = nullptr;
std::unique_ptr<SerialTaskQueue> g_worker;
bool g_closing = false;
bool g_lingering = false;
bool g_reload_pending = false;
bool g_theme_refresh_pending = false;
bool g_settings_light = false;
// restartServer 之后主动刷新的剩余次数。
int g_restart_refresh_remaining = 0;
// A DPI rebuild recreates the About page, so page-local button state cannot be
// the only guard against a second import queueing behind the first one.
std::atomic<bool> g_user_data_backup_busy{false};
// 设置窗口后台驻留时间的 UI 线程副本（固定为关闭后立即退出）。
std::string g_settings_window_linger = "off";
std::wstring g_last_config_message;
bool g_worker_com_initialized = false; // worker-only
void CloseSettings(HWND hwnd);
void HideSettings(HWND hwnd);

// The settings window is ready to receive host messages.
bool FrontendReady()
{
    return static_cast<bool>(g_native);
}

// Host -> window message: the settings window consumes the webview-contract JSON.
bool PostToPage(const std::wstring &message)
{
    if (!g_native)
        return false;
    g_native->OnHostMessage(message);
    return true;
}

// 宿主侧的失败提示走窗口内的 toast，不弹系统 MessageBox：后者的字体随系统界面语言，
// 英文系统上中文渲染很差，也和设置窗口的外观对不上。只在 UI 线程调用。
void ShowSettingsFailure(const std::wstring &message)
{
    if (g_native)
        g_native->ShowToast(message, false);
}

// 给页面回一条只在宿主侧产生的消息。契约里的 server 段是穷举的，新类型必须同时写进
// engine/contracts/webview/messages.json，否则 Validate 会拒。
void PostToSettingsPage(const json::value &message)
{
    if (!g_native)
        return;
    PostToPage(string_to_wstring(json::serialize(message)));
}

// restartServer 的回执。页面那个「3 秒后恢复按钮」的定时器挂在设置窗口上，窗口一隐藏
// 就随之失效，按钮会永远停在「重启中…」，所以由宿主在重启流程里统一发这一条。
void PostRestartServerDone(bool ok)
{
    PostToSettingsPage(
        json::value{{"type", "restartServerDone"}, {"protocolVersion", metasequoia::webview::Version}, {"ok", ok}});
}

void TraceStartup(const char *stage)
{
    static const bool enabled = [] {
        wchar_t value[8]{};
        return GetEnvironmentVariableW(L"METASEQUOIA_IME_SETTINGS_TRACE", value, 8) > 0 && value[0] == L'1';
    }();
    if (!enabled)
        return;
    static const LONGLONG start = [] {
        FILETIME creation{}, exit{}, kernel{}, user{};
        GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
        return static_cast<LONGLONG>((static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime);
    }();
    FILETIME now_ft{};
    GetSystemTimePreciseAsFileTime(&now_ft);
    const LONGLONG now =
        static_cast<LONGLONG>((static_cast<ULONGLONG>(now_ft.dwHighDateTime) << 32) | now_ft.dwLowDateTime);
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::filesystem::path path = std::filesystem::path(temp) / L"metasequoia-settings-startup.log";
    FILE *file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"a") == 0 && file)
    {
        fprintf(file, "%lu %8.1f ms  %s\n", GetCurrentProcessId(), static_cast<double>(now - start) / 10000.0, stage);
        fclose(file);
    }
}

void ShowSection(const char *page)
{
    if (g_native)
    {
        g_native->ShowPage(page);
    }
}

void ApplySettingsChromeTheme(HWND hwnd = nullptr)
{
    const HWND target = hwnd ? hwnd : g_settings_hwnd;
    const bool light = g_settings_light;
    if (target)
    {
        BOOL dark = light ? FALSE : TRUE;
        DwmSetWindowAttribute(target, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
}

void ResetTitlebarHoverAfterVisibilityChange()
{
    if (g_native)
    {
        g_native->ResetTransientState();
    }
}



// The provider registry as sent to the settings page: one entry per user-defined service. Built-in
// ids stay config.toml-authoritative, so their endpoint/model come from the parsed config rather
// than a possibly-stale store copy. Every token comes from config.toml; the store holds none.
std::size_t InputStateShortcutIndex(const std::string &path)
{
    using namespace FanyImeInputStateShortcuts;
    for (std::size_t i = 0; i < Definitions.size(); ++i)
        if (path == "keybindings." + std::string(Definitions[i].key))
            return i;
    return Definitions.size();
}

bool IsInputStateShortcutPath(const std::string &path)
{
    return InputStateShortcutIndex(path) < FanyImeInputStateShortcuts::Definitions.size();
}

nlohmann::json BuildInputStateShortcutMetadata()
{
    using namespace FanyImeInputStateShortcuts;
    const auto &configured = GetConfiguredInputStateShortcuts();
    const Values values = InputStateShortcutViews(configured);
    nlohmann::json actions = nlohmann::json::array(), reserved = nlohmann::json::array(),
                   warnings = nlohmann::json::array(), keys = nlohmann::json::array();
    for (std::size_t i = 0; i < Definitions.size(); ++i)
    {
        const auto &d = Definitions[i];
        actions.push_back(
            nlohmann::json{{"key", std::string(d.key)},
                           {"label", std::string(d.label)},
                           {"editor", std::string(d.editor)},
                           {"defaultBinding", std::string(d.defaultBinding)},
                           // A non-string value has no binding to show; problem explains it.
                           {"binding", configured[i] == FanyImeKeyChord::InvalidValue ? std::string() : configured[i]},
                           {"problem", std::string(Validate(i, values[i], values))}});
    }
    for (const auto &rule : Reserved)
        reserved.push_back(nlohmann::json{{"binding", std::string(rule.binding)}, {"label", std::string(rule.label)}});
    for (const auto &rule : Warnings)
        warnings.push_back(nlohmann::json{{"binding", std::string(rule.binding)}, {"label", std::string(rule.label)}});
    for (const auto &key : FanyImeKeyChord::NamedKeys)
        keys.push_back(
            nlohmann::json{{"code", std::string(key.name)}, {"vk", key.key}, {"label", std::string(key.label)}});
    return {{"actions", std::move(actions)},
            {"reserved", std::move(reserved)},
            {"warnings", std::move(warnings)},
            {"keys", std::move(keys)}};
}

std::wstring BuildConfigMessage()
{
    const VoiceInputConfig &voice = GetConfiguredVoiceInput();
    const NetworkProxyConfig network_proxy = GetConfiguredNetworkProxy();
    const FrequencyAdjustmentConfig &frequency = GetConfiguredFrequencyAdjustment();
    const FloatingToolbarItemsConfig &toolbar = GetConfiguredFloatingToolbarItems();
    const metasequoia::FuzzyPinyinOptions fuzzy_rules = GetConfiguredFuzzyPinyinRuleStates();
    nlohmann::json payload = {
        {"type", "configSnapshot"},
        {"data",
         {{"input",
            {{"character_set", GetConfiguredCharacterSet()},
            {"default_ime_mode", GetConfiguredDefaultImeMode()},
            {"ime_mode_scope", GetConfiguredImeModeScope()},
            {"escape_keeps_selected_word", GetConfiguredEscapeKeepsSelectedWord()},
            {"word_to_character", GetConfiguredWordToCharacterEnabled()},
            {"word_to_character_keys", GetConfiguredWordToCharacterKeys()},
            {"smart_punctuation", GetConfiguredSmartPunctuationEnabled()},
            {"smart_punctuation_space_convert", GetConfiguredSmartPunctuationSpaceConvertEnabled()},
            {"smart_punctuation_direct_digit", GetConfiguredSmartPunctuationDirectDigitEnabled()},
            {"smart_punctuation_direct_letter", GetConfiguredSmartPunctuationDirectLetterEnabled()},
            {"smart_punctuation_repeat_to_chinese", GetConfiguredSmartPunctuationRepeatToChineseEnabled()},
            {"paired_punctuation", GetConfiguredPairedPunctuationEnabled()},
            {"enumeration_comma_backslash", GetConfiguredEnumerationCommaBackslashEnabled()},
            {"enumeration_comma_slash", GetConfiguredEnumerationCommaSlashEnabled()},
            {"punctuation_lock", GetConfiguredPunctuationLock()},
            {"fuzzy_pinyin", GetConfiguredFuzzyPinyinEnabled()},
            {"fuzzy_z_zh", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::Z_ZH)},
            {"fuzzy_c_ch", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::C_CH)},
            {"fuzzy_s_sh", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::S_SH)},
            {"fuzzy_n_l", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::N_L)},
            {"fuzzy_f_h", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::F_H)},
            {"fuzzy_r_l", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::R_L)},
            {"fuzzy_an_ang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::AN_ANG)},
            {"fuzzy_en_eng", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::EN_ENG)},
            {"fuzzy_in_ing", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::IN_ING)},
            {"fuzzy_ian_iang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::IAN_IANG)},
            {"fuzzy_uan_uang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::UAN_UANG)}}},
          {"general",
           {{"diagnostic_log", GetConfiguredDiagnosticLogEnabled()},
            {"candidate_window_diagnostic_log", GetConfiguredDiagnosticLogEnabled()},
            {"tsf_diagnostic_log", GetConfiguredTsfDiagnosticLogEnabled()},
            {"floating_toolbar", GetConfiguredFloatingToolbarEnabled()},
            {"caret_state_indicator", GetConfiguredCaretStateIndicatorEnabled()},
            {"caret_state_indicator_on_focus", GetConfiguredCaretStateIndicatorOnFocus()},
            {"caret_state_indicator_position", GetConfiguredCaretStateIndicatorPosition()},
            {"floating_toolbar_fullwidth", toolbar.fullwidth},
            {"floating_toolbar_punctuation", toolbar.punctuation},
            {"floating_toolbar_character_set", toolbar.character_set},
            {"floating_toolbar_emoji", toolbar.emoji},
            {"floating_toolbar_settings", toolbar.settings},
            {"floating_toolbar_auto_hide", GetConfiguredFloatingToolbarAutoHide()},
            {"floating_toolbar_auto_hide_delay", GetConfiguredFloatingToolbarAutoHideDelay()},
            {"paging_minus_equal", GetConfiguredPagingMinusEqualEnabled()},
            {"paging_comma_period", GetConfiguredPagingCommaPeriodEnabled()},
            {"paging_brackets", GetConfiguredPagingBracketsEnabled()},
            {"paging_tab", GetConfiguredPagingTabEnabled()},
            {"paging_page_up_down", GetConfiguredPagingPageUpDownEnabled()},
            {"paging_mouse_wheel", GetConfiguredPagingMouseWheelEnabled()},
            {"candidate_arrow_navigation", GetConfiguredCandidateArrowNavigationEnabled()},
            {"candidate_horizontal_arrow_navigation", GetConfiguredCandidateHorizontalArrowNavigationEnabled()}}},
          {"keybindings",
           {{"switch_language_shift", GetConfiguredSwitchLanguageShiftEnabled()},
            {"switch_language_ctrl", GetConfiguredSwitchLanguageCtrlEnabled()},
            {"switch_language_ctrl_alt_space", GetConfiguredSwitchLanguageCtrlAltSpaceEnabled()},
            {"toggle_character_set_ctrl_shift_f", GetConfiguredCharacterSetShortcutEnabled()},
            {"commit_pinyin_shift_enter", GetConfiguredPinyinCommitShortcutEnabled()},
            {"input_state_shortcuts", BuildInputStateShortcutMetadata()}}},
          {"frequency_adjustment",
           {{"mode", frequency.mode}, {"trigger_count", frequency.trigger_count}, {"linear_step", frequency.linear_step}}},
          {"dr_dict",
           {{"enabled", GetConfiguredDrDictEnabled()},
            {"lookup_candidate_ctrl_shift_enter", GetConfiguredDrDictLookupCandidateHotkeySwitch()},
            {"lookup_preedit_ctrl_alt_enter", GetConfiguredDrDictLookupPreeditHotkeySwitch()},
            {"english_popup", GetConfiguredDrDictEnglishPopupSwitch()}}},
          {"voice_input",
           {{"enabled", voice.enabled},
            {"hotkey_ralt", voice.hotkey_ralt},
            {"hotkey_ctrl_f9", voice.hotkey_ctrl_f9},
            {"hotkey_ctrl_win", voice.hotkey_ctrl_win},
            {"hotkey_rctrl_ralt", voice.hotkey_rctrl_ralt},
            {"hotkey_hold_space_lock", voice.hotkey_hold_space_lock},
            {"local_asr_model", voice.local_asr_model},
            {"local_asr_status", [] {
                 nlohmann::json statuses = nlohmann::json::object();
                 for (const auto &[model_id, status] : local_asr_download::GetStatuses())
                     statuses[model_id] = nlohmann::json{{"state", status.state},
                                                         {"progress", status.progress},
                                                         {"error", status.error},
                                                         {"detail", status.detail},
                                                         {"modelInstalled", status.model_installed}};
                 return statuses;
             }()},
            {"local_asr_catalog", [] {
                 nlohmann::json catalog = nlohmann::json::array();
                 for (const auto &entry : local_asr::Catalog())
                 {
                     catalog.push_back(nlohmann::json{{"id", entry.id},
                                                      {"title", entry.title},
                                                      {"description", entry.description},
                                                      {"sizeHint", entry.size_hint},
                                                      {"memoryHint", entry.memory_hint},
                                                      {"license", entry.license},
                                                      {"url", local_asr::SourceUrl(entry.archive)},
                                                      {"needsVad", local_asr::NeedsVad(entry)}});
                 }
                 return catalog;
             }()},
            {"local_asr_runtime_url", local_asr::SourceUrl(local_asr::RuntimeArchive())},
            {"local_asr_vad_url", local_asr::SourceUrl(local_asr::VadModel())},
            {"language", voice.language},
            {"start_sound", voice.start_sound},
            {"end_sound", voice.end_sound},
            {"mute_system_audio", voice.mute_system_audio},
            {"notification_sound", voice.start_sound && voice.end_sound},
            {"stream_inline_preedit", voice.stream_inline_preedit},
            {"commit_mode", voice.commit_mode}}},
          {"network", {{"proxy_mode", network_proxy.mode}, {"proxy_server", network_proxy.server}}},
          {"quanpin",
           {{"autocorrect_transposition", GetConfiguredQuanpinAutocorrectTransposition()},
            {"autocorrect_neighbor", GetConfiguredQuanpinAutocorrectNeighbor()},
            {"autocorrect_deletion", GetConfiguredQuanpinAutocorrectDeletion()},
            {"autocorrect_insertion", GetConfiguredQuanpinAutocorrectInsertion()},
            {"autocorrect_marker", GetConfiguredQuanpinAutocorrectMarker()}}}}}};
    payload["protocolVersion"] = metasequoia::webview::Version;
    const std::string serialized = payload.dump();
    if (!metasequoia::webview::Validate(json::parse(serialized), "server"))
        throw std::runtime_error("Invalid config snapshot");
    return string_to_wstring(serialized);
}

SerialTaskQueue::Completion ConfigCompletion(bool force_snapshot = false)
{
    TraceStartup("worker: BuildConfigMessage begin");
    auto message = BuildConfigMessage();
    TraceStartup("worker: BuildConfigMessage end");
    const bool light = ResolveConfiguredTheme(GetConfiguredThemeSettings()) == "light";
    return [message = std::move(message), light, linger = GetConfiguredSettingsWindowLinger(), force_snapshot] {
        g_settings_light = light;
        g_settings_window_linger = linger;
        ApplySettingsChromeTheme();
        if (g_native)
            g_native->SetLightTheme(light);
        if (FrontendReady() && (force_snapshot || message != g_last_config_message))
        {
            if (PostToPage(message))
            {
                g_last_config_message = message;
                TraceStartup("ui: config posted to page");
            }
        }
        else if (!FrontendReady())
        {
            TraceStartup("ui: config dropped (window not ready)");
        }
    };
}

void PostConfig()
{
    if (!g_worker || g_closing)
        return;
    g_worker->Submit([] { return ConfigCompletion(); });
}

bool ApplyConfigUpdate(const json::object &data)
{
    const std::string path = json::value_to<std::string>(data.at("path"));
    if (path == "input.character_set")
        return SetConfiguredCharacterSet(json::value_to<std::string>(data.at("value")));
    if (path == "input.default_ime_mode")
        return SetConfiguredDefaultImeMode(json::value_to<std::string>(data.at("value")));
    if (path == "input.ime_mode_scope")
        return SetConfiguredImeModeScope(json::value_to<std::string>(data.at("value")));
    if (path == "input.escape_keeps_selected_word")
        return SetConfiguredEscapeKeepsSelectedWord(json::value_to<bool>(data.at("value")));
    if (path == "input.word_to_character")
        return SetConfiguredWordToCharacterEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.word_to_character_keys")
        return SetConfiguredWordToCharacterKeys(json::value_to<std::string>(data.at("value")));
    if (path == "input.smart_punctuation")
        return SetConfiguredSmartPunctuationEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.smart_punctuation_space_convert")
        return SetConfiguredSmartPunctuationSpaceConvertEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.smart_punctuation_direct_digit")
        return SetConfiguredSmartPunctuationDirectDigitEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.smart_punctuation_direct_letter")
        return SetConfiguredSmartPunctuationDirectLetterEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.smart_punctuation_repeat_to_chinese")
        return SetConfiguredSmartPunctuationRepeatToChineseEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.paired_punctuation")
        return SetConfiguredPairedPunctuationEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.enumeration_comma_backslash")
        return SetConfiguredEnumerationCommaBackslashEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.enumeration_comma_slash")
        return SetConfiguredEnumerationCommaSlashEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.punctuation_lock")
        return SetConfiguredPunctuationLock(json::value_to<std::string>(data.at("value")));
    constexpr std::string_view input_section_prefix = "input.";
    constexpr std::string_view fuzzy_prefix = "input.fuzzy_";
    if (path == "input.fuzzy_pinyin")
        return SetConfiguredFuzzyPinyinEnabled(json::value_to<bool>(data.at("value")));
    if (path.rfind(fuzzy_prefix, 0) == 0)
        return SetConfiguredFuzzyPinyinRule(path.substr(input_section_prefix.size()),
                                            json::value_to<bool>(data.at("value")));
    if (path == "general.floating_toolbar")
        return SetConfiguredFloatingToolbarEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.caret_state_indicator")
        return SetConfiguredCaretStateIndicatorEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.caret_state_indicator_on_focus")
        return SetConfiguredCaretStateIndicatorOnFocus(json::value_to<bool>(data.at("value")));
    if (path == "general.caret_state_indicator_position")
        return SetConfiguredCaretStateIndicatorPosition(json::value_to<std::string>(data.at("value")));
    if (path == "general.diagnostic_log" || path == "general.candidate_window_diagnostic_log")
        return SetConfiguredDiagnosticLogEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.tsf_diagnostic_log")
        return SetConfiguredTsfDiagnosticLogEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.floating_toolbar_auto_hide")
        return SetConfiguredFloatingToolbarAutoHide(json::value_to<bool>(data.at("value")));
    if (path == "general.floating_toolbar_auto_hide_delay")
        return SetConfiguredFloatingToolbarAutoHideDelay(static_cast<int>(data.at("value").as_int64()));
    constexpr std::string_view toolbar_prefix = "general.floating_toolbar_";
    if (path.rfind(toolbar_prefix, 0) == 0)
        return SetConfiguredFloatingToolbarItemEnabled(path.substr(toolbar_prefix.size()),
                                                       json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.enabled")
        return SetConfiguredDrDictEnabled(json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.lookup_candidate_ctrl_shift_enter")
        return SetConfiguredDrDictLookupCandidateHotkey(json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.lookup_preedit_ctrl_alt_enter")
        return SetConfiguredDrDictLookupPreeditHotkey(json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.english_popup")
        return SetConfiguredDrDictEnglishPopup(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_minus_equal")
        return SetConfiguredPagingMinusEqualEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_tab")
        return SetConfiguredPagingTabEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_comma_period")
        return SetConfiguredPagingCommaPeriodEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_brackets")
        return SetConfiguredPagingBracketsEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_page_up_down")
        return SetConfiguredPagingPageUpDownEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_mouse_wheel")
        return SetConfiguredPagingMouseWheelEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.candidate_arrow_navigation")
        return SetConfiguredCandidateArrowNavigationEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.candidate_horizontal_arrow_navigation")
        return SetConfiguredCandidateHorizontalArrowNavigationEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_shift")
        return SetConfiguredSwitchLanguageShiftEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_ctrl")
        return SetConfiguredSwitchLanguageCtrlEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_ctrl_alt_space")
        return SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.toggle_character_set_ctrl_shift_f")
        return SetConfiguredCharacterSetShortcutEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.commit_pinyin_shift_enter")
        return SetConfiguredPinyinCommitShortcutEnabled(json::value_to<bool>(data.at("value")));
    if (const std::size_t index = InputStateShortcutIndex(path); index < FanyImeInputStateShortcuts::Definitions.size())
        return data.at("value").is_string() &&
               SetConfiguredInputStateShortcut(index, json::value_to<std::string>(data.at("value")));
    if (path.rfind("frequency_adjustment.", 0) == 0)
    {
        const std::string key = path.substr(21);
        const json::value &value = data.at("value");
        if (value.is_string())
            return SetConfiguredFrequencyAdjustmentString(key, json::value_to<std::string>(value));
        if (value.is_int64())
            return SetConfiguredFrequencyAdjustmentInt(key, static_cast<int>(value.as_int64()));
        return false;
    }
    if (path.rfind("voice_input.", 0) == 0)
    {
        const std::string key = path.substr(12);
        const json::value &value = data.at("value");
        if (value.is_bool())
            return SetConfiguredVoiceInputBool(key, json::value_to<bool>(value));
        if (value.is_string())
            return SetConfiguredVoiceInputString(key, json::value_to<std::string>(value));
        return false;
    }
    if (path.rfind("network.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredNetworkString(path.substr(std::string("network.").size()),
                                                               json::value_to<std::string>(value));
    }
    if (path == "quanpin.autocorrect_transposition")
        return SetConfiguredQuanpinAutocorrectTransposition(json::value_to<bool>(data.at("value")));
    if (path == "quanpin.autocorrect_neighbor")
        return SetConfiguredQuanpinAutocorrectNeighbor(json::value_to<bool>(data.at("value")));
    if (path == "quanpin.autocorrect_deletion")
        return SetConfiguredQuanpinAutocorrectDeletion(json::value_to<bool>(data.at("value")));
    if (path == "quanpin.autocorrect_insertion")
        return SetConfiguredQuanpinAutocorrectInsertion(json::value_to<bool>(data.at("value")));
    if (path == "quanpin.autocorrect_marker")
        return SetConfiguredQuanpinAutocorrectMarker(json::value_to<bool>(data.at("value")));
    return false;
}

bool CopyTextToClipboard(HWND hwnd, const std::wstring &text)
{
    if (!OpenClipboard(hwnd))
        return false;
    EmptyClipboard();

    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory)
    {
        CloseClipboard();
        return false;
    }

    void *destination = GlobalLock(memory);
    if (!destination)
    {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    memcpy(destination, text.c_str(), bytes);
    GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory))
    {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

void HandleClientMessage(HWND hwnd, const std::string &raw)
{
    if (g_closing || !g_worker)
        return;

    try
    {
        json::value value = json::parse(raw);
        if (!metasequoia::webview::Validate(value, "client", "settings"))
            return;
        const std::string type = json::value_to<std::string>(value.at("type"));
        if (type == "configRequest")
        {
            TraceStartup("ui: configRequest");
            // A snapshot sent before the new document installed its listener may be lost.
            g_last_config_message.clear();
            PostConfig();
        }
        else if (type == "openLogDirectory")
        {
            // Keep in sync with the writer in src/log/candidate_diag_log.cpp: the
            // diagnostics live under the data directory, not on the Desktop.
            const std::filesystem::path logs = std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"logs";
            std::error_code ec;
            std::filesystem::create_directories(logs, ec);
            if (!ec)
                ShellExecuteW(hwnd, L"open", logs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "localAsrModelDownload")
        {
            // 本地语音模型：缺什么补什么（运行库、VAD、模型），进度随快照回放，页面在忙碌态轮询。
            local_asr_download::StartDownload(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig();
        }
        else if (type == "localAsrModelImport")
        {
            const std::string model_id = json::value_to<std::string>(value.at("data").at("modelId"));
            const std::filesystem::path source = local_asr_download::PromptForFile(hwnd);
            if (!source.empty())
                local_asr_download::Import(model_id, source);
            PostConfig();
        }
        else if (type == "localAsrModelDelete")
        {
            local_asr_download::Delete(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig();
        }
        else if (type == "localAsrModelStatusRequest")
        {
            PostConfig();
        }
        else if (type == "configUpdate")
        {
            const auto data = value.at("data").as_object();
            g_worker->Submit([data] {
                const bool saved = ApplyConfigUpdate(data);
                const std::string path = json::value_to<std::string>(data.at("path"));
                // The shortcut editor waits for persisted state even for a failed/no-op write.
                const bool force_snapshot = IsInputStateShortcutPath(path);
                auto completion = ConfigCompletion(force_snapshot);
                return [saved, completion = std::move(completion)] {
                    completion();
                    if (!saved)
                        ShowSettingsFailure(L"设置保存失败，请重试");
                };
            });
        }
        else if (type == "restartServer")
        {
            // 入口已保证 g_worker 非空且未在关闭：从那里到这里只经过 JSON 解析和这次同步的
            // 管道写，都不泵消息，所以 g_closing / g_worker 中途不会变。若有哪个分支被改成
            // 会泵消息的等待，就要改回「发送后重新检查状态、不可用也发回执」的写法。
            const bool ok = NotifyImeServerRestart();
            if (!ok)
            {
                ShowSettingsFailure(L"未能重启输入法进程，请稍后重试");
            }
            else
            {
                // Watchdog 拉起新 Server 后才会落位 .gram.new；设置进程不会因为这次重启
                // 收到配置变化，所以在接下来几秒主动拉快照，待更新清掉或次数用完就停。
                // 不重启设置进程：避免单实例/重开时序问题和窗口闪现。
                g_restart_refresh_remaining = kRestartRefreshTicks;
                SetTimer(hwnd, kRestartRefreshTimer, 500, nullptr);
            }
            // 回执只有一个出口：无论重启是否成功，页面按 restartServerDone 恢复按钮。
            PostRestartServerDone(ok);
        }
        else if (type == "userDataBackupRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string action = json::value_to<std::string>(data.at("action"));
            const std::string path = json::value_to<std::string>(data.at("path"));
            const bool include_models = data.contains("includeModels") && data.at("includeModels").as_bool();
            const auto post_done = [](const std::string &action, const bool ok, const std::string &message) {
                json::value response = {{"type", "userDataBackupDone"},
                                        {"action", action},
                                        {"ok", ok},
                                        {"message", message},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (metasequoia::webview::Validate(response, "server"))
                    PostToPage(string_to_wstring(json::serialize(response)));
            };
            if (action != "export" && action != "import")
            {
                post_done(action, false, "未知的备份操作。");
            }
            else if (g_user_data_backup_busy.exchange(true))
            {
                // A DPI rebuild recreates the About page and its disabled buttons;
                // the process-wide flag keeps a second import from queueing behind
                // the first one and stopping/restarting the Server twice.
                post_done(action, false, "已有备份操作正在进行，请稍后再试。");
            }
            else
            {
                try
                {
                    g_worker->Submit([action, path, include_models, post_done]() -> SerialTaskQueue::Completion {
                        std::string message;
                        bool ok = false;
                        try
                        {
                            const SettingsUserDataBackup::Hooks hooks = SettingsUserDataBackup::ProductionHooks();
                            // Path conversion, the backup itself and the config reload all
                            // stay under this handler: an exception past it would escape the
                            // worker and leave the global busy flag set forever.
                            const std::filesystem::path target = std::filesystem::u8path(path);
                            if (action == "export")
                                ok = SettingsUserDataBackup::Export(target, include_models, hooks, message);
                            else
                                ok = SettingsUserDataBackup::Import(target, hooks, message);
                            // An import may have replaced config.toml even when a later step
                            // failed. Reloading on the worker keeps the settings process in
                            // step with the disk.
                            if (action == "import")
                                InitImeConfig();
                        }
                        catch (...)
                        {
                            ok = false;
                            message = "用户数据备份失败，请重试。";
                        }
                        return [action, ok, message = std::move(message), refresh = action == "import", post_done] {
                            g_user_data_backup_busy.store(false);
                            post_done(action, ok, message);
                            // g_worker may already be stopping after the window closed; PostConfig
                            // checks that itself and never touches a dead queue.
                            if (refresh)
                                PostConfig();
                        };
                    });
                }
                catch (...)
                {
                    g_user_data_backup_busy.store(false);
                    post_done(action, false, "用户数据备份失败，请重试。");
                }
            }
        }
        else if (type == "openExternalUrl")
        {
            const std::string url = json::value_to<std::string>(value.at("data"));
            if (url.rfind("https://", 0) == 0)
                ShellExecuteW(hwnd, L"open", string_to_wstring(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "copyText")
        {
            CopyTextToClipboard(hwnd, string_to_wstring(json::value_to<std::string>(value.at("data"))));
        }
        else if (type == "dictionaryRequest")
        {
            const auto data = value.at("data").as_object();
            g_worker->Submit([data]() -> SerialTaskQueue::Completion {
                json::value response;
                try
                {
                    response = SettingsDictionary::HandleRequest(data);
                }
                catch (...)
                {
                    response =
                        json::object{{"ok", false}, {"message", "词库操作失败，请重试"}, {"rows", json::array{}}};
                }
                auto &object = response.as_object();
                object["type"] = "dictionaryResponse";
                object["requestId"] = data.at("requestId");
                object["action"] = data.at("action");
                object["dictionary"] = data.at("dictionary");
                object["protocolVersion"] = metasequoia::webview::Version;
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid dictionary response");
                auto message = string_to_wstring(json::serialize(response));
                return [message = std::move(message)] { PostToPage(message); };
            });
        }
        else if (type == "defaultImeRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            if (action == "openSystemSettings")
                default_input_method::OpenSystemSettings(hwnd);
            // 设为默认会调用 input.dll 并复核注册表，放到工作线程，避免卡住设置窗口。
            g_worker->Submit([request_id, action]() -> SerialTaskQueue::Completion {
                bool ok = true;
                std::string message;
                if (action == "setDefault")
                {
                    ok = default_input_method::SetAsDefault(message);
                    if (ok)
                        message = "已设为默认输入法，水杉输入法在中文（简体）中排第一位。";
                }
                const default_input_method::Status status = default_input_method::QueryStatus();
                json::value response = {{"type", "defaultImeResponse"},
                                        {"requestId", request_id},
                                        {"action", action},
                                        {"ok", ok},
                                        {"message", message},
                                        {"enabled", status.enabled},
                                        {"isDefault", status.is_default},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid default IME response");
                auto serialized = string_to_wstring(json::serialize(response));
                return [serialized = std::move(serialized)] { PostToPage(serialized); };
            });
        }
        else if (type == "gameCompatRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            const bool enabled = data.contains("enabled") && data.at("enabled").as_bool();
            const std::wstring name =
                data.contains("name") ? string_to_wstring(json::value_to<std::string>(data.at("name"))) : L"";
            // Apply waits for the UAC prompt and the elevated instance; keep it off the window thread.
            g_worker->Submit([request_id, action, enabled, name, hwnd]() -> SerialTaskQueue::Completion {
                bool ok = true;
                std::string message;
                if (action == "apply")
                {
                    ok = game_compat_name::Apply(hwnd, enabled, name, message);
                    if (ok)
                        message = enabled ? "已应用。请完全退出并重新启动游戏后生效。"
                                          : "已恢复原名称。请重新启动游戏后生效。";
                }
                const game_compat_name::Status status = game_compat_name::QueryStatus();
                json::value response = {
                    {"type", "gameCompatResponse"},
                    {"requestId", request_id},
                    {"action", action},
                    {"ok", ok},
                    {"message", message},
                    {"enabled", status.enabled},
                    {"name", wstring_to_string(status.name)},
                    {"registeredName", wstring_to_string(status.registeredName)},
                    {"defaultName", wstring_to_string(std::wstring(game_compat_name::kDefaultName))},
                    {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid game compat response");
                auto serialized = string_to_wstring(json::serialize(response));
                return [serialized = std::move(serialized)] { PostToPage(serialized); };
            });
        }
        else if (type == "profileIconRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            const std::string icon = data.contains("icon") ? json::value_to<std::string>(data.at("icon")) : "";
            // The picker is modal on the window thread; conversion and the UAC wait run on the worker.
            std::filesystem::path image;
            bool cancelled = false;
            if (action == "import")
            {
                image = profile_icon::PromptForImage(hwnd);
                cancelled = image.empty();
            }
            const std::filesystem::path assets =
                std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"assets" / L"settings";
            g_worker->Submit(
                [request_id, action, icon, image, cancelled, assets, hwnd]() -> SerialTaskQueue::Completion {
                    bool ok = true;
                    std::string message;
                    if (action == "apply")
                    {
                        ok = profile_icon::ApplyBuiltin(hwnd, icon, assets, message);
                        if (ok)
                            message = "已更换输入法图标。";
                    }
                    else if (action == "import" && !cancelled)
                    {
                        ok = profile_icon::ApplyCustom(hwnd, image, message);
                        if (ok)
                            message = "已更换为自定义图标。";
                    }
                    const profile_icon::Status status = profile_icon::QueryStatus();
                    json::value response = {{"type", "profileIconResponse"},
                                            {"requestId", request_id},
                                            {"action", action},
                                            {"ok", ok},
                                            {"message", message},
                                            {"cancelled", cancelled},
                                            {"icon", status.choice},
                                            {"iconFile", wstring_to_string(status.iconFile)},
                                            {"protocolVersion", metasequoia::webview::Version}};
                    if (!metasequoia::webview::Validate(response, "server"))
                        throw std::runtime_error("Invalid profile icon response");
                    auto serialized = string_to_wstring(json::serialize(response));
                    return [serialized = std::move(serialized)] { PostToPage(serialized); };
                });
        }
    }
    catch (const std::exception &)
    {
        // Ignore malformed messages from the page; the next snapshot restores its state.
    }
}

// 隐藏或关闭窗口时按着的键不会再有抬起送到这里，不放掉抓取的话下一次抬起会落到隐藏的窗口上。
void ReleaseMouseCapture(HWND hwnd)
{
    if (GetCapture() == hwnd)
        ReleaseCapture();
}

int TopNonClientInset(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    RECT caption{}, no_caption{};
    AdjustWindowRectExForDpi(&caption, style, FALSE, ex_style, dpi);
    AdjustWindowRectExForDpi(&no_caption, style & ~WS_CAPTION, FALSE, ex_style, dpi);
    return no_caption.top - caption.top + GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// 重新露面：取消延迟退出，恢复渲染与配置轮询。
void CancelLinger(HWND hwnd)
{
    if (!g_lingering)
        return;
    g_lingering = false;
    KillTimer(hwnd, kLingerTimer);
    SetTimer(hwnd, kConfigReloadTimer, 300, nullptr);
}

void ActivateWindow(HWND hwnd)
{
    if (g_closing)
        return;
    CancelLinger(hwnd);
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
}

// 驻留时长（毫秒）：0 表示关闭即退出，std::nullopt 表示一直驻留。
std::optional<UINT> SettingsLingerTimeoutMs(const std::string &linger)
{
    if (linger == "forever")
        return std::nullopt;
    if (linger == "off")
        return 0u;
    unsigned minutes = 10;
    if (linger == "1m")
        minutes = 1;
    else if (linger == "5m")
        minutes = 5;
    else if (linger == "30m")
        minutes = 30;
    else if (linger == "60m")
        minutes = 60;
    return minutes * 60u * 1000u;
}

// 用户关闭窗口时走这里：按当前行为关闭后立即退出。
// 驻留期间重新打开不用再冷启动。隐藏期间停掉配置轮询，避免白拿 CPU。
void HideSettings(HWND hwnd)
{
    if (g_closing)
        return;
    const std::optional<UINT> linger_ms = SettingsLingerTimeoutMs(g_settings_window_linger);
    if (linger_ms == 0u)
    {
        CloseSettings(hwnd);
        return;
    }
    if (g_lingering)
    {
        ReleaseMouseCapture(hwnd);
        ShowWindow(hwnd, SW_HIDE);
        return;
    }
    g_lingering = true;
    // 窗口隐藏时保留的那一帧会在下次打开时先显示出来，带着高亮的标题栏按钮就会闪一下。
    // 窗口自己的关闭按钮已经在点击时清过，这里覆盖 Alt+F4 等不经过它的路径。
    ResetTitlebarHoverAfterVisibilityChange();
    KillTimer(hwnd, kConfigReloadTimer);
    ReleaseMouseCapture(hwnd);
    ShowWindow(hwnd, SW_HIDE);
    if (linger_ms)
        SetTimer(hwnd, kLingerTimer, *linger_ms, nullptr);
}

void CloseSettings(HWND hwnd)
{
    if (g_closing)
        return;
    g_closing = true;
    g_lingering = false;
    KillTimer(hwnd, kLingerTimer);
    KillTimer(hwnd, kConfigReloadTimer);
    KillTimer(hwnd, kRestartRefreshTimer);
    ReleaseMouseCapture(hwnd);
    ShowWindow(hwnd, SW_HIDE);
    if (g_worker)
        g_worker->Stop();
    else
        DestroyWindow(hwnd);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    // The Direct2D window paints and takes input itself; activation, lingering, the
    // worker and the timers are handled below.
    if (g_native)
    {
        LRESULT result = 0;
        if (g_native->HandleMessage(message, w_param, l_param, result))
            return result;
    }
    switch (message)
    {
    case kActivateExistingWindow:
        ActivateWindow(hwnd);
        return 0;
    case kOpenAboutSection:
        ActivateWindow(hwnd);
        ShowSection("about-settings");
        return 0;
    case kOpenVoiceSection:
        ActivateWindow(hwnd);
        ShowSection("voice");
        return 0;
    case kScanSkinCatalog:
        PostConfig();
        return 0;
    case WM_SETTINGCHANGE:
        if (l_param && lstrcmpiW(reinterpret_cast<LPCWSTR>(l_param), L"ImmersiveColorSet") == 0 && g_worker &&
            !g_closing && !g_theme_refresh_pending)
        {
            // 系统主题变化不会修改 config.toml，必须主动重算主题并在 UI 线程应用。
            // 快照里只有 theme_* 原始值，跟随系统时切换前后内容相同，必须强制推给页面才会重算预览。
            // 一次切换会连发几条广播，在途期间只排一次。
            g_theme_refresh_pending = true;
            g_worker->Submit([] {
                SerialTaskQueue::Completion completion;
                try
                {
                    completion = ConfigCompletion(true);
                }
                catch (...)
                { /* 不是用户操作，失败不弹框，下次广播或配置变化再同步。 */
                }
                return [completion = std::move(completion)] {
                    g_theme_refresh_pending = false;
                    if (completion)
                        completion();
                };
            });
        }
        break;
    case WM_NCCALCSIZE:
        if (w_param)
        {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(l_param);
            const LRESULT result = DefWindowProcW(hwnd, message, w_param, l_param);
            params->rgrc[0].top -= IsZoomed(hwnd) ? GetSystemMetrics(SM_CYCAPTION) : TopNonClientInset(hwnd);
            return result;
        }
        break;
    case WM_ERASEBKGND: {
        RECT client{};
        GetClientRect(hwnd, &client);
        const bool light = g_settings_light;
        HBRUSH brush = CreateSolidBrush(light ? RGB(243, 243, 243) : RGB(32, 32, 32));
        FillRect(reinterpret_cast<HDC>(w_param), &client, brush);
        DeleteObject(brush);
        return 1;
    }
    case WM_GETMINMAXINFO: {
        auto *info = reinterpret_cast<MINMAXINFO *>(l_param);
        const UINT dpi = GetDpiForWindow(hwnd);
        info->ptMinTrackSize = {MulDiv(600, dpi, 96), MulDiv(400, dpi, 96)};
        return 0;
    }
    case WM_SIZE: {
        const bool minimized = w_param == SIZE_MINIMIZED;
        if (minimized || g_window_minimized)
            ResetTitlebarHoverAfterVisibilityChange();
        g_window_minimized = minimized;
        break;
    }
    case WM_TIMER:
        if (w_param == kLingerTimer)
        {
            CloseSettings(hwnd);
            return 0;
        }
        if (w_param == kRestartRefreshTimer)
        {
            if (g_restart_refresh_remaining > 0)
                --g_restart_refresh_remaining;
            if (g_restart_refresh_remaining <= 0)
                KillTimer(hwnd, kRestartRefreshTimer);
            if (g_worker && !g_closing)
                PostConfig();
            return 0;
        }
        if (w_param == kConfigReloadTimer && g_worker && !g_closing && !g_reload_pending)
        {
            g_reload_pending = true;
            g_worker->Submit([] {
                SerialTaskQueue::Completion completion;
                try
                {
                    if (ReloadImeConfigIfChanged())
                        completion = ConfigCompletion();
                }
                catch (...)
                { /* Retry on the next timer tick; do not poison the queue. */
                }
                return [completion = std::move(completion)] {
                    g_reload_pending = false;
                    if (completion)
                        completion();
                };
            });
        }
        return 0;
    case kWorkerCompleted:
        if (g_worker)
        {
            g_worker->Drain(!g_closing);
            if (g_closing && g_worker->Stopped())
            {
                // The settings window leaves without destroying its window: see the
                // end of wWinMain for why the process must skip the TSF teardown.
                PostQuitMessage(0);
            }
        }
        return 0;
    case WM_CLOSE:
        HideSettings(hwnd);
        return 0;
    case kQuitSettings:
        CloseSettings(hwnd);
        return 0;
    case WM_DESTROY:
        g_closing = true;
        g_lingering = false;
        if (g_worker)
            g_worker->Stop();
        KillTimer(hwnd, kLingerTimer);
        KillTimer(hwnd, kConfigReloadTimer);
        KillTimer(hwnd, kRestartRefreshTimer);
        g_native.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w_param, l_param);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command)
{
    TraceStartup("wWinMain");
    // Per-user keyboard list entry, started by the installer as the original user; no window, no single-instance
    // check. Must come before the elevated half below: that one writes HKLM and must not touch HKCU.
    if (const int profile_result = input_method_install::RunRegisterProfileIfRequested(command_line);
        profile_result >= 0)
        return profile_result;
    // The elevated half of the game-compat switch: write HKLM and exit, no window, no single-instance check.
    if (const int elevated_result = game_compat_name::RunElevatedApplyIfRequested(command_line); elevated_result >= 0)
        return elevated_result;
    // The elevated half of the profile icon choice, same shape as the one above.
    if (const int icon_result = profile_icon::RunElevatedApplyIfRequested(command_line); icon_result >= 0)
        return icon_result;
    const std::wstring arguments = command_line ? command_line : L"";
    UINT open_section_message = kActivateExistingWindow;
    if (arguments.find(L"--about") != std::wstring::npos)
    {
        g_initial_page = "about-settings";
        open_section_message = kOpenAboutSection;
    }
    else if (arguments.find(L"--voice") != std::wstring::npos)
    {
        g_initial_page = "voice";
        open_section_message = kOpenVoiceSection;
    }
    // Older shortcuts may still pass --d2d / --webview2, which used to pick the renderer
    // for one run. There is only the Direct2D window now; both are ignored.
    // The Direct2D window's first frame spends ~200ms bringing up the GPU driver. Start
    // that now, alongside the config load and the page build; the window takes the
    // device when it first paints.
    msimeui::DeviceResources::PrewarmComposition();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com_result))
        return 1;

    // METASEQUOIA_IME_SETTINGS_INSTANCE gives a development build its own instance slot,
    // so it can run next to an installed copy that is open at the same time.
    std::wstring mutex_name = kSingleInstanceMutex;
    if (wchar_t suffix[64]{}; GetEnvironmentVariableW(L"METASEQUOIA_IME_SETTINGS_INSTANCE", suffix, 64) > 0)
        mutex_name += std::wstring(L".") + suffix;
    CommonUtils::SingleInstanceGuard single_instance(mutex_name.c_str());
    if (!single_instance.is_valid())
        return 1;
    if (single_instance.already_running())
    {
        HWND existing = FindWindowW(kWindowClass, nullptr);
        if (existing)
        {
            PostMessageW(existing, open_section_message, 0, 0);
            SetForegroundWindow(existing);
        }
        return 0;
    }

    WNDCLASSEXW window_class{sizeof(window_class)};
    window_class.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_IME_ICON));
    window_class.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SETTINGS_ICON));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&window_class))
        return 1;

    const UINT dpi = GetDpiForSystem();
    const int width = MulDiv(900, dpi, 96);
    const int height = MulDiv(710, dpi, 96);
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    HWND hwnd = CreateWindowExW(0, kWindowClass, kWindowTitle, WS_OVERLAPPEDWINDOW, x, y, width, height, nullptr,
                                nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    g_settings_hwnd = hwnd;
    g_worker = std::make_unique<SerialTaskQueue>([hwnd] { PostMessageW(hwnd, kWorkerCompleted, 0, 0); },
                                                 [] { ShowSettingsFailure(L"设置操作失败，请重试"); },
                                                 [] {
                                                     if (g_worker_com_initialized)
                                                         CoUninitialize();
                                                 });
    auto initial_config = std::make_shared<std::promise<bool>>();
    std::future<bool> initial_light = initial_config->get_future();
    g_worker->Submit([initial_config] {
        g_worker_com_initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        TraceStartup("worker: InitImeConfig begin");
        InitImeConfig();
        TraceStartup("worker: InitImeConfig end");
        // 上一次退出时没能落位的新版本在这里生效：此时还没有任何会话/映射。
        initial_config->set_value(ResolveConfiguredTheme(GetConfiguredThemeSettings()) == "light");
        return ConfigCompletion();
    });
    // 配置加载通常只要几毫秒，先等它拿到主题再画窗口，免得浅色主题先闪一下深色。
    // 等不到就按深色先亮出来，之后由 ConfigCompletion 切换。
    bool launch_animation = true;
    if (initial_light.wait_for(std::chrono::milliseconds(1000)) == std::future_status::ready)
    {
        try
        {
            g_settings_light = initial_light.get();
            // 拿到主题时 worker 上的 InitImeConfig 已经跑完，这里读配置全局量是安全的。
            launch_animation = GetConfiguredSettingsLaunchAnimation();
        }
        catch (...)
        {
        }
    }

    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_NONE;
    ApplySettingsChromeTheme(hwnd);
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    MARGINS margins{};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    // CreateWindow sends the initial WM_NCCALCSIZE before the DWM/custom-frame
    // attributes above are installed. Force a second frame calculation now;
    // otherwise the native caption remains until the first minimize/restore.
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    SetTimer(hwnd, kConfigReloadTimer, 300, nullptr);
    // The Direct2D window draws its first frame at once, so there is no splash.
    native_settings::SettingsWindow::Callbacks callbacks;
    callbacks.postToHost = [hwnd](const std::string &message) { HandleClientMessage(hwnd, message); };
    g_native = std::make_unique<native_settings::SettingsWindow>(hwnd, std::move(callbacks), g_initial_page);
    g_native->SetLightTheme(g_settings_light);
    g_native->SetLaunchAnimation(launch_animation);
    TraceStartup("ui: native window built");
    g_initial_page.clear();
    // Cloaked until the first frame is drawn, so the compositor never shows the
    // surface before it is painted (white, whatever the theme).
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    ShowWindow(hwnd, show_command == SW_HIDE ? SW_SHOWNORMAL : show_command);
    UpdateWindow(hwnd);
    cloak = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    TraceStartup("ui: native window shown");

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    g_worker.reset(); // Drain accepted writes even if the window was destroyed externally.
    // The Direct2D window is a focused Win32 window, so this thread is an ordinary
    // input client of the IME. Destroying the window or uninitializing COM lets TSF
    // deactivate the text service here, which reports a terminal deactivation, and
    // the Server hides the floating toolbar as if the user had switched input
    // methods. The window the user returns to may not re-activate, so the toolbar
    // stayed hidden until they clicked elsewhere. Every write has been drained
    // above; end the process without that teardown (no DestroyWindow, no
    // CoUninitialize), so the Server only sees the pipes close (a route suspension,
    // which leaves the toolbar alone).
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(message.wParam));
    return static_cast<int>(message.wParam);
}
