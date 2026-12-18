#pragma once

#include "../core/word_item.h"
#include "quanpin_utils.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace quanpin
{

// 词库跨度查询的一行，供自动纠错的容错词格与切分打分使用。
struct LatticeLexeme
{
    std::string key;
    std::string value;
    std::int64_t weight = 0;
    double penalty = 0.0;
};

using WordLatticeLookup = std::function<std::vector<LatticeLexeme>(const Segments &span)>;

struct LatticePath
{
    std::string sentence;
    std::string key;
    double log_prob = 0;
    std::vector<std::string> words;
};

struct WordLatticeOptions
{
    int beam = 32;
    int nbest = 5;
    int span_limit = 32;
    int max_phrase_syllables = 7;
    double unigram_z = 1e6;
    double phrase_length_bonus = 3.0;
};

// 容错槽位词格的一条边：覆盖槽区间 [start, end)，读音与词条由调用方查好——key 是覆盖
// 区间的完整合法读音（可展开槽已代入具体音节），penalty 是该读音相对字面槽的手误代价。
struct FaultLatticeEdge
{
    size_t start = 0;
    size_t end = 0;
    std::string word;
    std::string key;
    std::int64_t weight = 0;
    double penalty = 0.0;
};

// 按词库权重的启发式打分求出覆盖整个音节的若干最佳路径，供自动纠错的切分裁决使用。
std::vector<LatticePath> decode_word_lattice(const Segments &syllables, const WordLatticeLookup &lookup,
                                             const WordLatticeOptions &options = {});

// 容错槽位词格解码：edges_by_start[pos] 是从槽 pos 出发的全部边。使用词库权重的启发式
// 打分，手误代价已折进边分，用于自动纠错的读音仲裁。
std::vector<LatticePath> decode_fault_lattice(size_t slot_count,
                                              const std::vector<std::vector<FaultLatticeEdge>> &edges_by_start,
                                              const WordLatticeOptions &options = {});

} // namespace quanpin
