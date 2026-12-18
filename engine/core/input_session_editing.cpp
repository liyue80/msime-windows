#include "input_session.h"
#include <algorithm>
#include <cctype>

namespace metasequoia
{
std::string InputSession::editing_text() const { return get_pinyin_sequence_with_cases(); }

std::size_t InputSession::caret_position() const
{
    const auto size = editing_text().size();
    return std::min(caret_.value_or(size), size);
}

namespace
{
std::vector<std::size_t> QuanpinRawBoundaries(const std::string &raw, const std::string &display)
{
    std::vector<std::size_t> boundaries;
    std::vector<std::size_t> raw_letter_offsets;
    raw_letter_offsets.reserve(raw.size());
    for (std::size_t index = 0; index < raw.size(); ++index)
        if (raw[index] != '\'')
            raw_letter_offsets.push_back(index);
    if (raw_letter_offsets.empty())
        return boundaries;
    boundaries.push_back(0);
    std::size_t letters_seen = 0;
    for (const char ch : display)
    {
        if (ch != '\'')
        {
            ++letters_seen;
            continue;
        }
        if (letters_seen < raw_letter_offsets.size())
            boundaries.push_back(raw_letter_offsets[letters_seen]);
    }
    if (letters_seen != raw_letter_offsets.size())
        return {};
    boundaries.push_back(raw.size());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    return boundaries;
}
} // namespace

std::vector<std::size_t> InputSession::segment_raw_boundaries() const
{
    const std::string raw_with_cases = get_pinyin_sequence_with_cases();
    if (raw_with_cases.empty())
        return {};
    return QuanpinRawBoundaries(raw_with_cases, get_pinyin_segmentation_with_cases());
}

KeyResult InputSession::edit_at_caret(Command command)
{
    auto text = editing_text();
    auto caret = caret_position();
    switch (command)
    {
    case Command::MoveLeft: caret = caret > 0 ? caret - 1 : 0; break;
    case Command::MoveRight: caret = std::min(caret + 1, text.size()); break;
    case Command::MoveHome: caret = 0; break;
    case Command::MoveEnd: caret = text.size(); break;
    case Command::Backspace:
        if (caret == 0)
            return {true, std::nullopt, std::nullopt};
        text.erase(--caret, 1);
        return replace_editing_text(std::move(text), caret);
    case Command::DeleteForward:
        if (caret == text.size())
            return {true, std::nullopt, std::nullopt};
        text.erase(caret, 1);
        return replace_editing_text(std::move(text), caret);
    default:
        return {};
    }
    caret_ = caret;
    refresh_prefix_candidates();
    return {true, std::nullopt, std::nullopt};
}

KeyResult InputSession::insert_at_caret(char character)
{
    auto text = editing_text();
    const auto caret = caret_position();
    const bool lower = character >= 'a' && character <= 'z';
    const bool upper = character >= 'A' && character <= 'Z';
    bool accepted = lower || upper;
    // Uppercase initials are literal English material handled by the Server path;
    // the in-process API also keeps accepting them as pinyin input.
    if (character == '\'')
        accepted = caret > 0;
    if (!accepted)
        return {};
    if (character == '\'' && ((caret > 0 && text[caret - 1] == '\'') || text[caret] == '\''))
        return {true, std::nullopt, std::nullopt};
    text.insert(caret, 1, character);
    return replace_editing_text(std::move(text), caret + 1);
}

KeyResult InputSession::replace_editing_text(std::string text, std::size_t caret)
{
    auto normalized = text;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
    set_pinyin_sequence(normalized);
    set_pinyin_sequence_with_cases(text);
    apply_pending_sequence();
    caret_ = caret;
    online_requests_.invalidate();
    discard_abandoned_phrase_progress();
    refresh_prefix_candidates();
    return {true, std::nullopt, std::nullopt};
}
} // namespace metasequoia
