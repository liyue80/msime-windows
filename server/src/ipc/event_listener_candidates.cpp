// 候选页的构建与发布：按输入模式查候选（PrepareCandidateList）、组页并发布给候选窗，
// 以及调频用的排序键和翻页时的候选扩展。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_display_text.h"
#include "ipc/candidate_expansion_policy.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/queried_candidate_arrangement_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/input_key_policy.h"
#include "utils/common_utils.h"
#include <utf8.h>
#include "global/globals.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "config/ime_config.h"
#include "ai/jev_candidate_policy.h"
#include "settings/collocation_model.h"
#include "log/candidate_diag_log.h"

using namespace event_listener_detail;

namespace
{
// The engine's local mode queries take a resolved ShuangpinProfile and default it to Xiaohe. The
// modules this file used to call resolved the *configured* scheme instead, so every call site here
// has to pass this explicitly: letting the default through would silently decode J mode, emoji and
// kaomoji as Xiaohe for anyone on Ziranma, Shoudao or Microsoft shuangpin.
std::string BuildCurrentCandidatePage();


// 只认开关打开的那一边：英文候选的译文由英文候选那边的开关管，中文里混输的英文也一样。
// 键的推导本身在 FanyImeIpc::CandidateTranslationQuery，发请求、组页和重绘判断共用那一份。
// 快捷短语混进全拼/双拼的普通候选（Shift+K 模式另走
// IsQuickPhraseInput）：按整串编码精确匹配，只在输入是纯小写字母、不在造词、光标前缀
// 没截断时出现。整组插在第 slot 个普通候选之前，槽位由调频学出来，最大是每页候选数减一：
// 组前面最多有这么多个普通候选。放置在繁体写法展开之前，按候选个数数；前面的候选展开出多种写法时，
// 组在显示上随之后移，可能落到第二页。
// 不看辅助码：双拼开着辅助码时，任何「完整音节 + 一个字母」的奇数长编码（dia = di + a）
// 都会被认成带辅助码，按辅助码拦掉就等于这类编码永远出不来。整串精确等于用户自定义的
// 编码时，按短语处理。
// 日期时间混入普通候选的唤醒词，与 Shift+T 模式同一套（rq / riqi / date、sj / shijian / time、
// xq / xingqi / week）。整串精确匹配才算：全拼直接认原始输入；双拼的整拼要按方案换算，shijian 在
// 小鹤里打成 uijm，所以再拿换算出的全拼认一次。
// 符号混输按整串编码查。双拼的按键串是音节码，用户要的是它读出来的全拼（小鹤 sj 是 san → ③），
// 所以先查换算出的全拼；全拼查不到再查原始按键，alpha 这类不是音节的编码在双拼下照样能混。
// U 模式（部件拆字反查）：唤醒键 U 之后已经输入了至少一个部件字母才算一次可查询的输入。
// Shift+T 后面那一串按当前方案归一：双拼的整拼唤醒词（小鹤 uijm）换成全拼 shijian，其余原样。
} // namespace

namespace event_listener_detail
{
void EnsureCandidatePageReady()
{
    if (!Global::candidate_ui.page_words.empty())
    {
        return;
    }
    if (Global::candidate_ui.items.empty())
    {
        return;
    }
    BuildCurrentCandidatePage();
}

std::wstring BuildUiLessCandidatePageW()
{
    EnsureCandidatePageReady();
    auto &ui = Global::candidate_ui;
    if (ui.page_words.empty() && !ui.items.empty())
    {
        BuildCurrentCandidatePage();
    }
    std::wstring page;
    for (size_t i = 0; i < ui.page_words.size(); ++i)
    {
        if (i != 0)
        {
            page += L',';
        }
        page += ui.page_words[i];
    }
    return page;
}

} // namespace event_listener_detail

