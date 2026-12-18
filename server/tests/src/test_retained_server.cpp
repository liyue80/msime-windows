#include "engine/contracts/input_state_shortcuts.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/input_key_policy.h"
#include "statistics/stats_candidate_capture.h"
#include "window/caret_state_indicator_policy.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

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

std::string ReadFile(const char *path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}
} // namespace

int main()
{
    using namespace FanyImeIpc;
    Check(ShouldConvertCandidateTextToTraditional(true), "traditional mode converts candidate text");
    Check(!ShouldConvertCandidateTextToTraditional(false), "simplified mode leaves candidate text alone");
    Check(IsCaretPrefixEmpty(0, 4), "an empty caret prefix is detected");
    Check(!IsCaretPrefixEmpty(4, 4), "a full prefix is not empty");
    Check(IsPinyinCommitKey(0x0D, kModifierShift), "Shift+Enter commits pinyin");
    Check(!IsPinyinCommitKey(0x0D, 0), "plain Enter stays ordinary input");
    Check(IsSegmentBackspaceKey(0x08, kModifierControl), "Ctrl+Backspace deletes one segment");
    Check(IsSegmentCaretKey(0x27, kModifierControl), "Ctrl+Right moves by segment");
    Check(ShouldEscapeKeepSelectedWord(true, 3), "Esc keeps the selected word while raw input remains");
    Check(!ShouldEscapeKeepSelectedWord(true, 0), "Esc cancels with nothing left to clear");
    Check(ShouldResegmentCompositionByCaret(true, false), "caret resegmentation needs composition restore");
    Check(!ShouldResegmentCompositionByCaret(false, false), "caret resegmentation is skipped without restore");
    Check(ShouldSendCompositionReply(true, false), "letters send a composition reply");
    Check(ShouldSendCompositionReply(false, true), "manual separators send a composition reply");
    Check(ShouldArrowMoveCandidateSelection(0x27, true, 0, 4), "right arrow moves candidate selection at the end");
    Check(!ShouldArrowMoveCandidateSelection(0x27, false, 0, 4), "right arrow moves the caret inside the composition");

    Check(FanyImeUi::InputModeGlyph(true) == L'中', "Chinese mode badge glyph");
    Check(FanyImeUi::InputModeGlyph(false) == L'英', "English mode badge glyph");
    Check(FanyImeUi::EffectiveInputModeGlyph(true, true) == L'英', "Caps Lock overrides the mode glyph");
    Check(FanyImeUi::InputModeBadge(true, false).text == L"中", "input mode badge uses the mode glyph");

    Check(FanyImeInputStateShortcuts::Definitions.size() == 2, "only retained input-state shortcuts remain");
    Check(FanyImeInputStateShortcuts::Definitions[0].action == FanyImeInputStateShortcuts::Action::FullWidth,
          "full-width is the first input-state shortcut");
    Check(FanyImeInputStateShortcuts::Definitions[1].action == FanyImeInputStateShortcuts::Action::Punctuation,
          "punctuation is the second input-state shortcut");
    const auto defaults = FanyImeInputStateShortcuts::Defaults();
    Check(defaults[0] == "Ctrl+Shift+Space" && defaults[1] == "Ctrl+Period", "input-state defaults are retained");

    WordItem database("pin", "拼", 100, CandidateSource::Database);
    WordItem fallback("", "拼", 0, CandidateSource::Fallback);
    WordItem raw("", "RAID", 0, CandidateSource::Generated);
    raw.original_input = true;
    Check(MsimeStats::CountsTowardFirstWordSelection(database), "dictionary rows count toward first-word statistics");
    Check(!MsimeStats::CountsTowardFirstWordSelection(fallback), "synthetic fallback rows do not count");
    Check(!MsimeStats::CountsTowardFirstWordSelection(raw), "raw-input rows do not count");

    const std::string config = ReadFile(MSIME_DEFAULT_CONFIG_PATH);
    Check(!config.empty(), "the shipped default config is readable");
    for (const char *forbidden : {"[utility]", "[helpcode]", "[translation]", "[language_bar]", "[soft_keyboard]",
                                  "shuangpin", "wubi", "japanese", "quick_phrase", "clipboard_history"})
    {
        if (config.find(forbidden) != std::string::npos)
        {
            std::fprintf(stderr, "FAIL: default config still contains %s\n", forbidden);
            ++failures;
        }
    }
    Check(config.find("theme_mode = \"system\"") != std::string::npos, "default theme mode is present");
    Check(config.find("[input]") != std::string::npos, "default input section is present");
    Check(config.find("[association]") != std::string::npos, "default association section is present");

    if (failures != 0)
        return 1;
    std::puts("Retained server policy tests passed");
    return 0;
}
