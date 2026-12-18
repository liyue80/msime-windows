// 按键处理：按键分类、组合编辑（光标/退格/插入）、译文副候选页、五笔顶字，以及 HandleImeKey 主流程。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/original_input_candidate_policy.h"
#include "engine/contracts/dictionary_lookup_keys.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/trilingual_input.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include "global/globals.h"
#include "window/caret_state_indicator_policy.h"
#include "utils/dr_dict_lookup_policy.h"
#include "utils/ime_utils.h"
#include "config/ime_config.h"
#include "conversion/chinese_converter.h"
#include "session/session_factory.h"
#include "log/candidate_diag_log.h"
#include "statistics/stats_candidate_capture.h"

using namespace event_listener_detail;

namespace
{
// 字母键写进 raw 的那个字母：键产生了字母就照收（保留大小写），否则取键位本身的小写字母。
// 插入与顶字重建共用这一条，preedit 才与用户敲键一致。
char CompositionLetter(UINT keycode, WCHAR wch)
{
    return (wch >= L'A' && wch <= L'Z') || (wch >= L'a' && wch <= L'z') ? static_cast<char>(wch)
                                                                        : static_cast<char>(keycode + ('a' - 'A'));
}

// Temporary R-mode policy of the client whose key is being handled. HandleImeKey
// resolves it once per key; the predicates below run several times per key.

// Match TSF classification, including the negotiated temporary R-mode policy.
// 日语模式下 '-' 不翻页，而是长音符（ー）的输入键。空编码时也要起头组合，
// 候选框第一项是长音符 ー、第二项是普通连字符 '-'（见日语候选提供者）。
// 日语模式下 '-' '=' 一律不当翻页键用。
bool IsCommitWithHighlightedCandidatePunctuationInCandidateMode(UINT keycode, WCHAR wch)
{
    if (keycode == VK_TAB)
    {
        return false;
    }
    const bool has_active_composition = g_inputSession != nullptr && !g_inputSession->get_pinyin_sequence().empty();
    if ((keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD) && GetConfiguredPagingCommaPeriodEnabled() &&
        has_active_composition)
    {
        return false;
    }
    if ((keycode == VK_OEM_4 || keycode == VK_OEM_6) && GetConfiguredPagingBracketsEnabled() && has_active_composition)
    {
        return false;
    }

    static const std::unordered_set<WCHAR> kCommitWithHighlightedCandidatePunctuation = {
        L'`',  //
        L'!',  //
        L'@',  //
        L'#',  //
        L'$',  //
        L'%',  //
        L'^',  //
        L'&',  //
        L'*',  //
        L'-',  // Numpad arithmetic keys are not candidate paging keys.
        L'+',  //
        L'_',  // 日语模式禁用 -/= 翻页后，这两个字符退回标点上屏。
        L'=',  //
        L'(',  //
        L')',  //
        L'[',  //
        L']',  //
        L'\\', //
        L'/',  //
        L';',  //
        L':',  //
        L'\'', //
        L'"',  //
        L',',  //
        L'<',  //
        L'.',  //
        L'>',  //
        L'?'   //
    };
    return kCommitWithHighlightedCandidatePunctuation.find(wch) != kCommitWithHighlightedCandidatePunctuation.end();
}

bool IsManualPinyinSeparatorKey(UINT keycode, WCHAR wch)
{
    return keycode == VK_OEM_7 && wch == L'\'' && g_inputSession != nullptr &&
           !g_inputSession->get_pinyin_sequence().empty();
}

// 双拼直接辅助码四码后的 /：光标前是「两键音节 + 两位辅码」的形状时它是编码键而不是标点。TSF 按同一条
// 形状规则（FanyImeDirectHelpcode::AcceptsSlashAt）预判吃键，光标按 IsMidSentenceHelpcodeMarkerKey 同样的
// 方式算。
// Shift+T 指定日期时间的数字、/ 和 :：插入后 T 后面那一串还能接成某种日期时间形状时它是编码键，否则数字
// 仍是选词键、/ 和 : 仍是标点；Shift+数字的字符不是数字，始终选词。TSF 看不到配置，只按开头的 T 和同一条
// 形状规则（FanyImeDateTimeInput::AcceptsAt）预判吃键，所以这里也不看 T 模式开没开，两边的输入串才不会
// 分叉。小键盘数字到这里时已经归一成主键盘数字（NormalizeNumpadDigitKey），TSF 同样收它。光标按
// IsDirectHelpcodeSlashKey 同样的方式算。
// V 模式的数字和 . + - * / ( )：插入后仍是一段 V 模式输入时是编码键，不再选词、翻页或当标点。只看字符不看
// 键位，主键盘和小键盘一样；出 ! 这类符号的 Shift+数字仍是普通标点，不再是选词键（选词改用字母）。TSF 按同一条规则
// （FanyImeVModeInput::AcceptsAt）和同一个 Trigger（VModeChanged）预判吃键。光标按 IsDirectHelpcodeSlashKey
// 同样的方式算。
// 句中辅助码的触发键（反引号或分号，按设置里勾选的）：开关开着、双拼，且光标前这一节能接一段时，
// 它是编码键而不是标点，输入串里一律记成反引号。光标可以在句中（用箭头移回去补辅助码）。TSF 端按
// 同一条形状规则（FanyImeMidSentenceHelpcode::AcceptsMarkerAt）预判吃键，光标也按
// ApplyCompositionEditKey 插字时的同一个位置算。分号先让给 ing 韵母（IsMicrosoftShuangpinIngKey），
// 两侧判断顺序一致。
// 双拼末尾辅助码（间接）的触发键（反引号或分号，按设置里勾选的、且没被句中辅助码占着的）：开关开着、
// 关着直接触发、双拼，且光标在输入串末尾、前面是一个个完整音节时，它是编码键而不是标点，输入串里一律
// 记成 FanyImeMidSentenceHelpcode::kEndMarker。TSF 按同一条形状规则（AcceptsEndMarkerAt）预判吃键；
// 分号同样先让给 ing 韵母。
// 直接辅助码下用引导键（末尾辅助码设置里勾了的反引号、分号）进入末尾辅助码：TSF 把输入末尾形状合适的引导键、
// 以及删掉它留下的末尾段开头的退格打上
// FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite 交过来，并且一定会读这次的回复。是否这样处理以标记为准，
// 不再按配置和形状重算：配置刚改、TSF 还没收到新状态时，两边仍按同一个约定走。HandleImeKey 每键解析一次。

// 这颗引导键真的要改写输入串：TSF 打了标记，且直接辅助码的切分里每个音节都是「完整双拼 + 0~2 个辅码」，返回
// 去掉辅码后的纯双拼。改写不了时引导键照旧当标点（上屏高亮候选 + 标点），TSF 等的回帧就是那一帧。
// 翻页键触发辅助码（engine/contracts/paging_helpcode.h）：TSF 给翻页后紧跟的字母、以及删一段短末尾段的退格打上
// FanyImePipeFlags::PagingHelpcodeRewrite 交过来，并且一定会读这次的回复（CompositionRestored）。HandleImeKey
// 每键解析一次。

// 这颗字母要不要进辅助码：TSF 打了标记；按下开着的翻页键之后输入串没再变过（没再敲、没选词、没撤回）；当前不在
// 第一页；光标在末尾；会话认为前面的输入合适（见 engine paging_helpcode_prefix）。返回接上这个辅码之后的整串。
bool IsSelectionKey(UINT keycode)
{
    if (keycode == VK_SPACE)
        return true;
    if (FanyImeIpc::IsCandidateDigitKey(keycode))
        return true;
    return false;
}

bool IsPagingKey(UINT keycode)
{
    return keycode == VK_OEM_MINUS || keycode == VK_OEM_PLUS || keycode == VK_TAB || keycode == VK_PRIOR ||
           keycode == VK_NEXT || keycode == VK_LEFT || keycode == VK_RIGHT || keycode == VK_UP || keycode == VK_DOWN ||
           ((keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD) && GetConfiguredPagingCommaPeriodEnabled()) ||
           ((keycode == VK_OEM_4 || keycode == VK_OEM_6) && GetConfiguredPagingBracketsEnabled());
}

bool IsCandidateNavigationKey(UINT keycode)
{
    return keycode == VK_OEM_MINUS || keycode == VK_OEM_PLUS || keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD ||
           keycode == VK_OEM_4 || keycode == VK_OEM_6 || keycode == VK_TAB || keycode == VK_PRIOR ||
           keycode == VK_NEXT || keycode == VK_UP || keycode == VK_DOWN;
}

bool ApplyCompositionEditKey(UINT keycode, WCHAR wch, UINT modifiers_down, bool client_supports_restore,
                             bool &composition_restored)
{
    composition_restored = false;
    std::string raw = g_inputSession->get_pinyin_sequence_with_cases();
    auto &composition = GlobalIme::composition;
    composition.caret_position = (std::min)(composition.caret_position, raw.size());

    // R2/R10：光标前缀重算总门控（与 Ctrl+Backspace / Ctrl+方向同一谓词族）。未协商、
    // UILess、专用英文、特殊模式组合一律维持整串转换，光标只是显示层插入点。
    const bool caret_resegmentation =
        FanyImeIpc::ShouldResegmentCompositionByCaret(client_supports_restore, IsUiLessMode(), false, false);
    // 箭头与 Ctrl+方向路径不改 raw、没有 pending 序列，喂完光标重解一次即可。串尾
    // 也必须显式喂：引擎 caret_ 只在 set_pinyin_sequence 触发的 apply_pending_sequence
    // 里复位，箭头路径绕过它——串尾不喂 nullopt（与 set_caret(size) 在量化边界上等
    // 价）会残留上一次前缀激活的 caret_，候选停在旧前缀上、空格结算走错前缀路径（R7）。
    const auto resegment_by_caret = [&]() {
        if (!caret_resegmentation)
        {
            return;
        }
        g_inputSession->set_caret(composition.caret_position < raw.size()
                                      ? std::optional<std::size_t>(composition.caret_position)
                                      : std::nullopt);
        g_inputSession->recompute_candidates();
    };

    // Ctrl+Left / Ctrl+Right jump the caret by one segmentation unit instead of
    // one character, consuming the same engine boundaries Ctrl+Backspace
    // deletes. The Server owns the unit model, so it moves the authoritative
    // caret and answers with CompositionRestored; TSF only applies that caret.
    // Everything unnegotiated, UILess or unit-less keeps the single-character
    // move below, so both sides agree on when the jump happens.
    const bool segment_caret = FanyImeIpc::IsSegmentCaretKey(keycode, modifiers_down);
    const bool segment_caret_supported = segment_caret && client_supports_restore && !IsUiLessMode();
    if (keycode == VK_LEFT || keycode == VK_RIGHT)
    {
        if (segment_caret_supported)
        {
            const std::vector<std::size_t> boundaries = g_inputSession->segment_raw_boundaries();
            if (!boundaries.empty())
            {
                composition.caret_position =
                    keycode == VK_LEFT ? FanyImeIpc::PreviousSegmentBoundary(boundaries, composition.caret_position)
                                       : FanyImeIpc::NextSegmentBoundary(boundaries, composition.caret_position);
                composition_restored = true;
                resegment_by_caret();
                return true;
            }
        }
        if (keycode == VK_LEFT)
        {
            if (composition.caret_position > 0)
            {
                --composition.caret_position;
            }
        }
        else if (composition.caret_position < raw.size())
        {
            ++composition.caret_position;
        }
        resegment_by_caret();
        return true;
    }

    // Home / End: TSF moves its own caret to the same edge, as it does for plain Left / Right.
    if (keycode == VK_HOME || keycode == VK_END)
    {
        composition.caret_position = keycode == VK_HOME ? 0 : raw.size();
        resegment_by_caret();
        return true;
    }

    // A spelling emptied by a segment Backspace below keeps the creating-word
    // state alive with the word alone (PRD R3), so the empty-raw cleanup has to
    // know this key produced that state on purpose.
    bool keep_creating_word_after_empty_raw = false;

    if (keycode == VK_BACK)
    {
        // Ctrl+Backspace deletes one segmentation unit (one character's pinyin)
        // instead of one character. The boundaries are the engine's, so TSF
        // cannot mirror the deletion: it rebuilds from the CompositionRestored
        // reply, and everything unnegotiated or unit-less falls back to the
        // ordinary single-character behavior right below.
        const bool segment_backspace = FanyImeIpc::IsSegmentBackspaceKey(keycode, modifiers_down);
        const bool segment_supported = segment_backspace && client_supports_restore && !IsUiLessMode();
        if (segment_supported && FanyImeIpc::ShouldDropCreatingWordSegment(
                                     composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                     composition.caret_position, composition.selection_history.size()))
        {
            // R3: nothing is left before the caret, so the key removes the last
            // selected segment itself. Its spelling is discarded -- unlike the
            // retraction below the user asked to delete the segment, not to
            // edit its pinyin again -- and the raw stays empty.
            composition_restored = composition.drop_last_selection();
            keep_creating_word_after_empty_raw = composition_restored && composition.creating_word.active;
        }
        else if (segment_supported)
        {
            const std::vector<std::size_t> boundaries = g_inputSession->segment_raw_boundaries();
            const std::size_t start = FanyImeIpc::PreviousSegmentBoundary(boundaries, composition.caret_position);
            if (start < composition.caret_position)
            {
                raw.erase(start, composition.caret_position - start);
                composition.caret_position = start;
                FanyImeIpc::DropDanglingSegmentDelimiter(raw, start);
                composition_restored = true;
                // Emptying the raw does not end the word: the accumulated
                // segments stay on screen and the next Ctrl+Backspace drops one
                // of them (R3).
                keep_creating_word_after_empty_raw =
                    raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(
                                       composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                       composition.selection_history.size());
            }
        }

        if (!composition_restored &&
            FanyImeIpc::ShouldRetreatCreatingWordSelection(
                composition.creating_word.active, IsUiLessMode(), client_supports_restore, raw.size(),
                composition.selection_history.size(), composition.last_selection_raw_edited()))
        {
            // This Backspace must not also delete the character: the retraction
            // removes the segment and restores its raw spelling instead. The
            // restore is state only -- the engine sequence, its candidates and
            // the restored-caret prefix are applied exactly once by the tail
            // below, so nothing here may rebuild them; a helper that did cost
            // a second full candidate query on every retraction.
            composition_restored = composition.restore_last_selection();
            if (composition_restored)
            {
                // The retraction already replaced the raw, the word and the
                // caret; the local copy must follow it so the tail below
                // re-applies the restored sequence with its caret prefix
                // recompute instead of clobbering it with the stale raw.
                raw = composition.raw_input_with_cases;
            }
        }
        else if (!composition_restored && composition.caret_position > 0)
        {
            raw.erase(composition.caret_position - 1, 1);
            --composition.caret_position;
            // Deleting the last raw character must not take the accumulated word
            // down with it: the composition stays alive showing the selected
            // segments alone -- the same R3 state a segment Backspace produces --
            // and the reply below tells the client to keep composing instead of
            // cancelling. The next Backspace then retracts the newest selection
            // from that empty raw (the empty-raw override of the edit lock)
            // rather than discarding everything the user picked.
            keep_creating_word_after_empty_raw =
                raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(
                                   composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                   composition.selection_history.size());
        }
    }
    else if (keycode == VK_DELETE)
    {
        if (composition.caret_position < raw.size())
        {
            raw.erase(composition.caret_position, 1);
        }
    }
    else
    {
        char input = 0;
        if (keycode >= 'A' && keycode <= 'Z')
        {
            input = CompositionLetter(keycode, wch);
        }
        else if (keycode == VK_OEM_7 && wch == L'\'')
        {
            input = '\'';
        }
        else if (keycode == VK_OEM_MINUS && (wch == L'-' || wch == L'_'))
        {
            input = static_cast<char>(wch);
        }
        else if (keycode == VK_OEM_PLUS && wch == L'+')
        {
            input = static_cast<char>(wch);
        }
        else
        {
            return false;
        }
        if (input == '\'' && ((composition.caret_position > 0 && raw[composition.caret_position - 1] == '\'') ||
                              (composition.caret_position < raw.size() && raw[composition.caret_position] == '\'')))
        {
            return true;
        }
        // 0：上面已经整串改写过（直接辅助码下的 ;），没有要插入的字符。
        if (input != 0)
        {
            raw.insert(raw.begin() + static_cast<std::ptrdiff_t>(composition.caret_position), input);
            ++composition.caret_position;
            // Typing locks the newest selection (Rime's selected_before_editing):
            // Backspace must keep deleting these fresh characters instead of
            // retracting the selection out from under them. Caret moves never reach
            // here and deliberately do not lock.
            composition.note_raw_inserted();
        }
    }

    if (raw.empty() && !keep_creating_word_after_empty_raw)
    {
        // Without a kept state, TSF cancels the whole composition as soon as the
        // last remaining character is gone, so the accumulated word and the
        // snapshots a later Backspace could retract from must not survive here:
        // they would let a fresh pinyin composition retract a segment of the
        // previous one. Both Backspaces that legitimately empty the raw keep them
        // on purpose instead: the segment one through R3, the plain one because
        // its reply tells the client to keep composing with the word alone.
        composition.clear_creating_word();
        composition.selection_history.clear();
    }

    g_inputSession->set_pinyin_sequence(raw);
    g_inputSession->set_pinyin_sequence_with_cases(raw);
    // 五笔会把普通码的原样串裁成四码；T/V 模式的串得原样留着，形状判定才读得到，
    // 其中的字母也不能被当成码去查表、自动上屏或顶字（Tdate 归一出 tdat）。
    if (caret_resegmentation && composition.caret_position < raw.size())
    {
        // apply_pending_sequence() 会复位引擎光标：先让新 raw 生效，再喂光标做前缀
        // 重解（R2/R6）。caret 在串尾时不进这里，上一次 recompute 就是现状整串解码
        // （R7 零回归）。
        g_inputSession->recompute_candidates();
        g_inputSession->set_caret(composition.caret_position);
        g_inputSession->recompute_candidates();
    }
    else
    {
        g_inputSession->recompute_candidates();
    }
    composition.raw_input_with_cases = raw;
    return true;
}

// A literal character that would otherwise be swallowed as a candidate-navigation
// key becomes part of the raw spelling. The engine cannot split a spelling that
// carries it, so the candidate list collapses to the single fallback entry
// showing the typed string, and Space commits exactly that string.
//
// Only hosts that negotiated composition restore can apply the frame. Callers
// decide which keys qualify; this helper only checks that the append itself is
// meaningful.
bool AppendLiteralToComposition(WCHAR literal, uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    const std::string raw = g_inputSession->get_pinyin_sequence_with_cases();
    if (raw.empty() || GlobalIme::composition.caret_position < raw.size() || IsUiLessMode() ||
        !ClientNegotiatedCompositionRestore(client_id))
    {
        return false;
    }

    // Reuse the ordinary edit-key path so the engine sequence, the literal-input
    // flag, wubi truncation and the caret rule all match a normal typed letter.
    const UINT keycode = literal == L'+' ? VK_OEM_PLUS : VK_OEM_MINUS;
    bool composition_restored = false;
    if (!ApplyCompositionEditKey(keycode, literal, Global::ModifiersDown, true, composition_restored))
    {
        return false;
    }
    if (composition_restored)
    {
        return false;
    }

    // PrepareCandidateList emits the same single fallback for an unsplittable
    // spelling, so later rebuilds keep the entry instead of dropping it right
    // before Space.
    FanyNamedPipe::PrepareCandidateList(client_id, activation_epoch);

    Global::MsgTypeToTsf = Global::DataFromServerMsgType::CompositionRestored;
    Global::candidate_ui.selected_text = BuildCreateWordPipePayload(g_inputSession->get_pinyin_sequence_with_cases(),
                                                                    GlobalIme::composition.creating_word.word);
    FanyNamedPipe::SendCurrentDataToClient(client_id, activation_epoch, request_id);
    return true;
}

// 按键延迟必须用高精度单调时钟。GetTickCount64 每个系统 tick 才前进一次（约 15.6 ms），
// 分辨不出 8 ms 阈值以下的差异。steady_clock 在 Windows 上走 QPC。
using KeyLatencyClock = std::chrono::steady_clock;
constexpr double kSlowStageThresholdMs = 8.0;

double ElapsedMilliseconds(KeyLatencyClock::time_point start, KeyLatencyClock::time_point end = KeyLatencyClock::now())
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// HandleImeKey 的分段计时打点：构造记起点，Stop() 或析构时耗时 >=8ms 才打一条
// stage=handle-<sub> 分段日志（阈值、字段集与 ScopedServerKeyLatency 一致）。部分调用点
// 落在 if 条件里，RAII 作用域包不住条件求值，那些点用 Stop() 显式收口；Stop() 只生效
// 一次，之后析构不再打点。红线：行内仅 stage 名/request_id/client/epoch/elapsed_ms，
// 不得出现按键、候选词、预编辑或提交文本。
struct ScopedKeyStage
{
    ScopedKeyStage(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, const wchar_t *stage)
        : client_id_(client_id), activation_epoch_(activation_epoch), request_id_(request_id), stage_(stage)
    {
    }