namespace
{
// 卷轴展开面板一次最多带出的后续候选数。滚到底部时界面会请求再展开一批，
// 已加载的候选超过这个数时只显示前面这些。
constexpr size_t kExpandedCandidateLimit = 300;

std::string BuildCurrentCandidatePage()
{
    auto &ui = Global::candidate_ui;
    ui.clear_page();
    const bool show_fixed_badge = GetConfiguredCandidateFixedBadge();
    const std::string fixed_badge_style = GetConfiguredCandidateFixedBadgeStyle();
    const std::string ai_badge = AiSuggestionBadge(GetConfiguredCandidateAiBadgeStyle());
    const bool show_sentence_source_badge = GetConfiguredAssocSentenceSourceBadge();
    const bool show_autocorrect_marker = GetConfiguredQuanpinAutocorrectMarker();
    const std::string collocation_badge =
        show_sentence_source_badge
            ? " 〔" + std::string(collocation::BadgeForModel(GetConfiguredAssocSentenceCollocationModel())) + "〕"
            : std::string();
    const int start = ui.current_page_start();
    const int loop = ui.current_page_count();
    int maxCount = 0;
    std::string candidate_string;
    bool fuzzy_pinyin_hint_shown = false;
    const std::string typed_pinyin = g_inputSession->get_pinyin_segmentation();
    const auto typed_pinyin_segments = quanpin::split_segments(typed_pinyin);
    for (int i = 0; i < loop; i++)
    {
        const auto &item = ui.items[start + i];
        const std::string word = CandidateOutputText(item);
        CandidateViewItem view;
        view.text = word;
        if (show_autocorrect_marker && !item.corrected_from.empty() && !item.jianpin_expansion)
            view.text += "*";
        if (item.fuzzy && ApplyFuzzyPinyinHint(view, !fuzzy_pinyin_hint_shown, typed_pinyin_segments,
                                               quanpin::split_segments(FuzzyPinyinDisplayReading(item))))
            fuzzy_pinyin_hint_shown = true;
        if (item.word == JevSelectionWord() && Jev::IsPoolSource(item) && item.fixed_position == 0)
            view.badge = " 〔Jev〕";
        else if (item.source == CandidateSource::CloudSuggestion)
            view.badge = " ☁️";
        else if (item.source == CandidateSource::AiSuggestion)
            view.badge = ai_badge;
        else if (show_sentence_source_badge)
        {
            if (item.source == CandidateSource::Generated && item.sentence_association)
                view.badge = " 〔Trigram〕";
            else if (item.source == CandidateSource::Fallback && item.sentence_association)
                view.badge = " 〔Unigram〕";
            else if (item.source == CandidateSource::NeuralDesktop)
                view.badge = " 〔神经D〕";
            else if (item.source == CandidateSource::NeuralKeyboard)
                view.badge = " 〔神经K〕";
            else if (item.source == CandidateSource::Collocation)
                view.badge = collocation_badge;
        }
        view.fixed_position = item.fixed_position > 0;
        ApplyFixedPositionBadge(view, show_fixed_badge, fixed_badge_style);
        const std::string visible = view.text + view.annotation + view.badge;
        const int display_length = static_cast<int>(utf8::distance(visible.begin(), visible.end()));
        candidate_string += CandidateViewHtml(view);
        ui.page_views.push_back(std::move(view));
        maxCount = (std::max)(maxCount, display_length);
        ui.page_words.push_back(string_to_wstring(word));
        if (i < loop - 1)
            candidate_string += ",";
    }
    if (maxCount > 2)
        ui.cur_page_max_word_len = maxCount;
    ui.cur_page_item_cnt = loop;
    if (!ui.page_words.empty())
    {
        ui.selected_index_in_page = std::clamp(ui.selected_index_in_page, 0, loop - 1);
        ui.selected_text = ui.page_words[ui.selected_index_in_page];
    }
    return candidate_string;
}
// Copy the page the worker just finished into an immutable value for the CandidatePages module. This is the single
// build point: set_items() and clear_page() are only intermediate steps of a rebuild, so publishing there would hand
// the UI a half-built page.
FanyImeIpc::CandidatePage BuildCandidatePageValue(const std::wstring &candidate_string)
{
    const auto &ui = Global::candidate_ui;
    auto snapshot = std::make_shared<Global::CandidatePageSnapshot>();
    snapshot->page_views = ui.page_views;
    snapshot->page_words = ui.page_words;
    snapshot->candidate_string = candidate_string;
    snapshot->page_index = ui.page_index;
    snapshot->page_start = ui.current_page_start();
    snapshot->selected_index_in_page = ui.selected_index_in_page;
    // 字母选词只在 V 组合且列表真是候选时成立：只剩兜底原样串时按字母选中的是同一套键，但列表不是候选。
    snapshot->letter_labels = false;
    snapshot->page_count = ui.current_page_count();
    snapshot->page_item_count = ui.cur_page_item_cnt;
    snapshot->has_previous_page = ui.has_prev_page();
    snapshot->has_next_page =
        ui.has_next_page() || (ui.is_current_page_full() && FanyNamedPipe::CanExpandCandidatesKeepingPagePosition());
    if (Global::candidate_expand_panel_open.load(std::memory_order_acquire) && !IsUiLessMode())
    {
        // 展开面板只显示文字，徽标、辅助码与译文仍只在首行（当前页）上。
        const size_t start = static_cast<size_t>(ui.current_page_start() + ui.current_page_count());
        const size_t end = (std::min)(ui.items.size(), start + kExpandedCandidateLimit);
        snapshot->expanded_start = static_cast<int>(start);
        for (size_t i = start; i < end; ++i)
            snapshot->expanded_words.push_back(
                string_to_wstring(CandidateOutputText(ui.items[i])));
    }

    FanyImeIpc::CandidatePage page;
    page.input = g_inputSession ? g_inputSession->get_pinyin_sequence_with_cases() : std::string{};
    // 页大小变化会重排整个列表；旧布局的绘制回显不得盖到新页上。
    const int page_size = ui.page_size > 0 ? ui.page_size : GetConfiguredCandidatePageSize();
    page.layout_epoch = static_cast<std::uint64_t>(page_size);
    page.page_size = page_size;
    page.snapshot = std::move(snapshot);
    page.items = std::make_shared<const std::vector<WordItem>>(ui.items);
    return page;
}

FanyImeIpc::CandidatePage BuildPublishableCandidatePage()
{
    RefreshJevSelection();
    const std::string candidate_string = BuildCurrentCandidatePage();
    // Host-drawn UI wants plain words (Microsoft IME style), not helpcodes.
    const std::wstring published = IsUiLessMode() ? BuildUiLessCandidatePageW() : string_to_wstring(candidate_string);
    return BuildCandidatePageValue(published);
}
} // namespace

