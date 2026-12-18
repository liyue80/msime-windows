#include "window/small_windows.h"

#include "config/ime_config.h"
#include "defines/globals.h"
#include "global/globals.h"
#include "log/ftb_diag_log.h"
#include "window/candidate_presenter.h"
#include "window/floating_toolbar_presenter.h"
#include "window/ime_windows.h"

namespace
{
bool smallWindowTopmostRequested = false;
bool smallWindowTopmostApplied = false;
// Guards against scheduling the staggered pin more than once.
bool smallWindowTopmostScheduled = false;

// The two small-window hosts enter the topmost band one at a time, on their
// own timers, rather than together, so no two hosts change bands in the same
// frame. Steps must stay listed in firing order: the timer id is the enum value,
// and the delays are indexed by it.
enum class SmallWindowTopmostStep
{
    Candidate,
    FloatingToolbar,
};
constexpr UINT_PTR kTopmostStepTimerIdBase = 9100;
constexpr UINT kTopmostStepCount = 2;
constexpr UINT kCandidateTopmostDelayMs = 1000;
constexpr UINT kFloatingToolbarTopmostDelayMs = 1200;
HWND smallWindowTopmostTimerHost = nullptr;
// Counted down rather than finalizing in whichever case happens to be last, so
// reordering the steps cannot silently leave the gate open or strand a timer.
UINT smallWindowTopmostStepsPending = 0;

uint64_t candidateSkinReloadRevision = 0;

bool AreSmallWindowPresentersBound()
{
    return CandidatePresenter::Instance().IsBound() && FloatingToolbarPresenter::Instance().IsBound();
}

void PinHostTopmost(HWND hwnd)
{
    if (!hwnd)
    {
        return;
    }
    constexpr UINT flag = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE;
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, flag);
}

void ApplySmallWindowTopmostStep(SmallWindowTopmostStep step)
{
    FTB_DIAG_LOGF(L"topmost step {} applying",
                  step == SmallWindowTopmostStep::Candidate ? L"candidate" : L"floating-toolbar");
    switch (step)
    {
    case SmallWindowTopmostStep::Candidate:
        PinHostTopmost(::global_hwnd);
        if (CandidatePresenter::Instance().IsBound() && ::is_global_wnd_cand_shown && ::global_hwnd)
        {
            CandidatePresenter::Instance().Present();
        }
        break;

    case SmallWindowTopmostStep::FloatingToolbar:
        PinHostTopmost(::global_hwnd_ftb);
        if (FloatingToolbarPresenter::Instance().IsBound())
        {
            FloatingToolbarPresenter::Instance().Present();
        }
        break;
    }

    if (smallWindowTopmostStepsPending > 0 && --smallWindowTopmostStepsPending == 0)
    {
        // Only now is the whole band in effect, and no timer is left to cancel.
        smallWindowTopmostApplied = true;
        smallWindowTopmostTimerHost = nullptr;
    }
}

void CALLBACK SmallWindowTopmostTimerProc(HWND hwnd, UINT, UINT_PTR timerId, DWORD)
{
    KillTimer(hwnd, timerId);
    ApplySmallWindowTopmostStep(static_cast<SmallWindowTopmostStep>(timerId - kTopmostStepTimerIdBase));
}

// Returns false when there is no host window to hang the timers on, leaving the
// caller to pin inline rather than never.
bool ScheduleStaggeredTopmost()
{
    const HWND timer_host = ::global_hwnd_ftb ? ::global_hwnd_ftb : ::global_hwnd;
    if (!timer_host)
    {
        return false;
    }
    const UINT delays[kTopmostStepCount] = {kCandidateTopmostDelayMs, kFloatingToolbarTopmostDelayMs};
    UINT scheduled = 0;
    for (UINT_PTR step = 0; step < kTopmostStepCount; ++step)
    {
        if (SetTimer(timer_host, kTopmostStepTimerIdBase + step, delays[step], SmallWindowTopmostTimerProc) != 0)
        {
            ++scheduled;
        }
    }
    // Counting what was armed rather than kTopmostStepCount keeps the countdown
    // able to reach zero if SetTimer fails for one of the steps.
    smallWindowTopmostStepsPending = scheduled;
    smallWindowTopmostTimerHost = scheduled > 0 ? timer_host : nullptr;
    return scheduled > 0;
}

void TryApplyPendingLazyTopmost(const wchar_t *reason)
{
    if (!smallWindowTopmostRequested || smallWindowTopmostApplied)
    {
        return;
    }
    if (!AreSmallWindowPresentersBound())
    {
        return;
    }
    // Already scheduled: pinning again from whatever is running right now would
    // only repeat the band transitions the timers are about to perform.
    if (smallWindowTopmostScheduled)
    {
        return;
    }
    smallWindowTopmostScheduled = true;
    if (ScheduleStaggeredTopmost())
    {
        FTB_DIAG_LOGF(L"topmost staggered from reason={}: candidate +{}ms, floating-toolbar +{}ms", reason,
                      kCandidateTopmostDelayMs, kFloatingToolbarTopmostDelayMs);
        return;
    }
    FTB_DIAG_LOGF(L"topmost timers unavailable for reason={}, pinning inline", reason);
    smallWindowTopmostStepsPending = kTopmostStepCount;
    ApplySmallWindowTopmostStep(SmallWindowTopmostStep::Candidate);
    ApplySmallWindowTopmostStep(SmallWindowTopmostStep::FloatingToolbar);
}

