#include "word_lattice.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace quanpin
{
namespace
{
constexpr double kNegInf = -std::numeric_limits<double>::infinity();

std::string join_span(const Segments &span)
{
    std::string key;
    for (size_t i = 0; i < span.size(); ++i)
    {
        if (i)
            key.push_back('\'');
        key += span[i];
    }
    return key;
}

double heuristic_log_prob(std::int64_t weight, size_t syllables, const WordLatticeOptions &options)
{
    const double w = weight > 0 ? static_cast<double>(weight) : 1.0;
    const double z = options.unigram_z > 1.0 ? options.unigram_z : 1e6;
    const double lp = std::log(w);
    if (syllables <= 1)
        return lp - std::log(z);
    return lp + options.phrase_length_bonus * static_cast<double>(syllables);
}

struct LatticeEdge
{
    size_t end = 0;
    std::string word;
    std::string key;
    double base_score = 0;
};

struct Hyp
{
    double score = kNegInf;
    int prev_pos = -1;
    int prev_idx = -1;
    std::string word;
    std::string key;
};

void keep_beam(std::vector<Hyp> &column, int beam)
{
    if (beam <= 0 || static_cast<int>(column.size()) <= beam)
        return;
    std::partial_sort(column.begin(), column.begin() + beam, column.end(),
                      [](const Hyp &a, const Hyp &b) { return a.score > b.score; });
    column.resize(static_cast<size_t>(beam));
}

std::vector<LatticePath> collect_paths(const std::vector<std::vector<Hyp>> &columns, size_t end_pos, int nbest)
{
    const auto &final_col = columns[end_pos];
    if (final_col.empty() || nbest <= 0)
        return {};
    int take = (std::min)(nbest, static_cast<int>(final_col.size()));
    std::vector<LatticePath> paths;
    paths.reserve(static_cast<size_t>(take));
    std::unordered_set<std::string> seen;
    for (int i = 0; i < static_cast<int>(final_col.size()) && static_cast<int>(paths.size()) < take; ++i)
    {
        LatticePath path;
        path.log_prob = final_col[static_cast<size_t>(i)].score;
        int pos = static_cast<int>(end_pos);
        int idx = i;
        std::vector<std::string> words;
        std::vector<std::string> keys;
        while (pos > 0 && idx >= 0)
        {
            const Hyp &h = columns[static_cast<size_t>(pos)][static_cast<size_t>(idx)];
            words.push_back(h.word);
            keys.push_back(h.key);
            pos = h.prev_pos;
            idx = h.prev_idx;
        }
        std::reverse(words.begin(), words.end());
        std::reverse(keys.begin(), keys.end());
        for (const auto &word : words)
            path.sentence += word;
        for (size_t k = 0; k < keys.size(); ++k)
        {
            if (k)
                path.key.push_back('\'');
            path.key += keys[k];
        }
        path.words = std::move(words);
        if (path.sentence.empty() || !seen.insert(path.sentence).second)
            continue;
        paths.push_back(std::move(path));
    }
    return paths;
}
} // namespace

std::vector<LatticePath> decode_word_lattice(const Segments &syllables, const WordLatticeLookup &lookup,
                                             const WordLatticeOptions &options)
{
    if (syllables.empty() || !lookup)
        return {};
    const size_t n = syllables.size();
    std::vector<std::vector<LatticeEdge>> graph(n);
    const size_t max_len = static_cast<size_t>((std::max)(1, options.max_phrase_syllables));
    std::unordered_map<std::string, std::vector<LatticeLexeme>> span_cache;
    for (size_t start = 0; start < n; ++start)
    {
        const size_t max_end = (std::min)(n, start + max_len);
        for (size_t end = start + 1; end <= max_end; ++end)
        {
            Segments span(syllables.begin() + static_cast<std::ptrdiff_t>(start),
                          syllables.begin() + static_cast<std::ptrdiff_t>(end));
            const std::string span_key = join_span(span);
            auto cached = span_cache.find(span_key);
            if (cached == span_cache.end())
                cached = span_cache.emplace(span_key, lookup(span)).first;
            const auto &rows = cached->second;
            const size_t take = (std::min)(rows.size(), static_cast<size_t>((std::max)(0, options.span_limit)));
            for (size_t i = 0; i < take; ++i)
            {
                const auto &row = rows[i];
                if (row.value.empty())
                    continue;
                LatticeEdge edge;
                edge.end = end;
                edge.word = row.value;
                edge.key = row.key.empty() ? span_key : row.key;
                edge.base_score = heuristic_log_prob(row.weight, end - start, options) - row.penalty;
                graph[start].push_back(std::move(edge));
            }
        }
    }

    std::vector<std::vector<Hyp>> columns(n + 1);
    Hyp start;
    start.score = 0.0;
    columns[0].push_back(std::move(start));
    for (size_t pos = 0; pos < n; ++pos)
    {
        keep_beam(columns[pos], options.beam);
        if (columns[pos].empty())
            continue;
        for (int hi = 0; hi < static_cast<int>(columns[pos].size()); ++hi)
        {
            const Hyp &hyp = columns[pos][static_cast<size_t>(hi)];
            for (const auto &edge : graph[pos])
            {
                Hyp next;
                next.score = hyp.score + edge.base_score;
                next.prev_pos = static_cast<int>(pos);
                next.prev_idx = hi;
                next.word = edge.word;
                next.key = edge.key;
                columns[edge.end].push_back(std::move(next));
            }
        }
    }
    return collect_paths(columns, n, options.nbest);
}

std::vector<LatticePath> decode_fault_lattice(const size_t slot_count,
                                              const std::vector<std::vector<FaultLatticeEdge>> &edges_by_start,
                                              const WordLatticeOptions &options)
{
    if (slot_count == 0)
        return {};
    std::vector<std::vector<Hyp>> columns(slot_count + 1);
    Hyp start;
    start.score = 0.0;
    columns[0].push_back(std::move(start));
    for (size_t pos = 0; pos < slot_count; ++pos)
    {
        keep_beam(columns[pos], options.beam);
        if (columns[pos].empty())
            continue;
        for (int hi = 0; hi < static_cast<int>(columns[pos].size()); ++hi)
        {
            const Hyp &hyp = columns[pos][static_cast<size_t>(hi)];
            if (pos >= edges_by_start.size())
                continue;
            for (const auto &edge : edges_by_start[pos])
            {
                if (edge.start != pos || edge.end <= pos || edge.end > slot_count)
                    continue;
                Hyp next;
                next.score = hyp.score - edge.penalty +
                             heuristic_log_prob(edge.weight, edge.end - pos, options);
                next.prev_pos = static_cast<int>(pos);
                next.prev_idx = hi;
                next.word = edge.word;
                next.key = edge.key;
                columns[edge.end].push_back(std::move(next));
            }
        }
    }
    return collect_paths(columns, slot_count, options.nbest);
}

} // namespace quanpin