namespace event_listener_detail
{
void RefreshCandidatePageUi(bool show_window)
{
    auto page = BuildPublishableCandidatePage();
    CAND_DIAG_LOGF(L"candidate UI refreshed show={} uiless={} items={} page_words={} selected={} page={} "
                   L"serialized_units={}",
                   show_window, IsUiLessMode(), Global::candidate_ui.items.size(),
                   Global::candidate_ui.page_words.size(), Global::candidate_ui.selected_index_in_page,
                   Global::candidate_ui.page_index, page.snapshot ? page.snapshot->candidate_string.size() : 0);
    if (show_window)
        ShowCandidatePage(std::move(page));
    else
        PublishCandidatePage(std::move(page));
}

void RefreshCandidatePageUiAsync()
{
    auto page = BuildPublishableCandidatePage();
    if (IsUiLessMode())
    {
        PublishCandidatePage(std::move(page));
        return;
    }
    UpdateCandidatePage(std::move(page));
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
std::string CurrentRankingContextKey()
{
    if (!g_inputSession)
        return {};
    std::string converted = g_inputSession->get_quanpin();
    if (converted.empty())
        converted = g_inputSession->get_pinyin_segmentation();
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return converted;
    std::string plain = converted;
    plain.erase(std::remove(plain.begin(), plain.end(), '\''), plain.end());
    const bool correction_aliases = GetConfiguredQuanpinAutocorrectTransposition() ||
                                    GetConfiguredQuanpinAutocorrectNeighbor();
    const auto cuts = quanpin::cut_pinyin_by_mode(plain, "correction", correction_aliases);
    return cuts.empty() ? converted : quanpin::join_segments(cuts.front());
}

namespace
{
// 当前候选列表按哪种字形显示：PrepareCandidateList 组页、RespellCandidatesForCharacterSetChange 切换字形时记下。
// 只在任务线程上读写。
std::string g_candidate_list_character_set;
// PrepareCandidateList 组页时这张列表有没有按字形展开写法（简拼与普通拼音的候选有，V 模式、日期时间、
// Y 模式原文、补的整串候选这些没有）。没有展开的列表切换字形时不换写法。只在任务线程上读写。
bool g_candidate_list_spelled_by_character_set = false;

FanyImeIpc::OriginalInputState CurrentOriginalInputState()
{
    const std::string input = g_inputSession->get_pinyin_sequence_with_cases();
    FanyImeIpc::OriginalInputState state;
    state.scheme = g_inputSession->current_scheme_type();
    state.creating_word_active = GlobalIme::composition.creating_word.active;
    state.caret_at_end = g_inputSession->prefix_end() == input.size();
    return state;
}

bool CandidateListAcceptsExpansion()
{
    return g_inputSession != nullptr;
}
} // namespace

const std::string &CandidateListCharacterSet()
{
    return g_candidate_list_character_set;
}

bool CanExpandCandidatesKeepingPagePosition()
{
    return CandidateListAcceptsExpansion() && g_inputSession->can_expand_initial_candidates();
}

// Pulls the next batch of candidates out of the session without disturbing
// where the user currently is: set_items resets the page and the selection, so
// both are restored afterwards. Returns false when nothing more was loaded, or
// when everything loaded was already on the list.
bool ExpandCandidatesKeepingPagePosition()
{
    auto &ui = Global::candidate_ui;
    if (!CandidateListAcceptsExpansion() || !g_inputSession->expand_initial_candidates())
    {
        return false;
    }
    auto expanded = g_inputSession->get_candidates();
    user_dictionary::apply_fixed_positions(
        user_dictionary::default_user_db_path(), CurrentRankingContextKey(), expanded, true,
        [](const std::string &key, const std::string &value) { return g_inputSession->find_candidate(key, value); });
    expanded = WithTraditionalVariants(std::move(expanded));
    expanded = FanyImeIpc::WithOriginalInputCandidate(
        std::move(expanded), g_inputSession->get_pinyin_sequence_with_cases(), CurrentOriginalInputState());
    return FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded));
}

