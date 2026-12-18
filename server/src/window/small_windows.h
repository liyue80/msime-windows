#pragma once

// 候选窗、悬浮工具栏两个小窗口共用的 Server 侧状态：置顶顺序、皮肤重载、
// 工具栏的输入状态缓存。窗口本身由 msimeui 的 presenter 绘制。

#include <windows.h>

#include <cstdint>

// --- 置顶 ---

// 第一次真正显示时请求把两个小窗口提到 HWND_TOPMOST。两个宿主按固定间隔依次进入
// 置顶带（候选窗、工具栏）。
// 返回调用结束时置顶是否已经生效。
bool EnsureSmallWindowsTopmost(const wchar_t *reason);
// 两个宿主都已进入置顶带时为 true。分阶段置顶完成前的几秒里保持 false。
bool AreSmallWindowsTopmostApplied();
// --- 皮肤与主题 ---

// 皮肤、主题或候选窗布局改了：重新套用工具栏主题。候选窗在下一次显示时按配置自己
// 重新解析皮肤。
void ApplyConfiguredUiThemes();
// 强制重读同名皮肤包（设置页改了外部皮肤文件）。递增 GetCandidateSkinReloadRevision。
void ForceReloadConfiguredCandidateSkin();
// 每次强制重载加一，presenter 把它算进皮肤指纹，同名皮肤也会重新加载。
uint64_t GetCandidateSkinReloadRevision();

// --- 悬浮工具栏的输入状态 ---

// 这些入口总是先更新工具栏的状态缓存，再同步给工具栏 presenter。
void UpdateFtbCnEnAndPuncState(int cnEnState, int puncState);
void UpdateFtbCnEnAndDoubleSingleAndPuncState(int cnEnState, int doubleSingleByteState, int puncState,
                                              int capsLockState = 0);
void UpdateFtbPuncState(int puncState);
void UpdateFtbDoubleSingleByteState(int doubleSingleByteState);
void UpdateFtbCapsLockState(int enabled);
void UpdateFtbCharacterSetState();
// 把配置的可选按钮重新套到工具栏上并调整宿主尺寸。
void ApplyConfiguredFloatingToolbarItems();
