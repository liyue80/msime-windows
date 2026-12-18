#include "input_session.h"
#include "../quanpin/quanpin_query.h"
#include "../quanpin/quanpin_utils.h"
#include <algorithm>
#include <cctype>

namespace metasequoia
{
namespace
{
std::string remove_delimiters(const std::string &segmented)
{
    std::string normalized;
    normalized.reserve(segmented.size());
    for (const char ch : segmented)
        if (ch != '\'')
            normalized.push_back(ch);
    return normalized;
}

void remove_consumed_leading_separators(std::string &raw_input, std::string &raw_input_with_cases)
{
    size_t count = 0;
    while (count < raw_input.size() && raw_input[count] == '\'')
        ++count;
    raw_input.erase(0, count);
    count = 0;
    while (count < raw_input_with_cases.size() && raw_input_with_cases[count] == '\'')
        ++count;
    raw_input_with_cases.erase(0, count);
}

constexpr size_t kMaxLearnedSentenceSyllables = 7;

size_t count_han_chars(const std::string &text)
{
    size_t count = 0;
    for (unsigned char ch : text)
        if ((ch & 0xC0) != 0x80 && ch >= 0xE0)
            ++count;
    return count;
}

std::string normalize_canonical_pinyin_for_word(const std::string &pinyin, const std::string &word)
{
    if (pinyin.empty())
        return {};
    const auto segments = quanpin::split_segments(pinyin);
    if (segments.empty() || segments.size() != count_han_chars(word))
        return {};
    for (const auto &segment : segments)
        if (segment.empty() || !quanpin::is_complete_pinyin_input(segment))
            return {};
    return quanpin::join_segments(segments);
}

std::string append_canonical_pinyin(const std::string &prefix, const std::string &suffix)
{
    if (prefix.empty())
        return suffix;
    if (suffix.empty())
        return {};
    return prefix + "'" + suffix;
}

unsigned autocorrect_mask_from_request(const QueryRequest &request)
{
    return quanpin::autocorrect_types_from_switches(
        request.enable_quanpin_autocorrect_transposition, request.enable_quanpin_autocorrect_neighbor,
        request.enable_quanpin_autocorrect_deletion, request.enable_quanpin_autocorrect_insertion);
}
} // namespace

void InputSession::handle_engine_key(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch)
{
    engine_.handle_key(vk, modifiers_down, wch);
    online_requests_.invalidate();
    refresh_prefix_candidates();
}

void InputSession::recompute_candidates()
{
    if (has_pending_pinyin_sequence_ || has_pending_pinyin_sequence_with_cases_)
    {
        apply_pending_sequence();
        return;
    }
    engine_.handle_key(0, 0, 0);
    refresh_prefix_candidates();
}

SchemeType InputSession::current_scheme_type() const { return engine_.current_scheme_type(); }

void InputSession::reset_state()
{
    clear_pending_sequence();
    reset_composition();
}

void InputSession::reset_cache()
{
    engine_.reset_cache();
    if (canonical_phrase_engine_)
        canonical_phrase_engine_->reset_cache();
    prefix_query_input_.clear();
}

void InputSession::reset_sentence_cache()
{
    engine_.reset_sentence_cache();
    if (canonical_phrase_engine_)
        canonical_phrase_engine_->reset_sentence_cache();
    prefix_query_input_.clear();
}

const std::vector<WordItem> &InputSession::get_candidates() const { return candidates(); }
bool InputSession::can_expand_initial_candidates() const { return engine_.can_expand_initial_candidates(); }
bool InputSession::expand_initial_candidates() { return engine_.expand_initial_candidates(); }

std::optional<WordItem> InputSession::find_candidate(const std::string &key, const std::string &value)
{
    return engine_.find_candidate(SchemeType::Quanpin, key, value);
}

const QueryRequest &InputSession::request() const { return engine_.get_request(); }
const std::string &InputSession::get_pinyin_sequence() const { return request().raw_input; }

const std::string &InputSession::get_pinyin_sequence_with_cases() const
{
    return request().raw_input_with_cases.empty() ? request().raw_input : request().raw_input_with_cases;
}

const std::string &InputSession::get_pure_pinyin_sequence() const { return request().normalized_input; }

const std::string &InputSession::get_pinyin_segmentation() const
{
    return request().normalized_segmentation.empty() ? request().segmentation : request().normalized_segmentation;
}

std::string InputSession::get_pinyin_segmentation_with_cases() const
{
    if (!request().raw_segmentation.empty())
        return request().raw_segmentation;
    return get_pinyin_sequence_with_cases();
}

std::string InputSession::build_pinyin_segmentation_with_cases() const { return get_pinyin_segmentation_with_cases(); }
std::string InputSession::get_quanpin() const { return request().normalized_input; }

bool InputSession::is_all_complete_pure_pinyin() const
{
    const auto &segmentation =
        request().normalized_segmentation.empty() ? request().segmentation : request().normalized_segmentation;
    return !segmentation.empty() && quanpin::is_complete_pinyin_input(segmentation);
}

bool InputSession::reads_as_pinyin() const
{
    std::string raw = remove_delimiters(request().raw_input);
    std::transform(raw.begin(), raw.end(), raw.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (raw.empty())
        return false;
    return !quanpin::cut_one_piece_min_segments(raw, false).empty();
}

void InputSession::set_pinyin_sequence(const std::string &pinyin_sequence)
{
    pending_pinyin_sequence_ = pinyin_sequence;
    has_pending_pinyin_sequence_ = true;
}

void InputSession::set_pinyin_sequence_with_cases(const std::string &pinyin_sequence)
{
    pending_pinyin_sequence_with_cases_ = pinyin_sequence;
    has_pending_pinyin_sequence_with_cases_ = true;
}

int InputSession::store_user_phrase(std::string pinyin, std::string word)
{
    return engine_.create_word(std::move(pinyin), std::move(word));
}

int InputSession::store_user_phrase_from_canonical_pinyin(std::string pinyin, std::string word, bool permanent)
{
    if (!canonical_phrase_engine_)
        canonical_phrase_engine_ = std::make_unique<QuanpinEngine>(paths_);
    return canonical_phrase_engine_->create_word_from_canonical_pinyin(std::move(pinyin), std::move(word), permanent);
}

std::optional<std::string> InputSession::learn_sentence_candidate(const WordItem &selected)
{
    const std::string canonical = normalize_canonical_pinyin_for_word(selected.canonical_pinyin, selected.word);
    if (canonical.empty() || quanpin::split_segments(canonical).size() > kMaxLearnedSentenceSyllables)
        return std::nullopt;
    if (store_user_phrase_from_canonical_pinyin(canonical, selected.word) != 0)
        return "Unable to persist the selected sentence.";
    return std::nullopt;
}

int InputSession::remove_candidate(std::string pinyin, std::string word)
{
    if (remove_delimiters(request().raw_input).size() == 1)
        return -1;
    return engine_.delete_by_pinyin_and_word(SchemeType::Quanpin, std::move(pinyin), std::move(word));
}

int InputSession::cache_dynamic_candidate(const std::string &pinyin, const std::string &word, CandidateSource source)
{
    const int cache_result = engine_.cache_dynamic_candidate(pinyin, word, source);
    (void)engine_.cache_dynamic_candidate_for_current_request(word, source);
    return cache_result;
}

InputSession::SelectionTransition InputSession::advance_composition_after_selection(
    const std::string &selected_pinyin, const std::string &selected_word, const std::string &selected_canonical_pinyin)
{
    SelectionTransition transition;
    transition.selected_canonical_pinyin = selected_canonical_pinyin;
    transition.full_pure_pinyin = request().normalized_input;
    const std::string current_segmentation =
        request().normalized_segmentation.empty() ? request().segmentation : request().normalized_segmentation;
    const std::string current_segmentation_with_cases = get_pinyin_segmentation_with_cases();
    const std::string selected_pure_pinyin = remove_delimiters(selected_pinyin);
    const std::string raw_input_with_cases = request().raw_input_with_cases.empty() ? request().raw_input
                                                                                      : request().raw_input_with_cases;
    size_t consumed_letters = selected_pure_pinyin.size();
    const unsigned autocorrect_types = autocorrect_mask_from_request(request());
    if (autocorrect_types != 0 && raw_input_with_cases.find('\'') == std::string::npos)
    {
        if (const auto aligned = quanpin::corrected_reading_raw_length(
                request().raw_input, quanpin::split_segments(selected_pinyin), autocorrect_types))
            consumed_letters = *aligned;
        else if (const auto fault_aligned = quanpin::fault_reading_raw_length(
                     request().raw_input, quanpin::split_segments(selected_pinyin)))
            consumed_letters = *fault_aligned;
    }
    consumed_letters = std::min(consumed_letters, raw_input_with_cases.size());
    transition.consumed_raw_input_with_cases = raw_input_with_cases.substr(0, consumed_letters);
    transition.continues_composition =
        !selected_pure_pinyin.empty() && consumed_letters < transition.full_pure_pinyin.size() &&
        consumed_letters < request().raw_input.size();
    if (transition.continues_composition)
    {
        std::string rest_raw_input = request().raw_input.substr(consumed_letters);
        std::string rest_raw_input_with_cases = raw_input_with_cases.substr(consumed_letters);
        remove_consumed_leading_separators(rest_raw_input, rest_raw_input_with_cases);
        engine_.replace_active_raw_input(rest_raw_input, rest_raw_input_with_cases);
        online_requests_.invalidate();
        refresh_prefix_candidates();
        transition.current_segmentation = get_pinyin_segmentation();
        transition.current_segmentation_with_cases = get_pinyin_segmentation_with_cases();
        return transition;
    }
    transition.current_segmentation = current_segmentation;
    transition.current_segmentation_with_cases = current_segmentation_with_cases;
    return transition;
}

InputSession::CloudQueryState InputSession::get_cloud_query_state() const
{
    CloudQueryState state;
    state.committed_pinyin = request().normalized_input;
    state.cache_key = request().raw_input;
    state.should_query = !request().normalized_input.empty();
    if (!state.should_query)
        return state;
    const std::string &segmentation =
        request().normalized_segmentation.empty() ? request().normalized_input : request().normalized_segmentation;
    state.query_text = quanpin::to_google_spelling(segmentation);
    return state;
}

InputSession::CreatingWordProgress InputSession::update_creating_word_progress(
    const std::string &current_pinyin, const std::string &current_word, const std::string &selected_word,
    const SelectionTransition &selection_transition) const
{
    CreatingWordProgress progress;
    const std::string selected_canonical =
        normalize_canonical_pinyin_for_word(selection_transition.selected_canonical_pinyin, selected_word);
    const bool prior_parts_are_storeable = current_word.empty() || !current_pinyin.empty();
    if (prior_parts_are_storeable && !selected_canonical.empty())
        progress.pinyin = append_canonical_pinyin(current_pinyin, selected_canonical);
    progress.word = current_word + selected_word;
    progress.preedit = progress.word + selection_transition.current_segmentation_with_cases;
    progress.completed = !selection_transition.continues_composition;
    progress.can_store = progress.completed && !normalize_canonical_pinyin_for_word(progress.pinyin, progress.word).empty();
    return progress;
}

void InputSession::clear_pending_sequence()
{
    pending_pinyin_sequence_.clear();
    pending_pinyin_sequence_with_cases_.clear();
    has_pending_pinyin_sequence_ = false;
    has_pending_pinyin_sequence_with_cases_ = false;
}

void InputSession::apply_pending_sequence()
{
    caret_.reset();
    const std::string raw_input = has_pending_pinyin_sequence_ ? pending_pinyin_sequence_ : request().raw_input;
    const std::string raw_input_with_cases =
        has_pending_pinyin_sequence_with_cases_ ? pending_pinyin_sequence_with_cases_ : raw_input;
    engine_.replace_quanpin_raw_input(raw_input, raw_input_with_cases);
    clear_pending_sequence();
    online_requests_.invalidate();
    refresh_prefix_candidates();
}
} // namespace metasequoia