// Moves one page in `offset`'s direction, expanding the candidate list first
// when the move would run off the end. Anything other than Unchanged needs a
// UI refresh.
PageMoveResult MoveCandidatePage(int offset)
{
    auto &ui = Global::candidate_ui;
    ui.begin_selection();
    if (offset > 0 && ui.is_next_page_partial_last_page())
    {
        // Populate the last partial page before entering it, so the first
        // display of that page is already full.
        ExpandCandidatesKeepingPagePosition();
    }
    else if (offset > 0 && !ui.has_next_page())
    {
        const bool current_page_was_full = ui.is_current_page_full();
        if (ExpandCandidatesKeepingPagePosition() && !current_page_was_full)
        {
            // Newly loaded items first fill the unused slots on the current last
            // page. Refresh that page instead of skipping those items by
            // advancing immediately.
            return PageMoveResult::CurrentPageRefilled;
        }
    }
    if (offset < 0 ? ui.has_prev_page() : ui.has_next_page())
    {
        ui.page_index += offset;
        return PageMoveResult::Moved;
    }
    return PageMoveResult::Unchanged;
}

int MoveToExpandedCandidate(int absolute_index, const std::wstring &expected_text)
{
    auto &ui = Global::candidate_ui;
    if (ui.page_size <= 0 || expected_text.empty())
        return -1;
    const auto matches = [&](size_t index) {
        return string_to_wstring(CandidateOutputText(ui.items[index])) ==
               expected_text;
    };
    // 点下去之后候选可能被异步结果插队；下标对不上时按显示文字重新定位，同字取最靠前的那个。
    size_t index = static_cast<size_t>((std::max)(absolute_index, 0));
    if (index >= ui.items.size() || !matches(index))
    {
        index = 0;
        while (index < ui.items.size() && !matches(index))
            ++index;
        if (index >= ui.items.size())
            return -1;
    }
    ui.begin_selection();
    const auto [page, index_in_page] = ui.locate(static_cast<int>(index));
    ui.page_index = page;
    ui.selected_index_in_page = index_in_page;
    ui.clear_page();
    return ui.selected_index_in_page;
}

std::string CandidateDatabaseKey(const WordItem &item, const std::string &context_key)
{
    if (!item.canonical_pinyin.empty())
        return item.canonical_pinyin;
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return item.pinyin;
    auto segments = quanpin::split_segments(context_key);
    size_t han_count = 0;
    for (const unsigned char ch : item.word)
        if ((ch & 0xC0) != 0x80 && ch >= 0xE0) ++han_count;
    if (segments.empty() || han_count == 0)
        return item.pinyin;
    if (segments.size() > han_count)
        segments.resize(han_count);
    return quanpin::join_segments(segments);
}

