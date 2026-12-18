// 固定 Fluent 外观。产品不再提供皮肤切换或外观配置页，以下取值是内置 Fluent 的默认展示。
#include "config/ime_config_internal.h"
#include <Windows.h>
#include <winreg.h>
#include <array>
#include <string>
#include <vector>

namespace
{
const std::array<std::string, 2> kFallbackFonts = {"Noto Sans SC", "Microsoft YaHei"};
} // namespace

int GetConfiguredCandidatePageSize() { return 6; }

const std::string &GetConfiguredCandidateFont()
{
    static const std::string value = "Noto Sans SC";
    return value;
}

const std::string &GetConfiguredCandidateDefaultFont()
{
    static const std::string value = "Microsoft YaHei";
    return value;
}

const std::vector<std::string> &GetConfiguredCandidateFallbackFonts()
{
    static const std::vector<std::string> value(kFallbackFonts.begin(), kFallbackFonts.end());
    return value;
}

std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies() { return GetConfiguredCandidateFallbackFonts(); }
int GetConfiguredCandidateFontSize() { return 18; }
int GetConfiguredCandidateWindowPreeditFontSize() { return 15; }

const std::string &GetConfiguredCandidateTextColor()
{
    static const std::string value = "auto";
    return value;
}

const std::string &GetConfiguredCandidateWindowLayout()
{
    static const std::string value = "horizontal";
    return value;
}

bool GetConfiguredCandidateWindowFollowCursor() { return true; }
bool GetConfiguredCandidateWindowFitContent() { return false; }
bool GetConfiguredCandidateWindowSingleLine() { return false; }
bool GetConfiguredCandidateWindowFixedWidth() { return false; }
double GetConfiguredCandidateWindowFixedWidthRatio() { return kCandidateWindowFixedWidthRatioDefault; }
bool CandidateWindowFixedWidthActive() { return false; }
bool GetConfiguredCandidateWindowFixedHeight() { return false; }

const std::string &GetConfiguredCandidateSkin()
{
    static const std::string value = "fluent";
    return value;
}

const std::string &GetConfiguredCandidateWindowPreeditStyle()
{
    static const std::string value = "pinyin";
    return value;
}

bool GetConfiguredCandidateFixedBadge() { return true; }

const std::string &GetConfiguredCandidateFixedBadgeStyle()
{
    static const std::string value = "paperclip";
    return value;
}

const std::string &GetConfiguredSettingsWindowLinger()
{
    static const std::string value = "off";
    return value;
}

bool GetConfiguredSettingsLaunchAnimation() { return true; }
double GetConfiguredFloatingToolbarScale() { return 1.0; }
int GetConfiguredFloatingToolbarFontSize() { return 22; }
bool GetConfiguredFloatingToolbarShadow() { return true; }

bool IsSystemAppsLightTheme()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LONG result =
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && value != 0;
}

std::string ResolveConfiguredTheme(const std::string &)
{
    return IsSystemAppsLightTheme() ? "light" : "dark";
}

const std::string &GetConfiguredThemeMode()
{
    static const std::string value = "system";
    return value;
}
const std::string &GetConfiguredThemeSettings()
{
    static const std::string value = "follow";
    return value;
}
const std::string &GetConfiguredThemeCand()
{
    static const std::string value = "follow";
    return value;
}
const std::string &GetConfiguredThemeFtb()
{
    static const std::string value = "follow";
    return value;
}
const std::string &GetConfiguredThemeMenu()
{
    static const std::string value = "follow";
    return value;
}
const std::string &GetConfiguredThemeEmoji()
{
    static const std::string value = "follow";
    return value;
}
const std::string &GetConfiguredThemeVoice()
{
    static const std::string value = "follow";
    return value;
}