    ~ScopedKeyStage()
    {
        Stop();
    }

    ScopedKeyStage(const ScopedKeyStage &) = delete;
    ScopedKeyStage &operator=(const ScopedKeyStage &) = delete;

    void Stop()
    {
        if (!stopped_)
        {
            stopped_ = true;
            const double elapsed_ms = ElapsedMilliseconds(started_at_);
            if (elapsed_ms >= kSlowStageThresholdMs)
            {
                DIAG_LOGF(L"[key-latency] side=server stage={} request={} client={} epoch={} elapsed_ms={:.3f}", stage_,
                          request_id_, client_id_, activation_epoch_, elapsed_ms);
            }
        }
    }

    uint64_t client_id_;
    uint64_t activation_epoch_;
    uint64_t request_id_;
    const wchar_t *stage_;
    KeyLatencyClock::time_point started_at_ = KeyLatencyClock::now();
    bool stopped_ = false;
};
} // namespace

namespace FanyNamedPipe
{
struct ScopedServerKeyLatency
{
    uint64_t client_id;
    uint64_t activation_epoch;
    uint64_t request_id;
    KeyLatencyClock::time_point started_at = KeyLatencyClock::now();

    ~ScopedServerKeyLatency()
    {
        const double elapsed_ms = ElapsedMilliseconds(started_at);
        if (elapsed_ms >= kSlowStageThresholdMs)
        {
            DIAG_LOGF(L"[key-latency] side=server stage=handle request={} client={} epoch={} elapsed_ms={:.3f}",
                      request_id, client_id, activation_epoch, elapsed_ms);
        }
    }
};

// 把候选框换回 Ctrl+Enter 或选中「📅日期」之前的那一屏。子页期间输入串一个字都没动，session
// 里的候选还是原来那批，所以这里直接把存下来的 items / 页码 / 高亮位放回去。子页期间切过字形时，
// 放回的列表还是按旧字形展开的写法，要按当前字形换写法，显示与上屏才跟得上切换。随后这颗按键
// 继续走它本来的流程，就像子页从来没出现过一样。
// 混输里的「📅日期」入口：把候选框换成这组的全部格式（顺序与 Shift+T 模式同一份），空格/数字键
// 照常选一条上屏，其它键先换回原来那一屏（见 HandleImeKey）。
// Ctrl+Enter：上屏高亮候选右边的那条译文（副候选）。Ctrl+数字：上屏指定序号候选的那条译文
// （forced_index_in_page，0 起）。只有一条译义就直接上屏；有多条时把候选框整个换成这几条
// 译义，空格/数字键照常选一条上屏（见 ProcessSelectionKey 的译文分支）。
namespace
{
// 把查词交给候选窗的界面线程（WM_DR_DICT_LOOKUP）：隐藏候选窗和定位弹窗都在那里做。弹窗要开在候选窗本该在的
// 光标处，那个锚点（TSF 光标、UIA 兜底光标、会话锚点）只在界面线程上，而且得在隐藏把它清掉之前读——所以调用方
// 要先调这里，再 ClearState（它投递的隐藏消息排在这条后面）。没有可查的词或投递失败时返回 false。
bool PostDictionaryLookup(std::wstring word)
{
    word = DrDictLookup::NormalizeWord(word);
    if (word.empty() || !::global_hwnd || !IsWindow(::global_hwnd))
        return false;
    auto *text = new (std::nothrow) std::wstring(std::move(word));
    if (!text)
        return false;
    if (!PostMessageW(::global_hwnd, WM_DR_DICT_LOOKUP, 0, reinterpret_cast<LPARAM>(text)))
    {
        delete text;
        return false;
    }
    return true;
}
} // namespace

// Ctrl+Shift+Enter：在 DR Dict 里查高亮候选。
// 查得到词时，效果等于先按 Esc 退出输入再打开词典：清掉组合、什么也不上屏。必须在弹窗抢走焦点之前清，
// 否则宿主失焦时会把还挂着的预编辑当成文字留下。清法与造词态 Esc 相同（HandleCreatingWordEscape）：
// ClearState，回空负载的 CompositionRestored，TSF 据此取消组合。
// 没有可查的词（开关关着时 TSF 读到的配置比这里新或旧的那一瞬、没有候选）就什么也不动，回 NavigationIgnored：
// TSF 已经吃了这颗键，必须给一条既不上屏也不补标点的回复，不能落进下面的普通回车分支把预编辑上屏。
// 查预编辑（Ctrl+Alt+Enter）不走这里，见 HandleDictionaryPreeditLookupFromHook。
void HandleDictionaryLookupKey(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    Global::MsgTypeToTsf = Global::DataFromServerMsgType::NavigationIgnored;
    std::wstring word;
    if (GetConfiguredDrDictLookupCandidateHotkey() && !Global::candidate_ui.items.empty())
    {
        // 和译文上屏一样，先等画面追上已发布的那一页，查的才是用户看见的那个高亮候选。
        WaitForCandidateRenderSync(Global::Keycode);
        EnsureCandidatePageReady();
        const auto &ui = Global::candidate_ui;
        const size_t index = static_cast<size_t>((std::max)(0, ui.selected_index_in_page));
        if (index < ui.page_words.size())
        {
            word = ui.page_words[index];
        }
    }
    if (!PostDictionaryLookup(std::move(word)))
    {
        SendCurrentDataToClient(client_id, activation_epoch, request_id);
        return;
    }
    // 不认 CompositionRestored 的旧 TSF 没法让它取消组合，只能保留组合、回空。
    if (ClientNegotiatedCompositionRestore(client_id))
    {
        ClearState();
        Global::MsgTypeToTsf = Global::DataFromServerMsgType::CompositionRestored;
        Global::candidate_ui.selected_text = L"\t\t\t0";
    }
    SendCurrentDataToClient(client_id, activation_epoch, request_id);
}

// Ctrl+Alt+Enter：在 DR Dict 里查当前预编辑。按键由 Server 的低级键盘钩子在候选窗显示时截下（Edge / Chrome
// 不把按着 Alt 的键交给 TSF），这里在工作线程上、按候选页所属的客户端执行。效果与上面相同：查得到词就先
// 打开词典，再像 Esc 一样清掉组合。TSF 没收到这颗键，没有回复可带，所以经 Worker 管道主动发 CancelComposition；
// 只对声明了 ServerCompositionCancel 的 TSF 这样做，旧 TSF 会忽略这条消息，两边就只查词、都不动组合。
void HandleDictionaryPreeditLookupFromHook(uint64_t client_id, uint64_t activation_epoch)
{
    if (!GetConfiguredDrDictLookupPreeditHotkey())
        return;
    const auto &composition = GlobalIme::composition;
    std::wstring word =
        DrDictLookup::PreeditLookupText(string_to_wstring(composition.creating_word.prefix_text),
                                        string_to_wstring(composition.raw_input_with_cases), false);
    if (!PostDictionaryLookup(std::move(word)))
        return;
    if (ClientNegotiatedServerCompositionCancel(client_id) &&
        SendToTsfWorkerThreadClientViaNamedpipe(client_id, activation_epoch,
                                                Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition, L""))
    {
        ClearState();
    }
}

// 真顶字与自动上屏的推送负载："<消费字符数>\t<上屏文本>"。TSF 拿这个数字裁自己的
// 组合缓冲，所以服务端看到的是四码、用户已抢敲第五个字母时，第五个字母不会被旧快照覆盖。
// 消费数就是五笔完整码的字母数（engine/schemes/wubi_scheme.h 的 kMaxCodeLength）。
constexpr std::size_t kWubiCompleteCodeLength = 4;
// Bring the candidate page in step with the CompositionRestored frame just sent.
// TSF applies that payload without touching its candidate presenter, so the page
// on screen has to follow here -- and that covers every frame the reply branch
// sends, not just the retraction: the unit Backspace deletion shortens the raw
// and the Ctrl+arrow unit jump moves the caret prefix, and both would otherwise
// leave the pre-key page (and its selection) on screen.
//   - the raw is gone: nothing to show. The selected segments may still be on
//     screen (a segment Backspace emptied the raw but kept the word), where TSF
//     deliberately leaves its presenter alone because ending it would send
//     HideCandidateWnd and reset this very composition; and a Backspace that
//     ended the word must never fall through to a rebuild that would publish the
//     empty-input fallback candidate;
//   - the caret prefix is empty: hide too (R4, the same rule as the ShowCandidate
//     task and the caret-arrow path);
//   - otherwise rebuild from the engine -- the old page holds the pre-frame
//     items -- and re-highlight the restored pick.
void PublishRestoredCompositionCandidates(uint64_t client_id, uint64_t activation_epoch)
{
    // One-shot: consume it even when this outcome hides instead of rebuilding, so
    // a position recorded on a page that no longer exists cannot leak into a
    // later frame.
    const GlobalIme::RestoredSelectionHighlight restored_highlight =
        GlobalIme::composition.take_restored_selection_highlight();
    if (GlobalIme::composition.raw_input_with_cases.empty())
    {
        HideCandidateWindowAndDropItems();
        return;
    }
    if (FanyImeIpc::IsCaretPrefixEmpty(g_inputSession->prefix_end(),
                                       g_inputSession->get_pinyin_sequence_with_cases().size()))
    {
        HideCandidateWindowAndDropItems();
        return;
    }

    PrepareCandidateList(client_id, activation_epoch);
    if (restored_highlight.absolute_index >= 0)
    {
        // A retraction re-highlights the item the user had picked on the rebuilt
        // page: no frequency update ran during the creating word, so a page
        // rebuilt for the same prefix still holds the same items in the same
        // order. A page for another prefix (the suffix was edited between the
        // pick and the retraction) does not, and the recorded position would land
        // on an unrelated candidate -- apply it only after the prefixes match.
        const std::string rebuilt_page_prefix = FanyImeIpc::NormalizeCandidatePagePrefix(
            g_inputSession->get_pinyin_sequence_with_cases(), g_inputSession->prefix_end());
        auto &ui = Global::candidate_ui;
        if (rebuilt_page_prefix == restored_highlight.page_prefix && ui.item_total_count > 0 && ui.page_size > 0)
        {
            const int position = std::min(restored_highlight.absolute_index, ui.item_total_count - 1);
            const auto [page, index_in_page] = ui.locate(position);
            ui.page_index = page;
            ui.selected_index_in_page = index_in_page;
            ui.begin_selection();
            RefreshCandidatePageUi(false);
        }
    }
    RequestShowCandidateWindow();
}

// Esc inside the creating-word shape (see HasEscapeCreatingWordShape). TSF is
// holding for a CompositionRestored frame, so it is sent in both outcomes:
//   - keep (ShouldEscapeKeepSelectedWord): drop only the unselected spelling
//     and leave the selected word alone on screen -- the R3 state a segment
//     Backspace already produces, except that the candidate window stays up
//     showing just the word as its preedit. The selection history stays, so a
//     later Backspace can still retract the word;
//   - otherwise reset everything like any other Esc; the empty payload makes
//     TSF cancel its composition.
void HandleCreatingWordEscape(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id,
                              const std::string &input_before_key)
{
    if (FanyImeIpc::ShouldEscapeKeepSelectedWord(GetConfiguredEscapeKeepsSelectedWord(), input_before_key.size(),
                                                 false))
    {
        ResetRescoreRequeryBudget();
        BlockAsyncCandidatePageUpdates();
        g_inputSession->set_pinyin_sequence("");
        g_inputSession->set_pinyin_sequence_with_cases("");
        g_inputSession->recompute_candidates();
        UpdateCloudInput("");
        UpdateAiInput("");
        auto &composition = GlobalIme::composition;
        composition.raw_input_with_cases.clear();
        composition.segmented_pinyin.clear();
        composition.caret_position = 0;
        composition.restored_selection_highlight = {};
        Global::MsgTypeToTsf = Global::DataFromServerMsgType::CompositionRestored;
        Global::candidate_ui.selected_text =
            BuildCreateWordPipePayload(std::string{}, composition.creating_word.prefix_text) + L"\t0";
        SendCurrentDataToClient(client_id, activation_epoch, request_id);
        if (GetConfiguredCandidateWindowPreeditStyle() == "empty")
        {
            // The window draws no preedit, so an empty page would be a blank card.
            HideCandidateWindowAndDropItems();
            return;
        }
        // Keep the window up with the word alone as its preedit (Weasel style): an
        // empty page, so the stale candidates of the dropped spelling go away.
        Global::CandidateString.clear();
        Global::candidate_ui.set_items({});
        RefreshCandidatePageUi(true);
        return;
    }

    PostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
    ClearState();
    Global::MsgTypeToTsf = Global::DataFromServerMsgType::CompositionRestored;
    Global::candidate_ui.selected_text = L"\t\t\t0";
    SendCurrentDataToClient(client_id, activation_epoch, request_id);
}

// Switches g_inputSession to the active language's scheme. The outgoing session
// is parked rather than dropped, so cycling back reuses it instead of building
// a new engine (and reopening msime.db) while the client waits for the reply.
// The toolbar has no requester state bits, so the clicked icon says whether the
// IME was open and the native language is the Server's active one, which is what
// that icon showed. TSF still owns OPENCLOSE: English and back go through the
// ordinary worker switches, Chinese <-> Japanese is a Server-side change only.
/**
 * @brief
 *
 * 调频、造词也都在这里处理。
 *
 */
void HandleImeKey(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    const ScopedServerKeyLatency latency{client_id, activation_epoch, request_id};
    // 新的一键就是新的一段输入：上一段选词时挡住的异步刷新，到这一段要重新放行。
    AllowAsyncCandidatePageUpdates();
    /* 先清理一下状态 */
    Global::MsgTypeToTsf = Global::DataFromServerMsgType::Normal;
    ScopedKeyStage read_packet{client_id, activation_epoch, request_id, L"handle-read-packet"};
    ::ReadDataFromNamedPipe(0b000111);
    read_packet.Stop();

    // TSF classifies VK_NUMPAD0..9 as candidate digit keys. Keep the IPC
    // contract symmetric before any selection/composition predicates run.
    Global::Keycode = FanyImeIpc::NormalizeNumpadDigitKey(Global::Keycode);

    const bool sensitive_field = (Global::ModifiersDown & FanyImePipeFlags::SensitiveField) != 0;
    Global::ModifiersDown &= ~FanyImePipeFlags::SensitiveField;
    NoteAiContextKeySource(client_id, activation_epoch, sensitive_field);
    // 横排候选的左右键：TSF 只在这项生效、且协商过 CompositionRestore 时打这个标记，并且一定会读这次的回复。
    // 是否生效以标记为准而不是再查配置：配置刚改、TSF 还没收到新状态时，两边仍按同一个约定走。
    const bool horizontal_arrow_request = (Global::ModifiersDown & FanyImePipeFlags::HorizontalArrowSelection) != 0;
    Global::ModifiersDown &= ~FanyImePipeFlags::HorizontalArrowSelection;
    // 同理：直接辅助码下进入末尾辅助码的引导键和删掉它的退格，见 g_key_direct_end_trigger_request。
    // 同理：翻页键触发辅助码，见 g_key_paging_helpcode_request。

    // MainPipeClientThread only enqueues this from a negotiated client with a known action.
    if (namedpipeData.event_type == FanyImePipeEventType::InputStateAction)
    {
        ClearState();
        return;
    }

    if (FanyImeProtocol::IsCharacterSetShortcut(Global::Keycode, Global::ModifiersDown))
    {
        if (g_authoritative_cn_mode != 0 && GetConfiguredCharacterSetShortcutEnabled())
        {
            const std::string previous = GetConfiguredCharacterSet();
            const std::string next = previous == "traditional" ? "simplified" : "traditional";
            // The packet's point[] is this key's badge anchor, not the
            // candidate anchor: read it locally and leave Global::Point alone.
            // Legacy clients leave the struct-default point there instead.
            const bool changed = SetConfiguredCharacterSet(next) && GetConfiguredCharacterSet() != previous;
            if (changed && GetConfiguredCharacterSet() == "traditional")
                ChineseConverter::PreloadInBackground();
            if (changed && ClientNegotiatedCaretStateIndicator(client_id))
            {
                PostCaretStateBadge(FanyImeUi::SingleStateBadge(FanyImeUi::CaretStateKind::CharacterSet,
                                                                GetConfiguredCharacterSet() == "traditional"),
                                    namedpipeData.point[0], namedpipeData.point[1]);
            }
            if (changed)
                RespellCandidatesForCharacterSetChange();
        }
        return;
    }

    // DR Dict 查高亮候选（Ctrl+Shift+Enter）。放在子页退出之前。查预编辑的 Ctrl+Alt+Enter 由键盘钩子
    // 截下，TSF 不会发来，见 HandleDictionaryPreeditLookupFromHook。
    if (FanyImeDictionaryLookupKeys::IsCandidateLookupKey(Global::Keycode, Global::ModifiersDown))
    {
        HandleDictionaryLookupKey(client_id, activation_epoch, request_id);
        return;
    }
    // 横排候选的左右键在这里决定是移高亮还是移光标（规则见 ShouldArrowMoveCandidateSelection）。要在下面 R 模式
    // 把光标换回引擎坐标之前判断：此刻光标和 raw_input_with_cases 都还是含 R 前缀的显示坐标，串尾的含义一致。
    const bool horizontal_arrow_key =
        horizontal_arrow_request && (Global::Keycode == VK_LEFT || Global::Keycode == VK_RIGHT) &&
        (Global::ModifiersDown & 0b00000111u) == 0 && !IsUiLessMode() && ClientNegotiatedCompositionRestore(client_id);
    bool arrow_moves_selection = false;
    if (horizontal_arrow_key)
    {
        const auto &composition = GlobalIme::composition;
        const auto &ui = Global::candidate_ui;
        arrow_moves_selection = FanyImeIpc::ShouldArrowMoveCandidateSelection(
            Global::Keycode, composition.caret_position >= composition.raw_input_with_cases.size(),
            ui.current_page_start() + ui.selected_index_in_page, ui.item_total_count);
    }

    const std::string input_before_key =
        g_inputSession ? g_inputSession->get_pinyin_sequence_with_cases() : std::string{};
    // 顶字要的是「插入之前」的原始串长度与光标位置：ApplyCompositionEditKey 会把第五个字母插进
    // 本地 raw 并把光标推到 5，之后再问就分不清「用户又敲了一个字母」和「本来就停在别处」。引擎
    // 随后会把 raw 裁回四码，这个快照是唯一能区分两者的地方（raw_length_before_key == 4 且光标
    // 在末尾 = 用户正在往后打，不是回来改码）。
    const std::size_t raw_length_before_key = input_before_key.size();
    const std::size_t caret_before_key = GlobalIme::composition.caret_position;
    const bool pinyin_commit =
        FanyImeIpc::IsPinyinCommitKey(Global::Keycode, Global::ModifiersDown) && !input_before_key.empty();
    if (pinyin_commit)
    {
        const std::string text = FanyImeIpc::EnteredPinyinText(input_before_key, std::string{}, false);
        Global::candidate_ui.selected_text = string_to_wstring(GlobalIme::composition.creating_word.prefix_text + text);
        Global::MsgTypeToTsf = Global::DataFromServerMsgType::CommitExactText;
        SendCurrentDataToClient(client_id, activation_epoch, request_id);
        return;
    }
    if (FanyImeIpc::HasEscapeCreatingWordShape(Global::Keycode, GlobalIme::composition.creating_word.active,
                                               IsUiLessMode(), ClientNegotiatedCompositionRestore(client_id)))
    {
        HandleCreatingWordEscape(client_id, activation_epoch, request_id, input_before_key);
        return;
    }

    if (FanyImeIpc::IsBackendIndependentCompositionResetKey(Global::Keycode))
    {
        // TSF completes/cancels the composition locally. Keep every backend in
        // lockstep, invalidate async candidates, and do not manufacture a
        // reply for this locally consumed key.
        PostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
        ClearState();
        return;
    }

    const bool is_paging_key = IsPagingKey(Global::Keycode);
    const bool is_manual_pinyin_separator = IsManualPinyinSeparatorKey(Global::Keycode, Global::Wch);
    const int word_character_direction = FanyImeIpc::WordToCharacterDirection(
        Global::Keycode, Global::Wch, Global::ModifiersDown, GetConfiguredWordToCharacterEnabled(),
        GetConfiguredWordToCharacterKeys() == "minus_equal", false);
    const bool is_commit_with_highlighted_candidate_punctuation =
        word_character_direction != 0 ||
        (!is_manual_pinyin_separator &&
         IsCommitWithHighlightedCandidatePunctuationInCandidateMode(Global::Keycode, Global::Wch));
    const bool is_selection_key = IsSelectionKey(Global::Keycode);
    const bool is_caret_move_key =
        ((Global::Keycode == VK_LEFT || Global::Keycode == VK_RIGHT) && !arrow_moves_selection) ||
        Global::Keycode == VK_HOME || Global::Keycode == VK_END;
    const bool is_composition_edit_key =
        is_caret_move_key || Global::Keycode == VK_BACK || Global::Keycode == VK_DELETE ||
        (Global::Keycode >= 'A' && Global::Keycode <= 'Z') || is_manual_pinyin_separator;
    const bool should_forward_key_to_session = !is_commit_with_highlighted_candidate_punctuation && !is_selection_key &&
                                               !is_paging_key && !is_composition_edit_key;

    // Punctuation needs a synchronous highlighted-candidate response on the TSF pipe.
    // Reply before cloud-query and candidate recomputation work so the TSF-side
    // timeout sentinel keeps its original meaning instead of masking latency here.
    if (is_commit_with_highlighted_candidate_punctuation)
    {
        Global::MsgTypeToTsf = Global::DataFromServerMsgType::Normal;
        const bool has_active_composition = g_inputSession != nullptr && !g_inputSession->get_pinyin_sequence().empty();
        if (has_active_composition)
        {
            ScopedKeyStage ensure_punct{client_id, activation_epoch, request_id, L"handle-candidates"};
            const bool page_ready = EnsureCandidatePageForComposition(client_id, activation_epoch);
            ensure_punct.Stop();
            auto &ui = Global::candidate_ui;
            if (!ui.page_words.empty())
            {
                // A stale highlight must not turn a usable page into a rejected
                // commit that repeats as a no-op on every punctuation press.
                ui.selected_index_in_page =
                    std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
            }
            const std::wstring highlighted =
                FanyImeIpc::HighlightedCandidateText(ui.page_words, ui.selected_index_in_page);
            if (FanyImeIpc::ShouldRejectPunctuationCommit(has_active_composition, page_ready, highlighted.empty()))
            {
                // TSF would replace the preedit with the punctuation if we sent
                // Normal with an empty candidate string. Leave the composition
                // intact and answer like an out-of-range selection instead. The
                // reply must still go out: HandleImeKey has no common send step,
                // and a missing reply is read as a transport failure.
                CAND_DIAG_LOGF(L"punctuation-page-missing keycode=0x{:X} input_units={} page_units={}", Global::Keycode,
                               g_inputSession ? g_inputSession->get_pinyin_sequence_with_cases().size() : 0,
                               ui.page_words.size());
                ui.selected_text = L"OutofRange";
                Global::MsgTypeToTsf = Global::DataFromServerMsgType::OutofRange;
                SendCurrentDataToClient(client_id, activation_epoch, request_id);
                return;
            }
            ui.selected_text = highlighted;

            WordItem highlighted_item;
            const bool highlighted_resolved = ResolveCandidateItem(ui.selected_index_in_page + 1, highlighted_item);
            // 首词命中率：标点收尾带上屏候选时也是一次中文候选提交（用户决策 1：只有
            // 「纯标点收尾不带候选」才排除）。真正上屏的那条候选要么是高亮项，要么（高亮
            // 停在「📅日期」入口上时）是本页第一条；is_first 按实际提交的那条算。
            // 日语候选与 ProcessSelectionKey 的 japanese_candidate 门同款排除：日语 UI
            // 模式与 R 模式临时日语解析出的 WordItem scheme 都是 JapaneseRomaji，
            // 标点收尾把它们带出来的路径不经过 ProcessSelectionKey，必须在这里单独
            // 挡住（用户决策 3）。
            int committed_index_in_page = -2;
            WordItem committed_item;
            if (highlighted_resolved)
            {
                committed_index_in_page = ui.selected_index_in_page;
                committed_item = highlighted_item;
                if (word_character_direction != 0)
                {
                    const auto edge = word_character_direction < 0 ? FanyImeIpc::HanCharacterEdge::First
                                                                   : FanyImeIpc::HanCharacterEdge::Last;
                    const auto character = FanyImeIpc::ExtractHanCharacter(CandidateOutputText(highlighted_item), edge);
                    if (character)
                    {
                        Global::MsgTypeToTsf = Global::DataFromServerMsgType::CommitExactText;
                        ui.selected_text = string_to_wstring(*character);
                    }
                }
            }
            if (committed_index_in_page >= 0 && MsimeStats::CountsTowardFirstWordSelection(committed_item))
            {
                // 造词途中按标点收尾时，前面各段也要都是首位才算命中（同 ProcessSelectionKey）。
                const auto &creating_word = GlobalIme::composition.creating_word;
                const bool prior_segments_first = !creating_word.active || creating_word.all_segments_first;
                const bool original_row_first =
                    !ui.items.empty() && FanyImeIpc::IsOriginalInputCandidate(ui.items.front());
                MsimeStats::RecordCandidateSelection(prior_segments_first &&
                                                     FanyImeIpc::IsFirstPageFirstBehindOriginalRow(
                                                         original_row_first, ui.page_index, committed_index_in_page));
            }
            SendCurrentDataToClient(client_id, activation_epoch, request_id);
        }
        else
        {
            if (GlobalIme::composition.creating_word.active)
            {
                // The creating word outlived its raw spelling. Answer Normal
                // with no candidate text: TSF prepends its own
                // word_for_creating_word mirror and commits the word plus the
                // punctuation, then this reply's ClearState closes both sides.
                Global::candidate_ui.selected_text.clear();
                Global::MsgTypeToTsf = Global::DataFromServerMsgType::Normal;
                SendCurrentDataToClient(client_id, activation_epoch, request_id);
            }
            else
            {
                // Pure punctuation with no composition: the TSF handles it
                // locally and does not read a reply, so do not leave a dead
                // frame in the reply pipe.
                ClearState();
            }
        }
        return;
    }

    /* 先处理一下通用的按键，包括所有可能的按键，如普通的拼音字符按键、空格、Tab
     * 等等，然后再在下面处理其中的特殊的按键 */
    bool composition_restored = false;
    // The client arms its Backspace reply hold from its own creating-word mirror,
    // which mirrors the state before this key. Capture that shape here so the
    // reply below can still answer a Backspace that ends the word (the post-key
    // shape is gone by then, and the hold would otherwise burn its full timeout).
    bool retreat_backspace_shape_before_key = false;
    // 前缀重算让所有编辑键（含字母/Delete）都需要协商结果；段操作（Ctrl+Backspace /
    // Ctrl+方向）的键位与修饰键条件仍由各自的 chord 判定把守，这里放宽键位限制不影
    // 响它们。
    const bool client_supports_restore = is_composition_edit_key && ClientNegotiatedCompositionRestore(client_id);
    if (is_composition_edit_key)
    {
        retreat_backspace_shape_before_key =
            Global::Keycode == VK_BACK &&
            FanyImeIpc::HasRetreatBackspaceShape(GlobalIme::composition.creating_word.active, IsUiLessMode(),
                                                 client_supports_restore);
        ScopedKeyStage engine_edit{client_id, activation_epoch, request_id, L"handle-engine"};
        ApplyCompositionEditKey(Global::Keycode, Global::Wch, Global::ModifiersDown, client_supports_restore,
                                composition_restored);
        // 横排候选左右键移的是光标：TSF 不再自己移，等 CompositionRestored 里的光标（原地不动也要回这一帧）。
        if (horizontal_arrow_key)
        {
            composition_restored = true;
        }
    }
    else if (should_forward_key_to_session)
    {
        ScopedKeyStage engine_forward{client_id, activation_epoch, request_id, L"handle-engine"};
        g_inputSession->handle_key(Global::Keycode, Global::ModifiersDown, Global::Wch);
    }
    GlobalIme::composition.segmented_pinyin = g_inputSession->get_pinyin_segmentation_with_cases();
    GlobalIme::composition.raw_input_with_cases = g_inputSession->get_pinyin_sequence_with_cases();

    // 五笔四码唯一自动上屏：敲满四码且码表只给一个候选时，直接走与空格完全相同的提交路径，
    // 用户不必再按一次空格。判定只发生在字母键插入之后（上面的 ApplyCompositionEditKey）：
    // 退格、方向键、composition_restored 等路径都不会到这里，所以「打满第四键就上屏」只有
    // 这一个入口。开关默认开；关掉后组合停在四码上等用户选。两个开关作用在不同的按键上：
    // 本分支只看第四键（落键前 raw 是 3 码），下面的顶字分支只看第五键，第四键上不会互相影响。
    //
    // 先判断要不要触发云联想
    // 判断依据：
    //  - 拼音序列长度是偶数
    //  - 最后一个字符不是大写字母
    //
    // Paging / selection must not bump async generations or re-apply cached
    // cloud/AI results (that previously reset page_index and re-cached duplicates).
    const bool suppress_async_lookup = is_paging_key || is_selection_key;

    const auto cloud_query_state = g_inputSession->get_cloud_query_state();
    if (!suppress_async_lookup && cloud_query_state.should_query)
    {
        ScopedKeyStage cloud_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateCloudInput(cloud_query_state.query_text, client_id, activation_epoch);
    }

    const bool ai_eligible =
        g_inputSession->current_scheme_type() == SchemeType::Quanpin &&
        g_inputSession->is_all_complete_pure_pinyin() && !GlobalIme::composition.creating_word.active;
    if (!suppress_async_lookup)
    {
        ScopedKeyStage ai_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateAiInput(ai_eligible ? g_inputSession->get_pinyin_segmentation() : std::string{}, client_id,
                      activation_epoch);
    }

    // The shape the key leaves behind: a Backspace that keeps the creating word
    // alive still owes the client's hold a frame even when nothing was restored
    // (a plain deletion behind the edit lock, or a no-op).
    const bool retreat_backspace_shape_after_key =
        Global::Keycode == VK_BACK && FanyImeIpc::HasRetreatBackspaceShape(GlobalIme::composition.creating_word.active,
                                                                           IsUiLessMode(), client_supports_restore);

    //
    // 普通的拼音字符，发送 preedit 到 TSF 端
    //
    if (FanyImeIpc::ShouldSendCompositionReply(
                 Global::Keycode >= 'A' && Global::Keycode <= 'Z', is_manual_pinyin_separator, false, false, false))
    {
        if (IsUiLessMode())
        {
            ScopedKeyStage prepare_reply_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
            prepare_reply_uiless.Stop();
            SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
        }
        else
        {
            if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
            {
                std::wstring preedit = GetTsfPreedit();
                Global::MsgTypeToTsf = Global::DataFromServerMsgType::Preedit;
                Global::candidate_ui.selected_text = preedit;
                SendCurrentDataToClient(client_id, activation_epoch, request_id);
            }
        }
    }
    else if (Global::Keycode == VK_BACK || Global::Keycode == VK_DELETE || composition_restored)
    {
        if (IsUiLessMode())
        {
            if (g_inputSession->get_pinyin_sequence().empty())
            {
                ClearState();
                Global::MsgTypeToTsf = Global::DataFromServerMsgType::UiLessComposition;
                Global::candidate_ui.selected_text = L"\t";
                SendCurrentDataToClient(client_id, activation_epoch, request_id);
            }
            else
            {
                ScopedKeyStage prepare_backspace_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                PrepareCandidateList(client_id, activation_epoch);
                prepare_backspace_uiless.Stop();
                SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
            }
        }
        else if (FanyImeIpc::ShouldAnswerRetreatBackspace(composition_restored, retreat_backspace_shape_before_key,
                                                          retreat_backspace_shape_after_key))
        {
            // Unlike an ordinary deletion, the retraction and the unit caret
            // jump are not mirrored by TSF on its own: for a deletion TSF
            // rebuilds its keystroke buffer from this payload, and for a jump
            // it applies the caret field. It must therefore be sent in both
            // preedit styles, and the trailing caret field pins the
            // authoritative caret.
            //
            // Every Backspace the client may be holding for gets this frame --
            // retreat, plain character deletion behind the edit lock, or a
            // no-op behind an empty history: the DLL arms its hold from the
            // creating-word mirror it saw before the key (word_for_creating_word),
            // and without this frame the default raw preedit style would send no
            // reply at all, burning the hold's full 50 ms timeout. The pre-key
            // shape keeps that promise for the Backspace that deletes the last
            // raw character and ends the word: the post-key shape is gone by
            // then, while the client is still holding. The payload then
            // describes the state the key left behind -- restored, unchanged, or
            // one character shorter when the caret deletion in
            // ApplyCompositionEditKey ran -- which is what the hold applies in
            // every outcome. The candidate page follows it below.
            Global::MsgTypeToTsf = Global::DataFromServerMsgType::CompositionRestored;
            Global::candidate_ui.selected_text =
                BuildCreateWordPipePayload(GlobalIme::composition.raw_input_with_cases,
                                           GlobalIme::composition.creating_word.prefix_text) +
                L'\t' + std::to_wstring(GlobalIme::composition.caret_position);
            SendCurrentDataToClient(client_id, activation_epoch, request_id);
            ScopedKeyStage publish_restored{client_id, activation_epoch, request_id, L"handle-candidates"};
            PublishRestoredCompositionCandidates(client_id, activation_epoch);
        }
        else if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            if (!g_inputSession->get_pinyin_sequence().empty())
            {
                std::wstring preedit = GetTsfPreedit();
                Global::MsgTypeToTsf = Global::DataFromServerMsgType::Preedit;
                Global::candidate_ui.selected_text = preedit;
                SendCurrentDataToClient(client_id, activation_epoch, request_id);
            }
        }
    }
    else if (IsUiLessMode() && is_composition_edit_key && !is_caret_move_key && Global::Keycode != VK_BACK)
    {
        ScopedKeyStage prepare_edit_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_edit_uiless.Stop();
        SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
    }

