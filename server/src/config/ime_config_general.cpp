// 通用功能开关：诊断日志、DR Dict 词典联动。
#include "config/ime_config_internal.h"
#include <atomic>
#include <string>

using namespace ime_config_detail;

bool GetConfiguredDiagnosticLogEnabled()
{
    return g_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredTsfDiagnosticLogEnabled()
{
    return g_tsf_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "tsf_diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_tsf_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictEnabled()
{
    return g_dr_dict_enabled.load(std::memory_order_relaxed);
}

bool GetConfiguredDrDictEnglishPopupSwitch()
{
    return g_dr_dict_english_popup.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictEnglishPopup(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "english_popup", enabled ? "true" : "false"))
        return false;
    g_dr_dict_english_popup.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictEnglishPopup()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictEnglishPopupSwitch();
}

bool SetConfiguredDrDictEnabled(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "enabled", enabled ? "true" : "false"))
        return false;
    g_dr_dict_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkeySwitch()
{
    return g_dr_dict_lookup_candidate_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupCandidateHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_candidate_ctrl_shift_enter", enabled ? "true" : "false"))
        return false;
    g_dr_dict_lookup_candidate_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupPreeditHotkeySwitch()
{
    return g_dr_dict_lookup_preedit_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupPreeditHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_preedit_ctrl_alt_enter", enabled ? "true" : "false"))
        return false;
    g_dr_dict_lookup_preedit_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupCandidateHotkeySwitch();
}

bool GetConfiguredDrDictLookupPreeditHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupPreeditHotkeySwitch();
}
