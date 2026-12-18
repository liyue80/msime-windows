#include "../input_state_shortcuts.h"
#include "../ipc_negotiation.h"
#include "../windows_ipc.h"

#include <cstdio>
#include <cstdint>
#include <string_view>

namespace
{
int failures = 0;

void check(bool condition, const char *message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

void test_capabilities()
{
    using namespace FanyImeProtocol;
    const auto all = Capabilities | CharacterSetShortcut | CompositionRestore | CaretStateIndicator |
                     InputStateShortcuts | ServerCompositionCancel | FocusFieldAttestation | VoiceInsertReceipt;
    const auto hello = Hello(7, 11, all);
    const auto accepted = Negotiate(hello, all);
    check(accepted.accepted && !accepted.legacy, "retained capabilities negotiate");
    check(accepted.capabilities == all, "retained capability set is preserved");

    check(FanyImeProtocol::Capabilities == (RequestIds | FocusEpochs | FramedVoice),
          "default capability advertisement is minimal");
    check(FanyImeReplyType::MaxKnown == FanyImeReplyType::CompositionRestored,
          "reply opcode range ends at composition restore");
    check(FanyImeWorkerReplyType::MaxKnown == FanyImeWorkerReplyType::InsertVoiceText,
          "worker opcode range ends at voice insert");
}

void test_input_state_shortcuts()
{
    using namespace FanyImeInputStateShortcuts;
    check(Definitions.size() == 2, "only width and punctuation actions remain");
    check(Definitions[0].action == Action::FullWidth && Definitions[1].action == Action::Punctuation,
          "retained input state actions are width and punctuation");
    const Snapshot snapshot = Resolve(Defaults());
    check(snapshot.Match(' ', FanyImeKeyChord::Control | FanyImeKeyChord::Shift) == Action::FullWidth,
          "full-width default chord resolves");
    check(snapshot.Match(FanyImeKeyChord::KeyCode("Period"), FanyImeKeyChord::Control) == Action::Punctuation,
          "punctuation default chord resolves");
}

void test_pipe_types()
{
    check(FanyImePipeEventType::InputStateAction == 17, "input state action opcode is stable");
    check(FanyImeReplyType::UiLessComposition == 11, "UI-less composition reply is stable");
    check(FanyImeWorkerReplyType::SwitchToEn == FanyImeWorkerReplyType::SwitchToEnglish,
          "switch aliases remain compatible");
}
} // namespace

int main()
{
    test_capabilities();
    test_input_state_shortcuts();
    test_pipe_types();
    if (failures != 0)
        return 1;
    std::puts("Retained contract checks passed");
    return 0;
}
