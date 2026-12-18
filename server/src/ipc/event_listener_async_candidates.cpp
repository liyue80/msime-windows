// 异步候选结果回到任务线程后的合并：云联想、AI 联想和神经重排。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/candidate_requery_policy.h"
#include "ipc/candidate_rescore_budget.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "global/globals.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "ai/ai_assistant.h"
#include "ai/jev_candidate_policy.h"
#include "config/ime_config.h"
#include "utils/common_utils.h"
#include "log/candidate_diag_log.h"

using namespace event_listener_detail;

namespace
{
std::string g_jev_word;
std::string g_jev_identity;
uint64_t g_jev_generation = 0;
// 同一输入的重排回包会连着来：每次都在任务线程上重算整页，但第一页通常两三批就定了。给每个输入一个
// 上限，超出的批次只让引擎缓存变新，下一键自然读到；组合边界（提交/隐藏）要重置，避免同一串重新输入
// 时继承上一段用掉的额度。
FanyImeIpc::RescoreRequeryBudget g_rescore_requery_budget;
} // namespace

namespace event_listener_detail
{
void ClearJevSelection()
{
    g_jev_word.clear();
    g_jev_identity.clear();
    g_jev_generation = 0;
}

const std::string &JevSelectionWord()
{
    return g_jev_word;
}

void RefreshJevSelection()
{
    if (g_jev_word.empty())
        return;
    const auto &config = GetConfiguredAiAssistant();
    const auto origin = FindAiRequestOrigin(g_jev_identity, g_jev_generation);
    const auto current = g_inputSession ? g_inputSession->online_query() : std::nullopt;
    if (!config.enabled || config.provider != "jev" || !g_inputSession || origin.client_id == 0 ||
        !IsPipeActivationCurrent(origin.client_id, origin.activation_epoch) || !origin.engine_query || !current ||
        !Jev::SameQuery(*origin.engine_query, *current) || g_inputSession->get_pinyin_segmentation() != g_jev_identity)
    {
        ClearJevSelection();
        return;
    }
    auto &ui = Global::candidate_ui;
    if (ui.page_index == 0 && ui.selected_index_in_page == 0 &&
        !Jev::Promote(ui.items, g_jev_word))
        ClearJevSelection();
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
void ApplyCloudCandidate(const std::string &candidate, const std::string &pinyin, uint64_t generation,
                         const std::optional<metasequoia::OnlineQuery> &query)
{
    if (!GetConfiguredCloudCandidatesEnabled())
        return;
    // A callback can become stale after enqueueing, while earlier key tasks run.
    if (FindCloudRequestOrigin(pinyin, generation).client_id == 0 || !g_inputSession || !CanMergeAsyncCandidates())
        return;

    if (candidate.empty())
        return;

    if (GlobalIme::composition.creating_word.active)
        return;

    const auto cloud_query_state = g_inputSession->get_cloud_query_state();
    if (cloud_query_state.query_text.empty() || cloud_query_state.query_text != pinyin)
        return;

    if (Global::candidate_ui.items.empty())
        return;

    if (!query)
        return;

    auto &items = Global::candidate_ui.items;
    // 同一底词或同一种写法已经显示（词库、上一条云候选）：不动页面，也不让引擎再缓存一次。
    if (!FanyImeIpc::ShouldInsertAsyncCandidate(items, pinyin, candidate, CandidateSource::CloudSuggestion,
                                                CandidateListSpellingSettings()))
        return;

    // The engine checks the original session and composition before caching the result.
    if (!g_inputSession->apply_online_candidate(*query, candidate, CandidateSource::CloudSuggestion))
        return;
    const auto &engine_candidates = g_inputSession->get_candidates();
    const auto accepted = std::find_if(engine_candidates.begin(), engine_candidates.end(), [&](const WordItem &item) {
        return item.word == candidate && item.source == CandidateSource::CloudSuggestion;
    });
    if (accepted == engine_candidates.end())
        return;

    // Replace any previous cloud suggestion with the new unique text.
    items.erase(std::remove_if(items.begin(), items.end(),
                               [](const WordItem &item) { return item.source == CandidateSource::CloudSuggestion; }),
                items.end());

    size_t insert_index = items.size() >= 1 ? 1 : 0;
    items.insert(items.begin() + insert_index, WithFirstTraditionalSpelling(*accepted));
    Global::cloud_candidate = {true, candidate, cloud_query_state.committed_pinyin};

    Global::candidate_ui.item_total_count = static_cast<int>(items.size());
    Global::candidate_ui.page_index = 0;
    Global::candidate_ui.select_first_on_page();
    Global::candidate_ui.clear_page();
    RefreshCandidatePageUiAsync();
    PushUiLessCandidatesToOwner();
}

bool RequeryCandidatesPreservingOnline(const FanyImeIpc::CandidateUiOwner &owner)
{
    const std::vector<WordItem> before = g_inputSession->get_candidates();
    const int live_page_size =
        Global::candidate_ui.page_size > 0 ? Global::candidate_ui.page_size : GetConfiguredCandidatePageSize();
    const size_t page_size = static_cast<size_t>((std::max)(live_page_size, 1));
    const auto first_page = [page_size](const std::vector<WordItem> &items) {
        const size_t count = (std::min)(page_size, items.size());
        return std::vector<WordItem>(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(count));
    };
    const std::vector<WordItem> before_page = first_page(Global::candidate_ui.items);
    // 云/AI 候选只活在 series cache 里，reset_cache 会把它们一起清掉，而它们的请求早已回来、不会
    // 再发一次——不补回来，重查一落地它们就从列表里消失了。重查不推进在线请求的 generation，
    // 所以用当前的 online_query 原样回填即可；回填时若同一句已被整句候选占了，引擎自己会拒绝。
    std::vector<WordItem> online_items;
    std::copy_if(before.begin(), before.end(), std::back_inserter(online_items), [](const WordItem &item) {
        return item.source == CandidateSource::CloudSuggestion || item.source == CandidateSource::AiSuggestion;
    });
    // 只失效整句那层：逐前缀的词库查询和切分与重排无关，保持热缓存，下一键也不会变冷。
    // 不用 reset_cache——它自己会先冷算一遍候选，这里紧接着又算一遍。
    g_inputSession->reset_sentence_cache();
    g_inputSession->recompute_candidates();
    if (!online_items.empty())
    {
        if (const auto query = g_inputSession->online_query())
        {
            for (const WordItem &item : online_items)
                g_inputSession->apply_online_candidate(*query, item.word, item.source);
        }
    }
    // 首屏没变就不请求重画，但内部列表仍然要更新：用户马上翻页时读的是 ui.items，不能让他看到旧的后几页。
    PrepareCandidateList(owner.client_id, owner.activation_epoch);
    const std::vector<WordItem> after_page = first_page(Global::candidate_ui.items);
    const bool visible_changed = FanyImeIpc::VisibleCandidatePageChanged(before_page, after_page, page_size);
    if (visible_changed)
        RequestShowCandidateWindowDeferred();
    PushUiLessCandidatesToOwner();
    return visible_changed;
}

// 候选列表当初是按词格的静态顺序发出去的，因为打分那会儿还没算完。现在算完了：把引擎的候选缓存
// 丢掉重查一次，这一次 quanpin::make_neural_reranker 能在结果表里查到顺序，整句就落到它该在的位
// 置上。重查本身不碰模型，走的还是词格那条快路。
//
// 后台线程算的可能已经是上一次输入的了（用户没停手），所以这里不认「哪一批」，只看重查出来的词
// 序有没有真的变：没变就一个字节都不动 UI。这既挡掉了过期结果，也挡掉了模型弃权的情况。
void ApplyRescoredOrder()
{
    if (!g_inputSession || !CanMergeAsyncCandidates())
        return;
    // 造词界面占着 items，重排不该去动它。
    if (GlobalIme::composition.creating_word.active)
        return;
    if (Global::candidate_ui.items.empty())
        return;
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (!owner || !IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
        return;
    const std::string input = g_inputSession->get_pinyin_sequence_with_cases();
    if (!g_rescore_requery_budget.TryAcquire(input))
    {
        if (!input.empty())
        {
            CAND_DIAG_LOGF(L"rescore requery capped count={} input_units={}", g_rescore_requery_budget.count(),
                           input.size());
        }
        return;
    }
    (void)RequeryCandidatesPreservingOnline(owner);
}

void ResetRescoreRequeryBudget()
{
    g_rescore_requery_budget.Reset();
}

void ApplyAiCandidate(const std::string &candidate, const std::string &identity, uint64_t generation,
                      const std::optional<metasequoia::OnlineQuery> &engine_query)
{
    if (!engine_query || FindAiRequestOrigin(identity, generation).client_id == 0)
        return;
    const bool enabled = GetConfiguredAiAssistant().enabled;
    const bool has_session = static_cast<bool>(g_inputSession);
    const bool non_pinyin = has_session && g_inputSession->current_scheme_type() != SchemeType::Quanpin;
    const bool complete = has_session && g_inputSession->is_all_complete_pure_pinyin();
    const std::string current_identity = has_session ? g_inputSession->get_pinyin_segmentation() : std::string{};
    if (!enabled || candidate.empty() || !has_session || non_pinyin || !complete ||
        GlobalIme::composition.creating_word.active || current_identity != identity || !CanMergeAsyncCandidates())
    {
        (void)0;
        return;
    }
    auto &items = Global::candidate_ui.items;
    const auto query = g_inputSession->get_cloud_query_state();
    if (GetConfiguredAiAssistant().provider == "jev")
    {
        const auto current = g_inputSession->online_query();
        if (!current || !Jev::SameQuery(*engine_query, *current))
            return;
        // The server owns this presentation order; preserve each WordItem's original metadata
        // so selecting a partial or dictionary candidate still follows the normal commit path.
        if (Global::candidate_ui.page_index != 0 || Global::candidate_ui.selected_index_in_page != 0 ||
            !Jev::Promote(items, candidate))
            return;
        g_jev_word = candidate;
        g_jev_identity = identity;
        g_jev_generation = generation;
        RefreshCandidatePageUiAsync();
        PushUiLessCandidatesToOwner();
        return;
    }
    // 与云候选一致：同一底词或同一种写法已经显示时，不删、不重插、不重置页码、不让引擎再缓存一次；
    // 缓存命中后再次应用时才不会把翻页打乱。
    if (!FanyImeIpc::ShouldInsertAsyncCandidate(items, identity, candidate, CandidateSource::AiSuggestion,
                                                CandidateListSpellingSettings()))
        return;

    if (!g_inputSession->apply_online_candidate(*engine_query, candidate, CandidateSource::AiSuggestion))
        return;
    const auto &engine_candidates = g_inputSession->get_candidates();
    const auto accepted = std::find_if(engine_candidates.begin(), engine_candidates.end(), [&](const WordItem &item) {
        return item.word == candidate && item.source == CandidateSource::AiSuggestion;
    });
    if (accepted == engine_candidates.end())
        return;

    // Only replace prior AI rows when inserting a genuinely new suggestion text.
    items.erase(std::remove_if(items.begin(), items.end(),
                               [](const WordItem &item) { return item.source == CandidateSource::AiSuggestion; }),
                items.end());
    const size_t insert_index = std::min<size_t>(2, items.size());
    items.insert(items.begin() + insert_index, WithFirstTraditionalSpelling(*accepted));
    (void)0;
    Global::ai_candidate = {true, candidate, query.committed_pinyin};
    Global::candidate_ui.item_total_count = static_cast<int>(items.size());
    Global::candidate_ui.page_index = 0;
    Global::candidate_ui.select_first_on_page();
    Global::candidate_ui.clear_page();
    RefreshCandidatePageUiAsync();
    PushUiLessCandidatesToOwner();
}

} // namespace FanyNamedPipe
