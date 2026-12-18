#include "input_session.h"
#include "data_path.h"
#include "../contracts/assets/assets.h"
#include "../user_dictionary/user_dictionary_journal.h"
#include "../quanpin/quanpin_utils.h"
#include <algorithm>

namespace metasequoia
{
void InputSession::enable_fixed_positions()
{
    fixed_positions_enabled_ = true;
    recompute_candidates();
}

std::string InputSession::position_context() const
{
    std::string context = get_quanpin();
    if (context.empty())
        context = get_pinyin_segmentation();
    if (engine_.get_request().raw_input.size() == 1)
        return context;
    auto plain = context;
    plain.erase(std::remove(plain.begin(), plain.end(), '\''), plain.end());
    const bool correction_aliases = quanpin::correction_aliases_enabled(quanpin_autocorrect_types_);
    const auto cuts = quanpin::cut_pinyin_by_mode(plain, "correction", correction_aliases);
    return cuts.empty() ? context : quanpin::join_segments(cuts.front());
}

void InputSession::apply_candidate_positions(std::vector<WordItem> &items)
{
    if (!fixed_positions_enabled_ || items.empty())
        return;
    const auto journal = path_to_utf8(paths_.user(assets::user_journal));
    user_dictionary::apply_fixed_positions(
        journal, position_context(), items, engine_.get_request().raw_input.size() == 1,
        [this](const std::string &key, const std::string &word) {
            return engine_.find_candidate(SchemeType::Quanpin, key, word);
        });
}

KeyResult InputSession::set_candidate_position(std::size_t index, int position)
{
    if (position < 0 || position > 5 || index >= candidates().size())
        return {};
    const auto selected = candidates()[index];
    if (selected.source != CandidateSource::Database && selected.source != CandidateSource::UserDatabase)
        return {};
    const auto context = position_context();
    const auto key = selected.canonical_pinyin.empty() ? selected.pinyin : selected.canonical_pinyin;
    if (context.empty() || key.empty())
        return {};
    const auto journal = path_to_utf8(paths_.user(assets::user_journal));
    const bool ok = position == 0 ? user_dictionary::clear_fixed_position(journal, context, key, selected.word)
                                  : user_dictionary::set_fixed_position(journal, context, key, selected.word, position);
    if (!ok)
        return {true, std::nullopt, "Unable to persist candidate position."};
    reset_cache();
    recompute_candidates();
    return {true, std::nullopt, std::nullopt};
}

KeyResult InputSession::remove_candidate(std::size_t index)
{
    if (index >= candidates().size())
        return {};
    const auto selected = candidates()[index];
    if ((selected.source != CandidateSource::Database && selected.source != CandidateSource::UserDatabase) ||
        selected.word.size() <= 1)
        return {};
    const auto &key = selected.canonical_pinyin;
    if (key.empty())
        return {};
    if (!user_dictionary::delete_dictionary_candidate(path_to_utf8(paths_.dictionary(assets::main_dictionary)),
                                                       path_to_utf8(paths_.user(assets::user_journal)),
                                                       user_dictionary::DictionaryKind::Pinyin, key, selected.word))
        return {true, std::nullopt, "Unable to persist candidate removal."};
    reset_cache();
    recompute_candidates();
    return {true, std::nullopt, std::nullopt};
}
} // namespace metasequoia
