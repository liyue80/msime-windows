#include "settings/native/native_settings_pages.h"

// 悬浮工具栏设置：仅保留功能开关与组件选择；外观固定为内置 Fluent。
namespace native_settings
{
namespace
{
const char *const kToolbarItems[5] = {"fullwidth", "punctuation", "character_set", "emoji", "settings"};
const wchar_t *const kToolbarLabels[5] = {L"全角 / 半角", L"中英文标点", L"简繁切换", L"表情与符号", L"设置"};
} // namespace

VisualPtr BuildFloatingToolbarPage(PageContext &context)
{
    PageBuilder page(L"悬浮工具栏");

    page.AddSection(MakeRows({
        MakeRow(L"在桌面显示悬浮工具栏", L"快速访问输入法状态与常用功能",
                BindToggle(context, "general.floating_toolbar")),
        MakeRow(L"自动隐藏工具栏",
                L"工具栏显示一段时间无交互后淡出隐藏；鼠标悬停不隐藏，切换中英等状态变化时重新显示",
                BindToggle(context, "general.floating_toolbar_auto_hide")),
        MakeRow(L"自动隐藏延时", L"工具栏显示多久后开始淡出（秒）",
                BindStepper(context, "general.floating_toolbar_auto_hide_delay", 1, 60)),
    }));

    page.AddSection(MakeRows({
        MakeRow(L"光标状态提示", L"在文字光标附近短暂显示输入法状态，可与悬浮工具栏同时开启", nullptr),
        MakeRow(L"切换输入法状态时提示", L"切换输入模式、全半角或中英文标点时显示",
                BindToggle(context, "general.caret_state_indicator")),
        MakeRow(L"切换输入框时提示",
                L"焦点移到另一个输入框时（包括同一窗口内和其他窗口中的），也提示当前中英文状态",
                BindToggle(context, "general.caret_state_indicator_on_focus")),
        MakeRow(L"提示位置", L"选择光标状态提示显示在光标的哪个方向",
                BindDropdown(context, "general.caret_state_indicator_position",
                             Options({{"top-left", L"左上方"},
                                      {"top", L"正上方"},
                                      {"top-right", L"右上方"},
                                      {"bottom-left", L"左下方"},
                                      {"bottom", L"正下方"},
                                      {"bottom-right", L"右下方"}}))),
    }));

    std::vector<VisualPtr> items;
    items.push_back(MakeRow(L"工具栏组件", L"勾选要显示在悬浮工具栏中的功能", nullptr));
    for (int i = 0; i < 5; ++i)
        items.push_back(BindCheck(context, kToolbarLabels[i], std::string("general.floating_toolbar_") + kToolbarItems[i]));
    page.AddSection(MakeRows(items));
    return page.Build();
}
} // namespace native_settings
