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
// Cloud candidates already represent a complete result for the current
// query.  They must not turn a shorter cloud query into word-creation mode.
constexpr bool ShouldEnterCreatingWord(CandidateSource source, bool continues_composition) noexcept
{
    return continues_composition && source != CandidateSource::CloudSuggestion;
}

// 整句落库的长度上限，对标词库里短语自身的上限
// （quanpin::WordLatticeOptions::max_phrase_syllables）。再长的整句只是这一次输入
// 的产物，落库除了撑大用户词库没有别的作用。
constexpr size_t kMaxLearnedSentenceSyllables = 7;

inline size_t CountCanonicalSyllables(const std::string &canonical_pinyin) noexcept
{
    if (canonical_pinyin.empty())
    {
        return 0;
    }
    return 1 + static_cast<size_t>(std::count(canonical_pinyin.begin(), canonical_pinyin.end(), '\''));
}

// 猜出来的整句来源：词格 Generated、Google 解码器 Fallback，神经整句
// NeuralDesktop / NeuralKeyboard，以及 octagram 语法模型重排的 Collocation。
// 它们都不是词库里已有的行，落库/学习判定同类处理。
constexpr bool IsGuessedSentenceSource(CandidateSource source) noexcept
{
    return source == CandidateSource::Generated || source == CandidateSource::Fallback ||
           source == CandidateSource::NeuralDesktop || source == CandidateSource::NeuralKeyboard ||
           source == CandidateSource::Collocation;
}

// 整句候选独立上屏——不接在造词前缀后面、自己就是整条输入——时是否该落库。该落：整句是
// 猜出来的，词库里没有它那一行，调频改的是已有的行，改不到它。不落库的话用户选多少次，
// 下次它仍然要靠猜，也仍然排在词库里那条同音短语后面。
inline bool ShouldStoreStandaloneSentence(CandidateSource source,
                                          const std::string &candidate_canonical_pinyin) noexcept
{
    if (!IsGuessedSentenceSource(source))
    {
        return false;
    }
    const size_t syllables = CountCanonicalSyllables(candidate_canonical_pinyin);
    return syllables > 0 && syllables <= kMaxLearnedSentenceSyllables;
}

// Special candidates commit through an early return in ProcessSelectionKey,
// before the creating-word completion block that normally persists a composed
// phrase.  A lattice whole-sentence candidate therefore has to be stored at
// that early return instead, in both shapes it can take:
//   - 它接在造词前缀后面、结束一段造词时，前后两段都要有 canonical quanpin，否则
//     拼不出完整读音。这一支的长度由用户一段段选出来，维持原样不设上限；
//   - 它自己就是整条输入时，按 ShouldStoreStandaloneSentence 判定。
inline bool ShouldStoreEarlyReturnPhrase(CandidateSource source, bool creating_word_active,
                                         const std::string &prefix_canonical_pinyin,
                                         const std::string &candidate_canonical_pinyin) noexcept
{
    // 与词格 Generated 同一支：神经整句与语法模型重排句同样带 canonical quanpin，可以结束
    // 一段造词或独立上屏。Google Fallback 沿用旧语义仍不走这条造词落库路径。
    const bool early_return_source = source == CandidateSource::Generated || source == CandidateSource::NeuralDesktop ||
                                     source == CandidateSource::NeuralKeyboard ||
                                     source == CandidateSource::Collocation;
    if (!early_return_source || candidate_canonical_pinyin.empty())
    {
        return false;
    }
    if (!creating_word_active)
    {
        return ShouldStoreStandaloneSentence(source, candidate_canonical_pinyin);
    }
    return !prefix_canonical_pinyin.empty();
}

/** 提前返回分支要落库的一条词：pinyin 是 canonical 全拼，word 是简体底词。 */
struct EarlyReturnPhrase
{
    std::string pinyin;
    std::string word;
};

/**
 * 提前返回分支落库的词（何时落库见 ShouldStoreEarlyReturnPhrase）：读音是造词前缀与候选两段 canonical
 * 全拼的拼接，前缀为空时只取候选的；词是两段的简体底词拼接。屏幕上显示的繁体写法不进用户词库。
 */
inline EarlyReturnPhrase EarlyReturnPhraseToStore(const std::string &prefix_canonical_pinyin, const ChosenText &prefix,
                                                  const std::string &candidate_canonical_pinyin,
                                                  const ChosenText &candidate)
{
    // 前缀为空时不能带上那个分隔符，'na'yi'tiao 这种前导撇号会让整条读音作废。
    std::string pinyin = prefix_canonical_pinyin.empty() ? candidate_canonical_pinyin
                                                         : prefix_canonical_pinyin + "'" + candidate_canonical_pinyin;
    return {std::move(pinyin), prefix.word + candidate.word};
}

// 异步候选的槽位按普通候选数，快捷短语不占槽位，同一底词的繁体写法（variant_rank > 0 的项）
// 也不另占槽位：越过 count 个普通候选后，先越过最后那个候选剩下的写法，再越过紧跟着的整组
// 快捷短语，所以同一位置上快捷短语排在异步候选前面，写法组与快捷短语组都不会被拆开。
} // namespace FanyImeIpc