std::pair<std::string, std::string> RankingKeysForCandidate(const WordItem &item)
{
    // 混输组合里五笔候选与拼音候选共存，按候选自己的方案选键：五笔候选写码表（context 是带版本前缀的码，
    // entry 是码表里的码），拼音候选写拼音词典。此时 CurrentRankingContextKey() 从 get_quanpin()
    // 取到的正是那串字母的拼音上下文，可以直接用。
    const std::string context_key = CurrentRankingContextKey();
    return {context_key, CandidateDatabaseKey(item, context_key)};
}

// Stopwatch for the per-keystroke candidate build. Everything this function does
// runs on the shared task thread, so a stall anywhere in it delays the hide/show
// messages queued behind it — which is what reaches the screen as flicker. The
// splits exist to tell those segments apart: the engine candidate lookup and the
// user-dictionary fixed-position pass both touch a database, and only a
// measurement says which one is paying for it.
class CandidateBuildTimer
{
  public:
    // Milliseconds since the previous split, then restarts the segment.
    double Split()
    {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - last_).count();
        last_ = now;
        return ms;
    }
    double TotalMs() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count();
    }

  private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_ = start_;
};

// 与 PrepareCandidateList 发混输请求时同一套条件：开关关了、光标截断了整串时，这些行本来就不会再查回来。
// 普通候选的固定位置。五笔会话里五笔候选与（混输时追加的）拼音候选各按自己的上下文结算，分区规则与引擎
// InputSession::apply_candidate_positions 一致：五笔候选的上下文是带版本前缀的码（与写入时
// RankingKeysForCandidate 同一个键），不能拿码去按拼音切分；拼音候选照旧用拼音上下文。两区各自排好后按
// 「五笔在前、拼音在后」拼回，同词只留五笔那份。
static void ApplyFixedPositionsToQueriedCandidates(std::vector<WordItem> &items)
{
    const std::string user_db = user_dictionary::default_user_db_path();
    const bool single_letter = g_inputSession->get_pinyin_sequence().size() == 1;
    const auto find_in_session = [](const std::string &key, const std::string &value) {
        return g_inputSession->find_candidate(key, value);
    };
    user_dictionary::apply_fixed_positions(user_db, CurrentRankingContextKey(), items, single_letter, find_in_session);
}
void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch)
{
    CandidateBuildTimer segment;
    auto &ui = Global::candidate_ui;
    const std::string character_set = GetConfiguredCharacterSet();
    bool spelled_by_character_set = false;
    std::string pinyin = wstring_to_string(Global::PinyinString);
    const std::string current_input = g_inputSession->get_pinyin_sequence_with_cases();
    std::vector<WordItem> items = g_inputSession->get_candidates();
    if (!GlobalIme::composition.creating_word.active)
    {
        ApplyFixedPositionsToQueriedCandidates(items);
        const auto original_state = CurrentOriginalInputState();
        const bool original_offered = FanyImeIpc::ShouldOfferOriginalInput(current_input, original_state);
        const size_t page_size = FanyImeIpc::OrdinaryPageSizeBehindOriginalInput(GetConfiguredCandidatePageSize(),
                                                                                original_offered);
        items = FanyImeIpc::ArrangeQueriedCandidates(
            std::move(items), g_inputSession->get_pinyin_sequence().size() == 1,
            [&](std::vector<WordItem> queried) {
                return WithTraditionalVariantsFor(std::move(queried), character_set);
            },
            page_size);
        items = FanyImeIpc::WithOriginalInputCandidate(std::move(items), current_input, original_state);
        spelled_by_character_set = true;
    }
    if (items.empty() && !FanyImeIpc::IsCaretPrefixEmpty(g_inputSession->prefix_end(),
                                                        g_inputSession->get_pinyin_sequence_with_cases().size()))
    {
        const bool literal_spelling = current_input.find_first_of("-_+") != std::string::npos;
        std::string fallback = literal_spelling ? current_input : pinyin;
        if (fallback.empty())
            fallback = current_input;
        if (!fallback.empty())
            items.emplace_back(fallback, fallback, 1, CandidateSource::Fallback);
        spelled_by_character_set = false;
    }
    g_candidate_list_character_set = character_set;
    g_candidate_list_spelled_by_character_set = spelled_by_character_set;
    ui.set_items(std::move(items));
    ui.page_input = current_input;
    ui.page_prefix_end = g_inputSession->prefix_end();
    RefreshCandidatePageUi(false);
    PublishCandidateUiOwner(client_id, activation_epoch);
    CAND_DIAG_LOGF(L"candidate build total_ms={:.1f} items={} input_units={}", segment.TotalMs(),
                   ui.items.size(), current_input.size());
}
// A commit or selection key may only use the page that belongs to the input it
// is committing. If the page was never built, or it was built for an older
// input, rebuild it from the engine before the caller reads page_words. The
// alternative is what produced the swallowed first character: an empty page
// turned space into OutofRange and a punctuation key into a Normal reply with
// no candidate, so TSF replaced the preedit with the punctuation alone.
bool EnsureCandidatePageForComposition(uint64_t client_id, uint64_t activation_epoch)
{
    if (!g_inputSession)
    {
        return false;
    }
    auto &ui = Global::candidate_ui;
    const std::string raw = g_inputSession->get_pinyin_sequence_with_cases();
    FanyImeIpc::CommitPageState state;
    state.page_has_words = !ui.page_words.empty();
    state.composition_empty = raw.empty();
    state.page_matches_composition =
        state.composition_empty || (ui.page_input == raw && ui.page_prefix_end == g_inputSession->prefix_end());
    if (FanyImeIpc::CommitPageUsable(state))
    {
        return true;
    }
    if (!FanyImeIpc::ShouldRebuildCommitPage(state))
    {
        return false;
    }
    CAND_DIAG_LOGF(L"candidate-page-rebuild reason={} input_units={} page_units={} page_input_units={}",
                   state.page_has_words ? L"stale" : L"missing", raw.size(), ui.page_words.size(),
                   ui.page_input.size());
    PrepareCandidateList(client_id, activation_epoch);
    state.page_has_words = !ui.page_words.empty();
    state.page_matches_composition =
        state.composition_empty || (ui.page_input == raw && ui.page_prefix_end == g_inputSession->prefix_end());
    const bool usable = FanyImeIpc::CommitPageUsable(state);
    if (!usable)
    {
        CAND_DIAG_LOGF(L"candidate-page-rebuild-empty input_units={} page_units={}", raw.size(), ui.page_words.size());
    }
    return usable;
}

