#include "input_session.h"

#include "../quanpin/quanpin_query.h"
#include "../quanpin/quanpin_utils.h"
#include "../user_dictionary/user_dictionary_journal.h"
#include "data_path.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string>
#include <utility>

namespace metasequoia
{
namespace
{
const char *frequency_mode_name(FrequencyAdjustmentMode mode)
{
    switch (mode)
    {
    case FrequencyAdjustmentMode::Disabled: return "disabled";
    case FrequencyAdjustmentMode::Pin: return "pin";
    case FrequencyAdjustmentMode::Halve: return "halve";
    case FrequencyAdjustmentMode::Linear: return "linear";
    case FrequencyAdjustmentMode::Promote: return "promote";
    }
    return nullptr;
}

std::string online_identity(const QueryRequest &request)
{
    const std::string &input = request.raw_input_with_cases.empty() ? request.raw_input : request.raw_input_with_cases;
    return "0:" + input;
}

std::string first_or_last_han(const std::string &text, bool first)
{
    auto is_continuation = [](unsigned char c) { return (c & 0xC0) != 0x80; };
    std::size_t start = std::string::npos;
    if (first)
    {
        for (std::size_t i = 0; i < text.size(); ++i)
            if (is_continuation(static_cast<unsigned char>(text[i])) && (static_cast<unsigned char>(text[i]) >= 0xE0))
            {
                start = i;
                break;
            }
    }
    else
    {
        for (std::size_t i = text.size(); i > 0; --i)
            if (is_continuation(static_cast<unsigned char>(text[i - 1])) && (static_cast<unsigned char>(text[i - 1]) >= 0xE0))
            {
                start = i - 1;
                break;
            }
    }
    if (start == std::string::npos)
        return {};
    std::size_t end = start + 1;
    while (end < text.size() && !is_continuation(static_cast<unsigned char>(text[end])))
        ++end;
    return text.substr(start, end - start);
}
} // namespace

InputSession::InputSession(SchemeType scheme_type, unsigned quanpin_autocorrect_types, bool chinese_punctuation_enabled,
                           bool candidate_learning_enabled, RuntimePaths paths)
    : paths_(std::move(paths)), engine_(scheme_type, paths_), quanpin_autocorrect_types_(quanpin_autocorrect_types),
      chinese_punctuation_enabled_(chinese_punctuation_enabled),
      candidate_learning_enabled_(candidate_learning_enabled)
{
    engine_.set_quanpin_autocorrect_types(quanpin_autocorrect_types_);
}

KeyResult InputSession::handle_character(char character)
{
    if (caret_position() < editing_text().size())
        return insert_at_caret(character);
    if (!((character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '\''))
        return {};
    const ImeCharacter wch = static_cast<unsigned char>(character);
    const ImeKeyCode vk = character == '\'' ? ImeKey::Apostrophe
                                            : static_cast<ImeKeyCode>(std::toupper(static_cast<unsigned char>(character)));
    engine_.handle_key(vk, 0, wch);
    discard_abandoned_phrase_progress();
    online_requests_.invalidate();
    return {true, std::nullopt, std::nullopt};
}

KeyResult InputSession::handle_candidate_key(char character)
{
    if (!has_composition() || character < '1' || character > '9')
        return {};
    return select_candidate(static_cast<std::size_t>(character - '1'));
}

KeyResult InputSession::handle_punctuation(char character)
{
    if (!chinese_punctuation_enabled_)
        return {};
    const auto punctuation = punctuation_.translate(character);
    if (!punctuation)
        return {};
    KeyResult result = finish_composition();
    result.handled = true;
    std::string text = result.commit.value_or("");
    text += punctuation;
    result.commit = std::move(text);
    return result;
}

KeyResult InputSession::handle_command(Command command)
{
    if (!has_composition())
        return {};
    switch (command)
    {
    case Command::MoveLeft:
    case Command::MoveRight:
    case Command::MoveHome:
    case Command::MoveEnd:
    case Command::DeleteForward:
        return edit_at_caret(command);
    case Command::Backspace:
        if (caret_position() < editing_text().size())
            return edit_at_caret(command);
        caret_.reset();
        engine_.handle_key(ImeKey::Backspace);
        discard_abandoned_phrase_progress();
        online_requests_.invalidate();
        return {true, std::nullopt, std::nullopt};
    case Command::CommitCandidate:
        return commit(0);
    case Command::CommitRaw: {
        std::string raw = preedit();
        reset_composition();
        return {true, std::move(raw), std::nullopt};
    }
    case Command::Cancel:
        reset_composition();
        return {true, std::nullopt, std::nullopt};
    }
    return {};
}

KeyResult InputSession::select_candidate(std::size_t index)
{
    if (!has_composition() || index >= candidates().size())
        return {};
    return commit(index);
}

KeyResult InputSession::finish_composition(std::size_t first_index)
{
    KeyResult result;
    while (has_composition())
    {
        auto part = commit(first_index);
        first_index = 0;
        result.handled = true;
        if (part.commit)
        {
            if (!result.commit)
                result.commit = std::string{};
            *result.commit += *part.commit;
        }
        if (part.diagnostic)
            result.diagnostic = std::move(part.diagnostic);
    }
    return result;
}

KeyResult InputSession::select_candidate(const std::string &candidate)
{
    const auto found = std::find_if(candidates().begin(), candidates().end(),
                                    [&](const WordItem &item) { return item.word == candidate; });
    if (found == candidates().end())
        return {};
    return commit(static_cast<std::size_t>(std::distance(candidates().begin(), found)));
}

KeyResult InputSession::select_candidate_edge(std::size_t index, CandidateEdge edge)
{
    if (index >= candidates().size())
        return {};
    std::string character = first_or_last_han(candidates()[index].word, edge == CandidateEdge::FirstHan);
    if (character.empty())
        return {};
    reset_composition();
    return {true, std::move(character), std::nullopt};
}

bool InputSession::set_frequency_adjustment(FrequencyAdjustmentOptions options)
{
    if (frequency_mode_name(options.mode) == nullptr || options.trigger_count < 1 || options.trigger_count > 10 ||
        options.linear_step < 1 || options.linear_step > 10)
        return false;
    frequency_adjustment_ = options;
    frequency_adjustment_configured_ = true;
    return true;
}

const FrequencyAdjustmentOptions &InputSession::frequency_adjustment() const { return frequency_adjustment_; }

std::optional<OnlineQuery> InputSession::online_query() const
{
    if (!has_composition())
        return std::nullopt;
    const QueryRequest &request = engine_.get_request();
    OnlineQuery query;
    query.scheme = request.scheme;
    online_requests_.stamp(query);
    query.identity = online_identity(request);
    const auto state = get_cloud_query_state();
    if (!state.should_query)
        return std::nullopt;
    query.query_text = state.query_text;
    query.cache_key = state.cache_key;
    if (query.query_text.empty())
        return std::nullopt;
    query.pinyin_segments = quanpin::split_segments(
        request.normalized_segmentation.empty() ? query.query_text : request.normalized_segmentation);
    query.cloud_eligible = true;
    query.ai_eligible =
        !query.pinyin_segments.empty() &&
        std::all_of(query.pinyin_segments.begin(), query.pinyin_segments.end(),
                    [](const std::string &segment) { return quanpin::is_complete_pinyin_input(segment); });
    return query;
}

bool InputSession::apply_online_candidate(const OnlineQuery &query, std::string candidate, CandidateSource source)
{
    if (candidate.empty() || (source != CandidateSource::CloudSuggestion && source != CandidateSource::AiSuggestion))
        return false;
    const auto current = online_query();
    if (!current.has_value() || !online_requests_.matches(*current, query) ||
        (source == CandidateSource::CloudSuggestion && !current->cloud_eligible) ||
        (source == CandidateSource::AiSuggestion && !current->ai_eligible) ||
        std::any_of(candidates().begin(), candidates().end(), [&](const WordItem &item) { return item.word == candidate; }))
        return false;
    if (engine_.apply_dynamic_candidate(candidate, source) != 0)
        return false;
    return std::any_of(candidates().begin(), candidates().end(),
                       [&](const WordItem &item) { return item.word == candidate && item.source == source; });
}

void InputSession::switch_scheme(SchemeType scheme_type)
{
    reset_composition();
    engine_.switch_scheme(scheme_type);
}

SchemeType InputSession::scheme() const { return engine_.current_scheme_type(); }
SchemeType InputSession::scheme_type() const { return engine_.current_scheme_type(); }
unsigned InputSession::quanpin_autocorrect_types() const { return quanpin_autocorrect_types_; }
bool InputSession::chinese_punctuation_enabled() const { return chinese_punctuation_enabled_; }
bool InputSession::candidate_learning_enabled() const { return candidate_learning_enabled_; }
bool InputSession::has_composition() const { return !preedit().empty(); }
const std::string &InputSession::preedit() const { return engine_.get_preedit(); }
const std::string &InputSession::raw_segmentation() const { return engine_.get_request().raw_segmentation; }
const std::string &InputSession::normalized_segmentation() const { return engine_.get_request().normalized_segmentation; }
const std::vector<WordItem> &InputSession::candidates() const { return engine_.get_candidates(); }

KeyResult InputSession::commit(std::size_t index)
{
    caret_.reset();
    std::optional<std::string> text;
    std::optional<WordItem> selected;
    if (index < candidates().size())
    {
        selected = candidates()[index];
        text = selected->word;
    }
    else
    {
        text = preedit();
    }
    std::optional<std::string> diagnostic = learn_candidate(index);
    if (selected && (selected->source == CandidateSource::Database || selected->source == CandidateSource::UserDatabase))
    {
        const auto transition =
            advance_composition_after_selection(selected->pinyin, selected->word, selected->canonical_pinyin);
        auto progress = update_creating_word_progress(immediate_phrase_progress_.pinyin,
                                                      immediate_phrase_progress_.word, selected->word, transition);
        if (transition.continues_composition)
        {
            immediate_phrase_progress_ = std::move(progress);
            discard_abandoned_phrase_progress();
            return {true, std::move(text), std::move(diagnostic)};
        }
        if (!immediate_phrase_progress_.word.empty() && progress.can_store && candidate_learning_enabled_ &&
            store_user_phrase_from_canonical_pinyin(progress.pinyin, progress.word, true) != 0)
            diagnostic = "Unable to persist the composed phrase.";
    }
    reset_composition();
    return {true, std::move(text), std::move(diagnostic)};
}

void InputSession::set_caret(std::optional<std::size_t> caret)
{
    if (caret.has_value())
        *caret = std::min(*caret, editing_text().size());
    caret_ = caret;
}

std::size_t InputSession::quantized_prefix_end() const
{
    const std::string &raw = get_pinyin_sequence_with_cases();
    if (!caret_.has_value())
        return raw.size();
    const std::vector<std::size_t> boundaries = segment_raw_boundaries();
    if (boundaries.empty())
        return raw.size();
    const auto next = std::upper_bound(boundaries.begin(), boundaries.end(), caret_position());
    const std::size_t floored = *std::prev(next);
    if (floored == 0 && caret_position() > 0)
        return next != boundaries.end() ? *next : raw.size();
    return floored;
}

std::size_t InputSession::prefix_end() const { return quantized_prefix_end(); }

std::string InputSession::pending_suffix() const
{
    const std::string &raw = get_pinyin_sequence_with_cases();
    const std::size_t end = quantized_prefix_end();
    return end < raw.size() ? raw.substr(end) : std::string{};
}

void InputSession::refresh_prefix_candidates()
{
    prefix_candidates_active_ = false;
    if (!caret_.has_value())
    {
        prefix_candidates_.clear();
        prefix_query_input_.clear();
        return;
    }
    const std::string &raw_with_cases = get_pinyin_sequence_with_cases();
    const std::size_t end = quantized_prefix_end();
    if (end >= raw_with_cases.size())
    {
        prefix_candidates_.clear();
        prefix_query_input_.clear();
        return;
    }
    std::string prefix;
    prefix.reserve(end);
    std::transform(raw_with_cases.begin(), raw_with_cases.begin() + static_cast<std::ptrdiff_t>(end),
                   std::back_inserter(prefix),
                   [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    if (prefix_query_input_ != prefix)
    {
        prefix_candidates_ = engine_.query_raw_candidates(prefix, raw_with_cases.substr(0, end));
        prefix_query_input_ = prefix;
    }
    prefix_candidates_active_ = true;
}

void InputSession::reset_composition()
{
    caret_.reset();
    prefix_candidates_.clear();
    prefix_query_input_.clear();
    prefix_candidates_active_ = false;
    immediate_phrase_progress_ = {};
    clear_pending_sequence();
    online_requests_.invalidate();
    engine_.reset();
}

void InputSession::discard_abandoned_phrase_progress()
{
    if (!has_composition())
        immediate_phrase_progress_ = {};
}

std::optional<std::string> InputSession::learn_candidate(std::size_t index)
{
    if (!candidate_learning_enabled_ || index >= candidates().size())
        return std::nullopt;
    const WordItem selected = candidates()[index];
    if (selected.latin_word)
        return std::nullopt;
    if ((selected.source == CandidateSource::Database || selected.source == CandidateSource::UserDatabase))
    {
        const std::string &canonical = selected.canonical_pinyin.empty() ? selected.pinyin : selected.canonical_pinyin;
        if (user_dictionary::confirm_temporary_pinyin_word(path_to_utf8(paths_.dictionary(assets::main_dictionary)),
                                                           path_to_utf8(paths_.user(assets::user_journal)), canonical,
                                                           selected.word))
        {
            reset_cache();
            return std::nullopt;
        }
    }
    if (selected.prefix_completion)
    {
        if (frequency_adjustment_configured_ && frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled)
            return std::nullopt;
        (void)engine_.update_weight_by_pinyin_and_word(SchemeType::Quanpin, selected.canonical_pinyin, selected.word);
        return std::nullopt;
    }
    if (selected.source == CandidateSource::Generated || selected.source == CandidateSource::Fallback ||
        selected.source == CandidateSource::NeuralDesktop || selected.source == CandidateSource::NeuralKeyboard ||
        selected.source == CandidateSource::Collocation)
        return learn_sentence_candidate(selected);
    if (!frequency_adjustment_configured_)
    {
        if (selected.source == CandidateSource::Database || selected.source == CandidateSource::UserDatabase)
        {
            const std::string &pinyin = selected.canonical_pinyin.empty() ? selected.pinyin : selected.canonical_pinyin;
            (void)engine_.update_weight_by_pinyin_and_word(SchemeType::Quanpin, pinyin, selected.word);
        }
        return std::nullopt;
    }
    if (frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled || index == 0 ||
        (selected.source != CandidateSource::Database && selected.source != CandidateSource::UserDatabase))
        return std::nullopt;
    return adjust_candidate_frequency(index, frequency_adjustment_, false);
}

KeyResult InputSession::pin_candidate(std::size_t index)
{
    if (index >= candidates().size())
        return {};
    const auto &selected = candidates()[index];
    if (selected.latin_word || selected.prefix_completion ||
        (selected.source != CandidateSource::Database && selected.source != CandidateSource::UserDatabase))
        return {};
    auto diagnostic = adjust_candidate_frequency(index, {FrequencyAdjustmentMode::Pin, 1, 1}, true);
    if (diagnostic)
        return {true, std::nullopt, std::move(diagnostic)};
    reset_cache();
    recompute_candidates();
    return {true, std::nullopt, std::nullopt};
}

std::optional<std::string> InputSession::adjust_candidate_frequency(std::size_t index,
                                                                    FrequencyAdjustmentOptions options, bool force_top)
{
    if (index >= candidates().size())
        return std::nullopt;
    return adjust_pinyin_candidate_frequency(candidates()[index], candidates(), options, force_top);
}

std::optional<std::string> InputSession::adjust_pinyin_candidate_frequency(const WordItem &selected,
                                                                           const std::vector<WordItem> &ranked,
                                                                           FrequencyAdjustmentOptions options,
                                                                           bool force_top)
{
    std::string context_key = engine_.get_request().normalized_segmentation;
    if (context_key.empty())
        context_key = engine_.get_request().segmentation;
    const std::string entry_key = selected.canonical_pinyin.empty() ? context_key : selected.canonical_pinyin;
    bool ranking_changed = false;
    const bool adjusted = user_dictionary::adjust_candidate_ranking(
        path_to_utf8(paths_.dictionary(assets::main_dictionary)), path_to_utf8(paths_.user(assets::user_journal)),
        context_key, ranked, entry_key, selected.word, frequency_mode_name(options.mode), options.linear_step,
        options.trigger_count, force_top, &ranking_changed, user_dictionary::DictionaryKind::Pinyin);
    if (!adjusted)
        return std::string("Unable to persist candidate frequency adjustment.");
    if (ranking_changed)
        engine_.reset_cache();
    return std::nullopt;
}

void InputSession::set_quanpin_autocorrect_types(unsigned autocorrect_types)
{
    if (quanpin_autocorrect_types_ == autocorrect_types)
        return;
    quanpin_autocorrect_types_ = autocorrect_types;
    engine_.set_quanpin_autocorrect_types(autocorrect_types);
}
} // namespace metasequoia
