#pragma once

#include "engine/core/word_item.h"
#include "ipc/candidate_text_policy.h"
#include "ordinary_slot_placement_policy.h"
#include "original_input_candidate_policy.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
constexpr bool ShouldEnterCreatingWord(CandidateSource, bool continues_composition) noexcept
{
    return continues_composition;
}

} // namespace FanyImeIpc