//
// 悬浮工具栏的状态缓存
//
struct FloatingToolbarState
{
    // Keep these defaults aligned with the TSF compartment defaults:
    // Chinese input, half-width characters, and Chinese punctuation.
    int cn_en = 1;
    int double_single_byte = 0;
    int punctuation = 1;
    int caps_lock = 0;
};

FloatingToolbarState floatingToolbarState;

bool UpdateBinaryState(int value, int &state)
{
    // The state contract only defines 0 and 1. Ignore malformed values instead
    // of replacing a known-good cached state.
    if ((value == 0 || value == 1) && value != state)
    {
        state = value;
        return true;
    }
    return false;
}

void RenderFloatingToolbarState()
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().SyncUi(
            floatingToolbarState.cn_en, floatingToolbarState.double_single_byte, floatingToolbarState.punctuation,
            floatingToolbarState.caps_lock);
    }
}
} // namespace

bool EnsureSmallWindowsTopmost(const wchar_t *reason)
{
    smallWindowTopmostRequested = true;
    if (smallWindowTopmostApplied)
    {
        return true;
    }
    if (!AreSmallWindowPresentersBound())
    {
        return false;
    }
    TryApplyPendingLazyTopmost(reason);
    return smallWindowTopmostApplied;
}

bool AreSmallWindowsTopmostApplied()
{
    return smallWindowTopmostApplied;
}

void ApplyConfiguredUiThemes()
{
    // 工具栏跟着候选窗皮肤走（外部皮肤还可能只声明了部分布局），是常驻窗口，要立刻重新套用。
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().ApplyTheme();
    }
}

void ForceReloadConfiguredCandidateSkin()
{
    ++candidateSkinReloadRevision;
    ApplyConfiguredUiThemes();
}

uint64_t GetCandidateSkinReloadRevision()
{
    return candidateSkinReloadRevision;
}

/**
 * @brief 更新 floating toolbar 的中英文切换状态和标点切换状态
 *
 * @param cnEnState 1: 中文, 0: 英文
 * @param puncState 1: 中文标点, 0: 英文标点
 */
void UpdateFtbCnEnAndPuncState(int cnEnState, int puncState)
{
    bool changed = UpdateBinaryState(cnEnState, floatingToolbarState.cn_en);
    changed |= UpdateBinaryState(puncState, floatingToolbarState.punctuation);
    if (changed)
    {
        RenderFloatingToolbarState();
        RevealAutoHiddenFloatingToolbar(L"input-state-changed");
    }
}

/**
 * @brief 更新 floating toolbar 的中英文、全半角、标点与大写锁定状态
 *
 * @param cnEnState 1: 中文, 0: 英文
 * @param doubleSingleByteState 1: 全角, 0: 半角
 * @param puncState 1: 中文标点, 0: 英文标点
 */
void UpdateFtbCnEnAndDoubleSingleAndPuncState(int cnEnState, int doubleSingleByteState, int puncState,
                                              int capsLockState)
{
    bool changed = UpdateBinaryState(cnEnState, floatingToolbarState.cn_en);
    changed |= UpdateBinaryState(doubleSingleByteState, floatingToolbarState.double_single_byte);
    changed |= UpdateBinaryState(puncState, floatingToolbarState.punctuation);
    changed |= UpdateBinaryState(capsLockState, floatingToolbarState.caps_lock);
    if (changed)
    {
        RenderFloatingToolbarState();
        RevealAutoHiddenFloatingToolbar(L"input-state-changed");
    }
}

/**
 * @brief 更新 floating toolbar 的标点切换状态
 *
 * @param puncState 1: 中文标点, 0: 英文标点
 */
void UpdateFtbPuncState(int puncState)
{
    if (UpdateBinaryState(puncState, floatingToolbarState.punctuation))
    {
        RenderFloatingToolbarState();
        RevealAutoHiddenFloatingToolbar(L"input-state-changed");
    }
}

/**
 * @brief 更新 floating toolbar 的全角和半角状态
 *
 * @param doubleSingleByteState 0: 半角, 1: 全角
 */
void UpdateFtbDoubleSingleByteState(int doubleSingleByteState)
{
    if (UpdateBinaryState(doubleSingleByteState, floatingToolbarState.double_single_byte))
    {
        RenderFloatingToolbarState();
        RevealAutoHiddenFloatingToolbar(L"input-state-changed");
    }
}

void UpdateFtbCapsLockState(int enabled)
{
    if (UpdateBinaryState(enabled, floatingToolbarState.caps_lock))
    {
        RenderFloatingToolbarState();
        RevealAutoHiddenFloatingToolbar(L"input-state-changed");
    }
}

void UpdateFtbCharacterSetState()
{
    RenderFloatingToolbarState();
    RevealAutoHiddenFloatingToolbar(L"input-state-changed");
}

void ApplyConfiguredFloatingToolbarItems()
{
    RenderFloatingToolbarState();
    ApplyConfiguredFloatingToolbarSize();
}
