#include "surface_theme_config.h"
#include "utils/common_utils.h"

#include <Windows.h>

namespace
{
bool IsWindowsAppsLight()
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
} // namespace

bool SurfaceThemeConfig::IsLight(const char *)
{
    return IsWindowsAppsLight();
}