    //
    // 在以下情况下，TSF 端会请求候选字符串
    //  - 空格，会上屏第一个候选项
    //  - 数字，会上屏相应序号对应的候选项
    //
    // 空格和数字键可能会触发造词，如果数字键上屏的汉字字符串所对应的拼音比实际的拼音要短的话，
    // 那么，就可能会触发造词事件，那么，就要适时改变候选框的状态
    //
    /* VK_SPACE, Digits (T-mode digits that extend a date/time are input) */
    if (Global::Keycode == VK_SPACE ||
        FanyImeIpc::IsCandidateDigitKey(Global::Keycode))
    {
        ScopedKeyStage select_space_digit{client_id, activation_epoch, request_id, L"handle-selection"};
        ProcessSelectionKey(Global::Keycode, client_id, activation_epoch);
        select_space_digit.Stop();
        SendCurrentDataToClient(client_id, activation_epoch, request_id);
    }
    else if (is_caret_move_key)
    {
        if (IsUiLessMode())
        {
            ScopedKeyStage prepare_arrow_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
            prepare_arrow_uiless.Stop();
            SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
        }
        else
        {
            // R2/R4：前缀重算生效时光标移动会改变候选内容——前缀为空则收起候选窗，
            // 其余（含移回串尾）一律从引擎重读重建页面。移回串尾时引擎已按整串重算，
            // 但页面 items 还是旧前缀候选，只刷新页面会让那批旧候选参与结算（真机回归：
            // ni'hao'ya 右移回串尾后空格只上屏「你好」+「ya」）。整串解码（未启用或未协商）
            // 维持只刷新页面的现状（R7/AC8 零差异）。
            const std::string caret_raw = g_inputSession->get_pinyin_sequence_with_cases();
            const std::size_t prefix_end = g_inputSession->prefix_end();
            const bool caret_resegmentation =
                FanyImeIpc::ShouldResegmentCompositionByCaret(client_supports_restore, IsUiLessMode(), false, false);
            switch (FanyImeIpc::ResolveCaretArrowCandidatePublish(caret_resegmentation, prefix_end, caret_raw.size()))
            {
            case FanyImeIpc::CaretArrowCandidatePublish::Hide:
                HideCandidateWindowAndDropItems();
                break;
            case FanyImeIpc::CaretArrowCandidatePublish::RebuildFromEngine:
                // 窗口可能因之前的前缀为空状态被收起（单音节后缀从 caret=0 右移两次），
                // 必须显式请求显示；PrepareCandidateList 末尾自带 RefreshCandidatePageUi(false)。
                {
                    ScopedKeyStage prepare_arrow_rebuild{client_id, activation_epoch, request_id, L"handle-candidates"};
                    PrepareCandidateList(client_id, activation_epoch);
                }
                RequestShowCandidateWindow();
                break;
            case FanyImeIpc::CaretArrowCandidatePublish::RefreshPageOnly: {
                ScopedKeyStage refresh_arrow_page{client_id, activation_epoch, request_id, L"handle-candidates"};
                RefreshCandidatePageUi(true);
            }
            break;
            }
        }
    }
    else if ((IsCandidateNavigationKey(Global::Keycode) || arrow_moves_selection))
    {
        auto &ui = Global::candidate_ui;
        UINT result = Global::DataFromServerMsgType::NavigationIgnored;
        bool refresh = false;

        const auto move_page = [&](int offset, UINT response_type) {
            result = response_type;
            // Keyboard paging keeps the in-page selection where it is; the wheel
            // path in WorkerThread is the one that restarts it at the top.
            ScopedKeyStage move_page_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
            if (MoveCandidatePage(offset) != PageMoveResult::Unchanged)
            {
                refresh = true;
            }
        };
        const auto move_selection = [&](int offset, UINT response_type) {
            result = response_type;
            // 要在下面的扩展之前标记：扩展得按「已开始选词」只追加，不能重排已显示的候选。
            ui.begin_selection();
            if (offset > 0 && (ui.is_selection_at_last_candidate() ||
                               (ui.is_selection_at_current_page_end() && ui.is_next_page_partial_last_page())))
            {
                ScopedKeyStage expand_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
                ExpandCandidatesKeepingPagePosition();
            }
            if (ui.move_selection(offset))
            {
                refresh = true;
            }
        };

        const bool shift_down = (Global::ModifiersDown & 0b00000001u) != 0;
        // Shift+- / Shift+= append the ASCII symbol to the raw spelling. The key
        // stays claimed by the IME, so the reply has to rebuild the composition;
        // MoveCandidatePage would otherwise swallow it as a page turn. Hosts that
        // cannot apply the frame fall through to the ordinary paging path.
        if (GetConfiguredPagingMinusEqualEnabled() &&
            FanyImeIpc::IsShiftedPagingSymbolKey(Global::Keycode, Global::Wch, Global::ModifiersDown) &&
            AppendLiteralToComposition(Global::Wch, client_id, activation_epoch, request_id))
        {
            return;
        }
        if (Global::Keycode == VK_OEM_MINUS && GetConfiguredPagingMinusEqualEnabled())
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (Global::Keycode == VK_OEM_PLUS && GetConfiguredPagingMinusEqualEnabled())
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (Global::Keycode == VK_OEM_COMMA && GetConfiguredPagingCommaPeriodEnabled())
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (Global::Keycode == VK_OEM_PERIOD && GetConfiguredPagingCommaPeriodEnabled())
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (Global::Keycode == VK_OEM_4 && GetConfiguredPagingBracketsEnabled())
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (Global::Keycode == VK_OEM_6 && GetConfiguredPagingBracketsEnabled())
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (Global::Keycode == VK_TAB && GetConfiguredPagingTabEnabled())
        {
            move_page(shift_down ? -1 : 1, shift_down ? Global::DataFromServerMsgType::MovePagePrevious
                                                      : Global::DataFromServerMsgType::MovePageNext);
        }
        else if (Global::Keycode == VK_PRIOR && GetConfiguredPagingPageUpDownEnabled())
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (Global::Keycode == VK_NEXT && GetConfiguredPagingPageUpDownEnabled())
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (arrow_moves_selection)
        {
            if (Global::Keycode == VK_LEFT)
            {
                move_selection(-1, Global::DataFromServerMsgType::MoveSelectionPrevious);
            }
            else
            {
                move_selection(1, Global::DataFromServerMsgType::MoveSelectionNext);
            }
        }
        else if (GetConfiguredCandidateArrowNavigationEnabled() &&
                 (Global::Keycode == VK_UP || Global::Keycode == VK_DOWN))
        {
            if (Global::Keycode == VK_UP)
            {
                move_selection(-1, Global::DataFromServerMsgType::MoveSelectionPrevious);
            }
            else
            {
                move_selection(1, Global::DataFromServerMsgType::MoveSelectionNext);
            }
        }

        // 翻页键触发辅助码：开着的翻页键记下此刻的输入串，之后的字母进不进辅助码看输入串还是不是这一串、当前在不在
        // 第一页（见 PagingHelpcodeRewrite）。翻回第一页不用清：那时页码就把它挡住了，再往后翻又能接着用。
        if ((result == Global::DataFromServerMsgType::MovePageNext ||
             result == Global::DataFromServerMsgType::MovePagePrevious) &&
            false)
        {
        }

        if (IsUiLessMode())
        {
            if (refresh)
            {
                ScopedKeyStage refresh_nav_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                RefreshCandidatePageUi(false);
            }
            else
            {
                ScopedKeyStage ensure_nav_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                EnsureCandidatePageReady();
            }
            // Prefer selection index in page for host-drawn lists.
            if (!ui.page_words.empty())
            {
                ui.selected_index_in_page =
                    std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
            }
            SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
        }
        else
        {
            Global::MsgTypeToTsf = result;
            SendCurrentDataToClient(client_id, activation_epoch, request_id);
            if (refresh)
            {
                ScopedKeyStage refresh_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
                RefreshCandidatePageUi(true);
            }
        }
    }
}
void HandleToolbarLanguageToggle(bool from_ime_enabled)
{
    SendToTsfWorkerThreadViaNamedpipe(
        from_ime_enabled ? Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchToEn
                         : Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchToCn,
        L"");
}
} // namespace FanyNamedPipe
