// 悬浮工具栏与光标状态角标配置：显隐、按钮项、缩放与字号，以及角标的开关、聚焦时显示和位置。
#include "window/caret_state_indicator_policy.h"
#include "config/ime_config_internal.h"
#include <cmath>
#include <string>

using namespace ime_config_detail;

bool GetConfiguredFloatingToolbarEnabled()
{
    return g_floating_toolbar_enabled;
}

bool SetConfiguredFloatingToolbarEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "floating_toolbar", enabled ? "true" : "false"))
    {
        return false;
    }
    g_floating_toolbar_enabled = enabled;
    return true;
}

bool GetConfiguredCaretStateIndicatorEnabled()
{
    return g_caret_state_indicator_enabled;
}

bool SetConfiguredCaretStateIndicatorEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "caret_state_indicator", enabled ? "true" : "false"))
    {
        return false;
    }
    g_caret_state_indicator_enabled = enabled;
    return true;
}

bool GetConfiguredCaretStateIndicatorOnFocus()
{
    return g_caret_state_indicator_on_focus;
}

bool SetConfiguredCaretStateIndicatorOnFocus(bool enabled)
{
    if (!WriteConfiguredValue("general", "caret_state_indicator_on_focus", enabled ? "true" : "false"))
    {
        return false;
    }
    g_caret_state_indicator_on_focus = enabled;
    return true;
}

const std::string &GetConfiguredCaretStateIndicatorPosition()
{
    return g_caret_state_indicator_position;
}

bool SetConfiguredCaretStateIndicatorPosition(const std::string &position)
{
    if (!FanyImeUi::IsValidCaretStatePosition(position))
        return false;
    if (!WriteConfiguredValue("general", "caret_state_indicator_position", EscapeTomlBasicString(position)))
        return false;
    g_caret_state_indicator_position = position;
    return true;
}

const FloatingToolbarItemsConfig &GetConfiguredFloatingToolbarItems()
{
    return g_floating_toolbar_items;
}

bool SetConfiguredFloatingToolbarItemEnabled(const std::string &item, bool enabled)
{
    bool *target = nullptr;
    if (item == "fullwidth")
        target = &g_floating_toolbar_items.fullwidth;
    else if (item == "punctuation")
        target = &g_floating_toolbar_items.punctuation;
    else if (item == "character_set")
        target = &g_floating_toolbar_items.character_set;
    else if (item == "emoji")
        target = &g_floating_toolbar_items.emoji;
    else if (item == "settings")
        target = &g_floating_toolbar_items.settings;
    else
        return false;

    if (!WriteConfiguredValue("general", "floating_toolbar_" + item, enabled ? "true" : "false"))
        return false;
    *target = enabled;
    return true;
}

bool GetConfiguredFloatingToolbarAutoHide()
{
    return g_floating_toolbar_auto_hide;
}

bool SetConfiguredFloatingToolbarAutoHide(bool enabled)
{
    if (!WriteConfiguredValue("general", "floating_toolbar_auto_hide", enabled ? "true" : "false"))
        return false;
    g_floating_toolbar_auto_hide = enabled;
    return true;
}

int GetConfiguredFloatingToolbarAutoHideDelay()
{
    return g_floating_toolbar_auto_hide_delay;
}

bool SetConfiguredFloatingToolbarAutoHideDelay(int seconds)
{
    if (seconds < kFloatingToolbarAutoHideDelayMin || seconds > kFloatingToolbarAutoHideDelayMax)
        return false;
    if (!WriteConfiguredValue("general", "floating_toolbar_auto_hide_delay", std::to_string(seconds)))
        return false;
    g_floating_toolbar_auto_hide_delay = seconds;
    return true;
}


bool SetConfiguredFloatingToolbarShadow(bool enabled)
{
    if (!WriteConfiguredValue("general", "floating_toolbar_shadow", enabled ? "true" : "false"))
        return false;
    g_floating_toolbar_shadow = enabled;
    return true;
}