namespace
{
// 只换当前列表的写法，不重新组页：翻页扩展出的候选、已插入的云和 AI 候选、混输结果按原来的先后顺序留着。
// 写法全归列表里别的底词的候选（「余」「馀」同在列表时的「馀」）切到繁体时不出现，切回简体也找不回来，
// 要到下一次组页。高亮回到切换前那个底词的写法组组首，新列表里没有它时落在第一页第一项。
void RespellCandidateListKeepingHighlight(const std::string &character_set)
{
    auto &ui = Global::candidate_ui;
    const size_t highlighted_index = static_cast<size_t>(ui.current_page_start() + ui.selected_index_in_page);
    const bool selection_started = ui.selection_started;
    auto respelled = FanyImeIpc::RespellCandidateList(
        std::move(ui.items), highlighted_index, ui.page_size,
        [&](std::vector<WordItem> items) { return WithTraditionalVariantsFor(std::move(items), character_set); });
    ui.set_items(std::move(respelled.items));
    ui.page_index = respelled.highlight.page_index;
    ui.selected_index_in_page = respelled.highlight.index_in_page;
    ui.selection_started = selection_started;
}
} // namespace

bool RespellCandidatesForCharacterSetChange()
{
    if (!g_inputSession || Global::candidate_ui.items.empty() ||
        g_candidate_list_character_set == GetConfiguredCharacterSet())
        return false;
    if (!FanyImeIpc::CandidateListFollowsCharacterSet(false, false, false))
        return false;
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (!owner || !IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
        return false;
    const std::string character_set = GetConfiguredCharacterSet();
    g_candidate_list_character_set = character_set;
    // 没有按字形展开过写法的列表原样留着，显示时按新字形逐项转换（CandidateOutputText）。
    if (g_candidate_list_spelled_by_character_set)
        RespellCandidateListKeepingHighlight(character_set);
    RefreshCandidatePageUi(false);
    RequestShowCandidateWindow();
    PushUiLessCandidatesToOwner();
    return true;
}
} // namespace FanyNamedPipe
