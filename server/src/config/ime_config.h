#pragma once

#include "engine/core/fuzzy_pinyin_options.h"
#include "engine/core/scheme_type.h"
#include "engine/contracts/input_state_shortcuts.h"
#include <toml++/toml.h>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct VoiceInputConfig
{
    bool enabled = false;
    bool hotkey_ralt = true;
    bool hotkey_ctrl_f9 = true;
    bool hotkey_ctrl_win = false;
    bool hotkey_rctrl_ralt = false;
    bool hotkey_hold_space_lock = true;
    // 本机离线模型 id（voice-input/local_asr_catalog.h）；空表示尚未选择。
    std::string local_asr_model = "x-asr-zh-en-streaming";
    std::string language = "zh-cn";
    bool start_sound = true;
    bool end_sound = true;
    bool mute_system_audio = false;
    // 当本机流式识别时，把识别中的文字显示为文本服务框架行内预编辑。
    bool stream_inline_preedit = false;
    // tsf | sendinput | ctrl_v
    std::string commit_mode = "tsf";

};

struct NetworkProxyConfig
{
    std::string mode = "system"; // system（跟随系统）| none（直连）| custom（自定义 HTTP 代理）
    std::string server;          // custom 模式的 HTTP 代理，已规范化为 host:port
};

struct FrequencyAdjustmentConfig
{
    std::string mode = "promote"; // disabled | pin | halve | linear | promote
    int trigger_count = 1;
    int linear_step = 1;
};

void InitImeConfig();
void InvalidateImeConfigWriteTime();
void NotifyImeServerConfigChanged();
// 请求输入法后台进程重启（由 Watchdog 拉起）。返回是否成功送达。
bool NotifyImeServerRestart();
// 请求输入法后台进程以 stop exit code 退出（Watchdog 一起退出）。导入备份前用。
bool NotifyImeServerStopForBackup();
// 升级用：以新版模板为骨架重建配置。用户改过的值（与 baseline 中的旧默认值不同）保留，
// 其余跟随新默认值；模板里没有的旧键被丢弃。baseline 为空时一律保留用户值。
std::string MergeConfigIntoTemplate(const std::string &template_text, const std::string &user_text,
                                    const std::string &baseline_text);
