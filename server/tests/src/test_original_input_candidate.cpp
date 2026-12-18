#include "src/ipc/original_input_candidate_policy.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void Check(bool condition, const char *message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

using FanyImeIpc::OriginalInputState;

OriginalInputState QuanpinAtEnd()
{
    OriginalInputState state;
    state.scheme = SchemeType::Quanpin;
    return state;
}

WordItem DictRow(const std::string &pinyin, const std::string &word, std::int64_t weight)
{
    return WordItem(pinyin, word, weight, CandidateSource::Database, pinyin);
}

WordItem OriginalRow(const std::string &input)
{
    WordItem item("", input, 0, CandidateSource::Generated);
    item.original_input = true;
    return item;
}
} // namespace

int main()
{
    const OriginalInputState at_end = QuanpinAtEnd();
    Check(FanyImeIpc::ShouldOfferOriginalInput("RAID", at_end), "uppercase Latin input offers the raw candidate");
    Check(FanyImeIpc::ShouldOfferOriginalInput("New", at_end), "mixed-case Latin input offers the raw candidate");
    Check(!FanyImeIpc::ShouldOfferOriginalInput("raid", at_end), "lowercase pinyin does not offer the raw candidate");
    Check(!FanyImeIpc::ShouldOfferOriginalInput("RAI1", at_end), "digits keep the input out of raw Latin mode");

    OriginalInputState editing = at_end;
    editing.creating_word_active = true;
    Check(!FanyImeIpc::ShouldOfferOriginalInput("RAID", editing), "word creation does not offer the raw candidate");
    OriginalInputState mid_caret = at_end;
    mid_caret.caret_at_end = false;
    Check(!FanyImeIpc::ShouldOfferOriginalInput("RAID", mid_caret), "caret before the end does not offer the raw candidate");

    std::vector<WordItem> items = {DictRow("ra", "让", 50), DictRow("ra", "RAID", 10)};
    items = FanyImeIpc::WithOriginalInputCandidate(std::move(items), "RAID", at_end);
    Check(items.size() == 2, "the raw candidate replaces a duplicate dictionary row");
    Check(items.front().original_input && items.front().word == "RAID" && items.front().pinyin.empty(),
          "the raw candidate is first and carries no pinyin");
    Check(FanyImeIpc::OrdinaryPageSizeBehindOriginalInput(6, true) == 5,
          "the raw row occupies one slot on the first page");
    Check(FanyImeIpc::OrdinaryPageSizeBehindOriginalInput(6, false) == 6,
          "ordinary pages keep their full size");
    Check(FanyImeIpc::BehindOriginalRowOffset(items) == 1, "the ordinary rows start behind the raw row");
    Check(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 1), "the first ordinary row counts as first behind the raw row");
    Check(!FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 2), "only one row counts behind the raw row");
    Check(!FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 1, 0), "later pages never count as first");

    const auto taken = FanyImeIpc::TakeOutOriginalInputCandidate(items);
    Check(taken.has_value() && taken->word == "RAID", "taking the raw row returns its text");
    Check(items.size() == 1 && items.front().word == "让", "ordinary rows survive taking the raw row");
    Check(!FanyImeIpc::TakeOutOriginalInputCandidate(items).has_value(), "taking is a no-op without a raw row");

    std::vector<WordItem> duplicate = {OriginalRow("RAID"), DictRow("ra", "RAID", 20), DictRow("ra", "让", 10)};
    FanyImeIpc::PlaceOriginalInputFirst(duplicate, "RAID");
    Check(duplicate.size() == 2 && duplicate.front().original_input && duplicate[1].word == "让",
          "placing the raw row removes duplicate text even when it was already first");

    if (failures != 0)
        return 1;
    std::puts("Original input candidate tests passed");
    return 0;
}