bool ReloadImeConfigIfChanged();
const std::filesystem::path &GetImeConfigPath();
int GetConfiguredCandidatePageSize();
const std::string &GetConfiguredCandidateFont();
const std::string &GetConfiguredCandidateDefaultFont();
const std::vector<std::string> &GetConfiguredCandidateFallbackFonts();
std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies();
int GetConfiguredCandidateFontSize();
int GetConfiguredCandidateWindowPreeditFontSize();
bool GetConfiguredDiagnosticLogEnabled();
bool SetConfiguredDiagnosticLogEnabled(bool enabled);
bool GetConfiguredTsfDiagnosticLogEnabled();
bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled);
const std::string &GetConfiguredCandidateTextColor();
const std::string &GetConfiguredSettingsWindowLinger();
bool GetConfiguredSettingsLaunchAnimation();
const std::string &GetConfiguredCharacterSet();
bool SetConfiguredCharacterSet(const std::string &character_set);
bool GetConfiguredCharacterSetShortcutEnabled();
bool SetConfiguredCharacterSetShortcutEnabled(bool enabled);
// Shift+Enter commits the converted spelling. Turning it off leaves the chord to the plain
// Enter path, which commits the raw input.
bool GetConfiguredPinyinCommitShortcutEnabled();
bool SetConfiguredPinyinCommitShortcutEnabled(bool enabled);
// "chinese" | "english" — default CN/EN when activating this IME.
const std::string &GetConfiguredDefaultImeMode();
bool SetConfiguredDefaultImeMode(const std::string &mode);
// "app" | "global" — per-app memory vs unified CN/EN across apps.
const std::string &GetConfiguredImeModeScope();
bool SetConfiguredImeModeScope(const std::string &scope);
bool IsConfiguredImeModeScopeGlobal();
bool GetConfiguredSwitchLanguageShiftEnabled();
bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlEnabled();
bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled();
bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled);
using InputStateShortcutValues = std::array<std::string, FanyImeInputStateShortcuts::Definitions.size()>;
// Views over values for the contract's Validate/Resolve; valid while values lives.
inline FanyImeInputStateShortcuts::Values InputStateShortcutViews(const InputStateShortcutValues &values)
{
    FanyImeInputStateShortcuts::Values views;
    for (std::size_t i = 0; i < views.size(); ++i)
        views[i] = values[i];
    return views;
}
const InputStateShortcutValues &GetConfiguredInputStateShortcuts();
bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding);
// 造词时 Esc 只清未选拼音、保留已选词（小狼毫风格）；关闭时 Esc 直接整体取消。
bool GetConfiguredEscapeKeepsSelectedWord();
bool SetConfiguredEscapeKeepsSelectedWord(bool enabled);
const std::string &GetConfiguredTsfPreeditStyle();
bool GetConfiguredQuanpinAutocorrectTransposition();
bool SetConfiguredQuanpinAutocorrectTransposition(bool enabled);
bool GetConfiguredQuanpinAutocorrectNeighbor();
bool SetConfiguredQuanpinAutocorrectNeighbor(bool enabled);
bool GetConfiguredQuanpinAutocorrectDeletion();
bool SetConfiguredQuanpinAutocorrectDeletion(bool enabled);
bool GetConfiguredQuanpinAutocorrectInsertion();
bool SetConfiguredQuanpinAutocorrectInsertion(bool enabled);
bool GetConfiguredQuanpinAutocorrectMarker();
bool SetConfiguredQuanpinAutocorrectMarker(bool enabled);
// Fuzzy pinyin rules are flat [input] booleans ("fuzzy_z_zh", ...) so the settings page can
// bind them per key and the upgrade merge keeps user choices per key. Callers get the
// synthesized engine options and never touch the bitmask themselves.
// The master switch ("fuzzy_pinyin") gates GetConfiguredFuzzyPinyinOptions only: sessions see
// all-zero rules while it is off, but the stored rule choices stay intact so flipping it back
// on restores them.
// First enable seeds: SetConfiguredFuzzyPinyinEnabled(true) while the internal marker key
// "fuzzy_seeded" is still false batch-writes all 11 rules true plus the marker in one atomic
// file write. Later toggles only touch the master switch, so a user's pruned selection
// survives disable/enable cycles; the marker also prevents re-seeding an intentionally empty
// selection. The marker is never sent to the settings page.
bool GetConfiguredFuzzyPinyinEnabled();
bool SetConfiguredFuzzyPinyinEnabled(bool enabled);
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions();
// Rule bits without the master gate, for the settings snapshot: checkboxes must show the
// stored choices even while the master switch is off.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates();
// key is the config key without section, e.g. "fuzzy_n_l"; unknown keys return false.
bool SetConfiguredFuzzyPinyinRule(const std::string &key, bool enabled);
bool GetConfiguredFloatingToolbarEnabled();
bool SetConfiguredFloatingToolbarEnabled(bool enabled);
bool GetConfiguredCaretStateIndicatorEnabled();
bool SetConfiguredCaretStateIndicatorEnabled(bool enabled);
// Also announce the current mode when focus moves into another text field,
// in the same window or another one. Only meaningful while the indicator
// itself is enabled.
bool GetConfiguredCaretStateIndicatorOnFocus();
bool SetConfiguredCaretStateIndicatorOnFocus(bool enabled);
const std::string &GetConfiguredCaretStateIndicatorPosition();
bool SetConfiguredCaretStateIndicatorPosition(const std::string &position);
struct FloatingToolbarItemsConfig
{
    bool fullwidth = true;
    bool punctuation = true;
    bool character_set = true;
    bool emoji = true;
    bool settings = true;
};
const FloatingToolbarItemsConfig &GetConfiguredFloatingToolbarItems();
bool SetConfiguredFloatingToolbarItemEnabled(const std::string &item, bool enabled);
// User scale independent of system DPI (0.75 / 1.0 / 1.25 / 1.5).
double GetConfiguredFloatingToolbarScale();
// Icon box size in CSS px before user scale (16–28, default 24).
int GetConfiguredFloatingToolbarFontSize();
// Fade the toolbar out after it has been shown this many seconds (1–60,
// default 5) without hover; a CN/EN-style state change shows it again.
bool GetConfiguredFloatingToolbarAutoHide();
bool SetConfiguredFloatingToolbarAutoHide(bool enabled);
int GetConfiguredFloatingToolbarAutoHideDelay();
bool SetConfiguredFloatingToolbarAutoHideDelay(int seconds);
// Draw the toolbar's drop shadow (default on). Either way the bar itself can
// sit flush with a screen edge; the shadow margin may hang off the screen.
bool GetConfiguredFloatingToolbarShadow();
// DR Dict 词典联动（[dr_dict]）。enabled 是总开关，管候选右键菜单的「查词典」；两个快捷键各自另有开关，
// 总开关关着时它们也不生效（GetConfiguredDrDictLookup*Hotkey 已经把总开关算进去了）。
bool GetConfiguredDrDictEnabled();
bool GetConfiguredDrDictEnglishPopupSwitch();
bool SetConfiguredDrDictEnglishPopup(bool enabled);
bool GetConfiguredDrDictEnglishPopup();
bool SetConfiguredDrDictEnabled(bool enabled);
bool GetConfiguredDrDictLookupCandidateHotkeySwitch();
bool SetConfiguredDrDictLookupCandidateHotkey(bool enabled);
bool GetConfiguredDrDictLookupPreeditHotkeySwitch();
bool SetConfiguredDrDictLookupPreeditHotkey(bool enabled);
bool GetConfiguredDrDictLookupCandidateHotkey();
bool GetConfiguredDrDictLookupPreeditHotkey();
bool GetConfiguredPagingMinusEqualEnabled();
bool SetConfiguredPagingMinusEqualEnabled(bool enabled);
bool GetConfiguredPagingCommaPeriodEnabled();
bool SetConfiguredPagingCommaPeriodEnabled(bool enabled);
bool GetConfiguredPagingBracketsEnabled();
bool SetConfiguredPagingBracketsEnabled(bool enabled);
// Worker payload for PagingCommaPeriodChanged: "0|raw" / "1|pinyin" / "0|empty".
// Legacy TSF only reads data[0] as the paging flag and ignores the rest.
std::wstring FormatPagingCommaPeriodWorkerPayload();
bool GetConfiguredPagingTabEnabled();
bool SetConfiguredPagingTabEnabled(bool enabled);
bool GetConfiguredPagingPageUpDownEnabled();
bool SetConfiguredPagingPageUpDownEnabled(bool enabled);
// Mouse wheel over the candidate window. Default off: the wheel only reaches a
// never-focused NOACTIVATE host when Windows' "scroll inactive windows when I
// hover over them" is enabled, so this cannot be promised unconditionally.
bool GetConfiguredPagingMouseWheelEnabled();
bool SetConfiguredPagingMouseWheelEnabled(bool enabled);
bool GetConfiguredCandidateArrowNavigationEnabled();
bool SetConfiguredCandidateArrowNavigationEnabled(bool enabled);
bool GetConfiguredCandidateHorizontalArrowNavigationEnabled();
bool SetConfiguredCandidateHorizontalArrowNavigationEnabled(bool enabled);
// Worker payload for HorizontalArrowSelectionChanged: "1" when the setting is on and the layout is horizontal.
std::wstring FormatHorizontalArrowSelectionWorkerPayload();
bool GetConfiguredWordToCharacterEnabled();
bool SetConfiguredWordToCharacterEnabled(bool enabled);
std::string GetConfiguredWordToCharacterKeys();
bool SetConfiguredWordToCharacterKeys(const std::string &keys);
bool GetConfiguredSmartPunctuationEnabled();
bool SetConfiguredSmartPunctuationEnabled(bool enabled);
bool GetConfiguredSmartPunctuationSpaceConvertEnabled();
bool SetConfiguredSmartPunctuationSpaceConvertEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectDigitEnabled();
bool SetConfiguredSmartPunctuationDirectDigitEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectLetterEnabled();
bool SetConfiguredSmartPunctuationDirectLetterEnabled(bool enabled);
bool GetConfiguredSmartPunctuationRepeatToChineseEnabled();
bool SetConfiguredSmartPunctuationRepeatToChineseEnabled(bool enabled);
bool GetConfiguredPairedPunctuationEnabled();
bool SetConfiguredPairedPunctuationEnabled(bool enabled);
// 顿号自定义：中文标点下 \（input.enumeration_comma_backslash）和 /（input.enumeration_comma_slash）是否出「、」，
// 新装默认都开（升级用户的 / 由模板合并补成关），至少留一个，关掉最后一个的写入不收。
bool GetConfiguredEnumerationCommaBackslashEnabled();
bool SetConfiguredEnumerationCommaBackslashEnabled(bool enabled);
bool GetConfiguredEnumerationCommaSlashEnabled();
bool SetConfiguredEnumerationCommaSlashEnabled(bool enabled);
// Worker payload for EnumerationCommaKeysChanged (FanyImeEnumerationComma::PayloadFor).
std::wstring FormatEnumerationCommaWorkerPayload();
// "follow" | "chinese" | "english" — punctuation stays put when switching CN/EN.
const std::string &GetConfiguredPunctuationLock();
bool SetConfiguredPunctuationLock(const std::string &lock);
// Worker payload for PunctuationLockChanged: "0" follow / "1" Chinese / "2" English.
std::wstring FormatPunctuationLockWorkerPayload();
const std::string &GetConfiguredCandidateWindowLayout();
bool GetConfiguredCandidateWindowFollowCursor();
bool GetConfiguredCandidateWindowFitContent();
// 横排强制单行：候选框最宽放开到当前屏幕宽度（默认半屏），超出才换行；竖排不受影响。
bool GetConfiguredCandidateWindowSingleLine();
inline constexpr double kCandidateWindowFixedWidthRatioMin = 0.125;
inline constexpr double kCandidateWindowFixedWidthRatioMax = 0.75;
inline constexpr double kCandidateWindowFixedWidthRatioDefault = 0.25;
bool GetConfiguredCandidateWindowFixedWidth();
double GetConfiguredCandidateWindowFixedWidthRatio();
// 横排且开了固定宽度：分页按界面量出的每页实际个数走。
bool CandidateWindowFixedWidthActive();
bool GetConfiguredCandidateWindowFixedHeight();
bool GetConfiguredCandidateFixedBadge();
const std::string &GetConfiguredCandidateFixedBadgeStyle();
// AI 联想候选词的来源徽标样式（"robot" | "whale"），出厂 "robot"（🤖）。
const std::string &GetConfiguredCandidateSkin();
const std::string &GetConfiguredCandidateWindowPreeditStyle();
const std::string &GetConfiguredThemeMode();
const std::string &GetConfiguredThemeSettings();
const std::string &GetConfiguredThemeCand();
const std::string &GetConfiguredThemeFtb();
const std::string &GetConfiguredThemeMenu();
const std::string &GetConfiguredThemeEmoji();
const std::string &GetConfiguredThemeVoice();
// Resolve effective "dark" / "light" for a surface override ("follow" | "dark" | "light").
std::string ResolveConfiguredTheme(const std::string &surface_theme);
bool IsSystemAppsLightTheme();
// Returns a snapshot by value: the backing config is rewritten by the IPC worker thread while the voice control thread
// and the low-level keyboard hook read it, so callers must never hold a reference into it.
VoiceInputConfig GetConfiguredVoiceInput();
bool SetConfiguredVoiceInputString(const std::string &key, const std::string &value);
bool SetConfiguredVoiceInputBool(const std::string &key, bool value);
// Snapshot by value: download threads and the cloud worker read it while the settings host rewrites it.
NetworkProxyConfig GetConfiguredNetworkProxy();
bool SetConfiguredNetworkString(const std::string &key, const std::string &value);
// Accepts "host:port" or "http://host:port[/]"; returns the normalized "host:port", or an empty string when the
// value is not a usable HTTP proxy (other schemes such as socks5:// are rejected: WinHTTP cannot speak them).
std::string NormalizeNetworkProxyServer(const std::string &value);
const FrequencyAdjustmentConfig &GetConfiguredFrequencyAdjustment();
bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value);
bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value);
