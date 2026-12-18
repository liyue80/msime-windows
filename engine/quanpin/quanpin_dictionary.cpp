#include "fuzzy_pinyin.h"
#include "quanpin_dictionary.h"
#include "../user_dictionary/user_dictionary_journal.h"

#include "quanpin_query.h"
#include "quanpin_utils.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <ctime>
#include <fmt/format.h>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utf8/cpp17.h>

namespace
{
size_t count_han_chars_for_phrase(const std::string &text)
{
    size_t count = 0;
    for (const unsigned char ch : text)
        if ((ch & 0xC0) != 0x80 && ch >= 0xE0) ++count;
    return count;
}
constexpr size_t kSparsePinyinFallbackThreshold = 8;
constexpr size_t kSyllableGraphPathLimit = 32;
constexpr size_t kMaxSyllablesForMultipleSegmentations = 4;
constexpr int kAlternativeSegmentationCandidateLimit = 128;
constexpr size_t kBestAlternativeSegmentationMaxIndex = 1;
// 保护位只对「排在首页之外」的备选读音生效。默认 page_size 是 6，所以自然排序已经
// 进了前 6 的候选一律按权重原样呈现——用户调频写的就是权重，再钉一次等于把刚调出来
// 的名次覆盖掉。page_size 可配（3..9），这里取默认值：调大页长最多是少提升一两个
// 本来就看得见的词，不会把该提升的漏掉。
constexpr size_t kAlternativeSegmentationFirstPageSize = 6;
// 备选切分保护位的词频门槛：备选读音的最佳词权重达到主切分首位的 1/RATIO 以上
// 才配保护位。跨表权重不可直接比（单字是语料计数、词组是小尺度词权），这个量级
// 判断只负责把「真歧义」和「罕见重码」分开：xian -> 西安(55K) 对 先(1.66M)，
// 比值 3.3% 仍提升；xie -> 西鄂(6) 对 些(3.75M) 被拒，jiang -> 激昂(23.7K) 对
// 将(2.63M) 同样被拒。
constexpr std::int64_t kAlternativeSegmentationPromotionRatio = 100;

// 同档纠错读法的上下文消解（阶段 1 design）：同档备选切分各自过一遍完整管线，
// 跨切分比较词格路径分（log10×1000，同档等罚，分差即纯上下文差）。胜出切分边际
// 达标时接管「主切」角色领衔候选；不达标或词格不可用时与现状逐位一致。
// 解码预算：只解通过静态门槛（上面 1/100 同款）且词库有行的备选，上限 4 个——
// uanli 这类掉声母输入有 10-15 个等权目标，全解会伤 p95。
constexpr size_t kAutocorrectContextDecodeLimit = 4;
// 贵档读法另给的解码预算：它们不要求整词、不过静态门槛，只按 k-best 次序取前几条。
constexpr size_t kCostlierContextDecodeLimit = 2;
// 纠错表权重换算成手误代价（路径分单位）：换位 10 -> 2.0（约 1% 的手误率），漏字 11 ->
// 2.2，多字 12 -> 2.4，邻键 13 -> 2.6，生成式 15 -> 3.0。只有跨档比较时它才起作用：
// 同档读法权重相同，代价相互抵消。ponytail: 线性换算；校准路径 = user_journal 的纠错
// 采纳事件（方向阶段 3）。
constexpr double kAutocorrectWeightToLog = 0.2;
// 简拼展开边的惩罚折算（arbitrate_fault_slots）。展开是用户意图（r 就是想打某个
// r 开头的全拼），不是手误：折算系数刻意远小于 kAutocorrectWeightToLog，让语言模型
// 在展开候选之间做全局裁决，只留一个平局序数。按手误价折（0.2 × 14 = 2.8/槽）会把
// 三处展开的长句正确读法直接罚出候选（样例 r/c/l 三处 = 8.4，任何 LM 增益翻不动）。
constexpr double kJianpinExpandPenaltyLog = 0.1;
// 接管边际：以打分器自身的对数单位计——词格 LM 打分是 log10（1.0 ≈ 10× 句概率），
// 无 LM 的启发式回退是 ln（1.0 ≈ e≈2.7×）。对标 CN105045778B 的 β 型先验比率边际
// （同音校对 β=0.01 → 2.0），手误场景放宽一档。ponytail: 朴素常数；校准路径 =
// user_journal 挖混淆先验（方向阶段 3）。
constexpr double kAutocorrectContextMarginLog = 1.0;

bool is_alpha_vk(ImeKeyCode vk)
{
    return vk >= 'A' && vk <= 'Z';
}

std::string remove_delimiters(const std::string &segmented)
{
    std::string normalized = segmented;
    normalized.erase(std::remove(normalized.begin(), normalized.end(), '\''), normalized.end());
    return normalized;
}

// 正字法别名归一：把非标准 ü 拼写改写成词库标准键，输出即进入查询管线的权威拼写
// （查库键、pinyin_segmentation_、调频/造词键因此全部落在标准拼法上）。标准拼音约定：
// ü 保留鱼眼的音节（n/l 系）键写 v（nv/nve/lv/lve），省略鱼眼的（j/q/x/y 系）键写 u
// （ju/jue/qu/.../yue）。nu/lu 是真实音节（怒/路），所以 n/l 系只按段精确匹配 nue/lue，
// 绝不改写 nv/lv/nu/lu。规则本身在 quanpin::canonical_umlaut_spelling。
quanpin::Segments normalize_umlaut_aliases(quanpin::Segments segments)
{
    for (auto &segment : segments)
    {
        segment = quanpin::canonical_umlaut_spelling(std::move(segment));
    }
    return segments;
}

std::string series_cache_key(const std::string &raw_input, const std::string &segmentation)
{
    const char *prefix = raw_input.find('\'') == std::string::npos ? "A:" : "M:";
    return prefix + (segmentation.empty() ? raw_input : segmentation);
}

// Folds letters for autocorrect comparisons: lowercases and strips manual
// delimiters. v and u must compare as distinct letters — the ü-style alias
// rewrite is a first-class marking source (the trailing star badge), so
// 'nve' (primary segmentation) differing from typed 'nue' is exactly what
// produces the corrected_from label. The old contract ("aliases never look
// rewritten, hence never marked") was flipped by product decision.
std::string fold_autocorrect_letters(const std::string &text)
{
    std::string folded;
    folded.reserve(text.size());
    for (const char ch : text)
    {
        if (ch == '\'')
        {
            continue;
        }
        folded.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return folded;
}

// How many ranked correction cuts feed the query pipeline: the primary cut
// becomes the query key and the rest ride along as alternative segmentations
// for query-time disambiguation (patent CN 101133411 B M3). k=9 is set by the
// phase-4/5 evaluation data: dropped-initial keys such as uan have 10-15
// equally-weighted deletion targets (cuan/duan/guan/.../zuan), and k=3 cut the
// list by table order before reaching the correct reading (quan'li for uanli).
// k=9 lifts R@1/R@3 across the deletion and mixed models with no p95 change.
constexpr std::size_t kAutocorrectCutKBest = 9;
// 合法输入上的纠错读法个数上限：每条都要在按键路径上多解一次词格。
constexpr std::size_t kLegalCorrectionCutLimit = 3;
// 合法输入上每处纠正的手误代价，与词格启发式路径分同单位（2.0 =
// 纠错读法的句概率要高出 100 倍才抵得过一处纠正，约等于把手误率估成 1%）。改变字母
// 数的纠正（多字、漏字）贵一档：合法输入里第二个音节是 e/a/er/an 的真词很多（邪恶
// xie'e、答案 da'an、其二 qi'er），按多一个字母读都能拼出另一个读音；同价时词库扫描
// 第 2 位的纠错从 6 个涨到 34 个，jioa 也被读成多了个 o 的「家」而不是换位的「叫」。
// 3.0 让它们只在语言模型分不低于原读法时才露面。与纠错表权重（换位 10 < 漏字 11 <
// 多字 12）同序。ponytail: 朴素常数；校准路径 = user_journal 的纠错采纳事件（第 2 期）。
constexpr double kLegalInputTranspositionPenaltyLog = 2.0;
constexpr double kLegalInputLengthChangePenaltyLog = 3.0;
// 原读法领衔时，纠错读法离它在这个分差以内才出现在第 2 位；更远的不出现。没有它，
// 每个碰巧能纠成别的音节的输入都会在第 2 位挂一个语言模型都不认的读法。
constexpr double kLegalInputRunnerUpGapLog = 3.0;
// 合法输入的等音节数字面切分（ban'an / ba'nan）：最多枚举几条、最多多解几条词格。
// 每多解一条，按键路径上就多一次词格解码；绝大多数输入只有一两处歧义边界。
constexpr size_t kLiteralSegmentationEnumerateLimit = 8;
constexpr size_t kLiteralSegmentationDecodeLimit = 3;

quanpin::Segments cut_syllables(const quanpin::AutocorrectCut &cut)
{
    quanpin::Segments syllables;
    syllables.reserve(cut.segments.size());
    for (const auto &segment : cut.segments)
    {
        syllables.push_back(segment.syllable);
    }
    return syllables;
}

SeriesQueryResolution resolve_series_query(const std::string &raw_input, const quanpin::Segments &segments,
                                           unsigned autocorrect_types)
{
    SeriesQueryResolution result;
    // Guard order matters: the jianpin-shape predicate runs before autocorrect_cut
    // so a guarded input never pays for the BFS. Both guards express "the user did
    // not mistype" and either one disables the rewrite entirely. The base
    // segmentation is deliberately NOT part of the gate: the BFS works on the raw
    // letters, so an empty base cut (nothing segmentable, e.g. a dropped initial
    // such as uanli for quan'li) is often exactly the input that needs correction.
    // With no correction reading the search returns nothing and the plain path is
    // kept unchanged.
    // 预算饱和门控（长句容错）：k-best 照常跑——它的 3 边预算对少错点的短串是准确的
    // （eval 精度套件依赖它），只有两类输入才由 arbitrate_fault_slots 接管：打满预算
    // 的（corrected_weight 齐平 kMaxAutocorrectEdges 的满档，读法可信度崩塌，shui'shan'
    // shu'r'fa 形态——预算内的「便宜」漏字读法把候选带偏），和空手而归的。判定在
    // query_exact 的仲裁段做，这里不打折。
    const bool eligible = autocorrect_types != 0 && raw_input.find('\'') == std::string::npos &&
                          !quanpin::has_only_complete_pinyin_segments(segments) &&
                          !quanpin::looks_like_jianpin_spelling(raw_input);
    if (eligible)
    {
        // Fill corrected_segments and the two alternative tiers from cost-ranked
        // cuts, optionally appending a trailing jianpin segment (used by the
        // head-correction + jianpin-tail composition below). cuts are ranked
        // cheapest-first (edge count, then weight): the primary defines the cost
        // tier, same-cost readings frequency-compete with it, costlier readings
        // stay behind it (see the two vectors' contracts in the header).
        const auto populate_from_cuts = [&](const std::vector<quanpin::AutocorrectCut> &cuts,
                                            const std::string &jianpin_tail) {
            const auto to_segments = [&](const quanpin::AutocorrectCut &cut) {
                quanpin::Segments segs = cut_syllables(cut);
                if (!jianpin_tail.empty())
                {
                    segs.push_back(jianpin_tail);
                }
                return segs;
            };
            const auto &primary_cut = cuts.front();
            result.corrected_segments = to_segments(primary_cut);
            result.corrected_weight = primary_cut.weight;
            for (std::size_t i = 1; i < cuts.size(); ++i)
            {
                if (cuts[i].same_cost_as(primary_cut))
                {
                    result.alternative_corrected_cuts.push_back(to_segments(cuts[i]));
                }
                else
                {
                    result.costlier_corrected_cuts.push_back(to_segments(cuts[i]));
                    result.costlier_weights.push_back(cuts[i].weight);
                }
            }
        };

        // 静态优先语义由 k-best 搜索自身保证（见 quanpin_utils.h 契约）：最优
        // 切分为纯静态时生成切分已在搜索内被丢弃，下面的 head+简拼尾组合路径
        // 与 k=1 预编辑投影等调用方同享该保证；生成读法只在静态空间完全无法
        // 解释输入时出场。混表竞争的加权仲裁依赖训练权重，留给方向阶段 3。
        const auto cuts = quanpin::autocorrect_cut_kbest(raw_input, autocorrect_types, kAutocorrectCutKBest);
        if (!cuts.empty())
        {
            result.corrected_input = true;
            populate_from_cuts(cuts, "");
        }
        else
        {
            // Compose a correction with a trailing jianpin tail. The k-best search
            // only reaches the end when every segment is a complete syllable, so an
            // input like "hauzh" (hau typo + zh jianpin) or "hauz" fails outright.
            // Retry on the head with the trailing incomplete-syllable prefix removed;
            // query_series then handles the tail exactly as it does for the correctly
            // spelled "huazh" (hua + zh). Shortest tail first, so the correction
            // explains as much of the input as possible.
            //
            // The head runs with the full mask, so the static neighbour table
            // composes just like the structural typos ("shabgz" -> shang + z, from
            // the b->n neighbour) and the composed readings are ranked by edit cost
            // then dictionary frequency. The neighbour bit used to be masked off
            // here because this path already relaxes the "whole input is a legal
            // cut" constraint by trusting a speculative jianpin boundary, and
            // stacking the widest false-positive surface on top was said to turn
            // deletion-shaped input into noise ("shng" -> "sun" + "g"). That sample
            // is unreachable in production: the deletion table explains "shng" as
            // shang/sheng, so the whole-input k-best is non-empty and this branch is
            // never entered for it.
            //
            // The neighbour bit is not just the static table, though: it also
            // carries the generated far-substitution space (see quanpin_utils.h),
            // and those reads must NOT compose. A correctly spelled head would be
            // rewritten for no reason: "huanzh" (huan + zh) reads huang + h when the
            // neighbour switch is on because the generated z->g substitution turns the
            // head "huanz" into huang. The composed reading takes over the segmentation
            // and the plain one is only reachable as an unmarked alternative afterwards,
            // so the cost tier cannot arbitrate against it. Accept only a pure-static
            // top cut below; k-best static priority makes a generated front exactly
            // "no static reading explains the head", so moving on to a longer tail
            // (or no composition at all) keeps the plain segmentation for inputs the
            // static tables already handle.
            //
            // The static neighbour table keeps a false-positive surface of its own,
            // though: the shortest-tail rule can split an intended two-letter tail, so
            // a typed "xish" (xi + sh) composes as xia + h through the s->a neighbour
            // and the composed cut owns the segmentation -- the plain reading survives
            // only as an unmarked alternative. The cost tier cannot arbitrate that
            // class; the fix is the pre-scan below, not a cost knob.
            //
            // 自洽明文读法优先：head 自己也要过整串那道简拼形状门。只要有一条「合法简拼尾
            // + 形如简拼的 head」的切分（tail_len 1..2；head 是完整音节，或完整音节再带一个
            // 声母、或一个声母再接完整音节），输入本身就有一个不靠猜测的明文读法，整个组合
            // 纠错让位。这与 eligible 用 looks_like_jianpin_spelling 挡整串是同一判据：整串
            // 不纠的 "shag"（sha + g），后面多接一个简拼尾也不该纠。它一次盖住几类改写：
            // 最短尾把 sh/zh 拆成 s/h 后 head 末位被邻键凑成合法音节（xish -> xia'h、
            // lvsh -> lve'h）；完整音节接两个简拼声母，head 末位声母被邻键凑成韵尾
            // （xibd = xi + b + d，不能经 b->n 读成 xin'd；tamd、zhemd 同理）；生成式远键
            // （huanzh 的 head huanz 是 huan + z）。别名拼写（jv/lue/nue 等）两种形态都在
            // intact 表里，所以判定不需要先做 ü 归一。
            //
            // 代价：head 碰巧能切成合法音节的结构性手误（xinazh 的 xina = xi'na）在这里
            // 不再纠正。这与整串路径一致——单打 xina 走的是合法输入分支，也不会被改成
            // xian 领衔。
            const auto &prefixes = quanpin::prefix_pinyin_set();
            const auto &intact = quanpin::intact_pinyin_set();
            std::vector<std::size_t> composable_tails;
            for (std::size_t tail_len = 1; tail_len <= 2 && tail_len < raw_input.size(); ++tail_len)
            {
                // A jianpin tail is an incomplete syllable: a valid pinyin prefix
                // that is not itself a complete syllable (e.g. "zh", "z", "h").
                const std::string tail = raw_input.substr(raw_input.size() - tail_len);
                if (prefixes.count(tail) == 0 || intact.count(tail) != 0)
                {
                    continue;
                }
                if (quanpin::looks_like_jianpin_spelling(raw_input.substr(0, raw_input.size() - tail_len)))
                {
                    composable_tails.clear();
                    break;
                }
                composable_tails.push_back(tail_len);
            }
            for (const std::size_t tail_len : composable_tails)
            {
                const std::string tail = raw_input.substr(raw_input.size() - tail_len);
                const std::string head = raw_input.substr(0, raw_input.size() - tail_len);
                const auto head_cuts = quanpin::autocorrect_cut_kbest(head, autocorrect_types, kAutocorrectCutKBest);
                // 静态优先由 k-best 自身保证：front 带 has_generated 等价于「没有任何
                // 静态读法能解释 head」，此时不组合（生成式远键在 head 上净负，见上）。
                if (head_cuts.empty() || head_cuts.front().has_generated)
                {
                    continue;
                }
                result.corrected_input = true;
                populate_from_cuts(head_cuts, tail);
                break;
            }
        }
    }
    else if (autocorrect_types != 0)
    {
        // 合法输入：上面的闸把它整个挡在纠错外。这里只列出纠错读法，主切不动，
        // 取舍在 arbitrate_legal_corrections 按合法切分路径分裁决。
        result.legal_corrected_cuts =
            quanpin::legal_input_correction_cuts(raw_input, segments, autocorrect_types, kLegalCorrectionCutLimit);
    }
    // Both branches rebuild the segmentation string from segments: they already
    // carry the canonical (alias-normalised) spelling, while a caller-passed
    // explicit string could keep the alias spelling — the query would succeed
    // yet nothing would look rewritten, so alias inputs with manual delimiters
    // ("nue'hao") could never get marked. Delimiters sit on syllable boundaries,
    // so split/join round-trips them unchanged ("nu'e" stays "nu'e").
    result.segmentation = result.corrected_input ? quanpin::join_segments(result.corrected_segments)
                                                 : (segments.empty() ? raw_input : quanpin::join_segments(segments));
    // 合法输入带纠错读法时候选列表也变了，同样要另占缓存槽：关掉纠错后不能读到它。
    const char *cache_prefix = result.corrected_input ? "C:" : (result.legal_corrected_cuts.empty() ? "" : "L:");
    result.cache_key = cache_prefix + series_cache_key(raw_input, result.segmentation);
    // The literal fallback depends on typed letters, even when two typos share a correction key.
    if (result.corrected_input)
        result.cache_key += '\x1f' + raw_input;
    return result;
}

// 输入能切成词库里的真词时，首位留给这个字面整词：纠错与改写字母的别名读法
// （nia 的 nai「奶」、yongan 复制辅音读成 yong'gan「勇敢」）最多排第 2。字面整词
// = 词库行、读音字母与敲的字母逐个相同；同一串字母的另一种切分（fangan 的方案/
// 反感、xian 的先/西安）字母没变，照旧按权重竞争，不受这里约束。字面切分只拼得出
// 单字或只有字面切分时（zi'a'zhe'li'ya、ji'o'a）没有字面整词，纠错照常可以领衔。
std::string candidate_letters(const WordItem &item)
{
    return fold_autocorrect_letters(item.canonical_pinyin.empty() ? item.pinyin : item.canonical_pinyin);
}

// 字面整词：词库行、读音字母与敲的字母逐个相同，且匹配码覆盖完整输入（任一种切分都算）
std::vector<WordItem>::iterator find_literal_whole_word(std::vector<WordItem> &candidates, const std::string &raw_input)
{
    const std::string typed = fold_autocorrect_letters(raw_input);
    return std::find_if(candidates.begin(), candidates.end(), [&](const WordItem &item) {
        return (item.source == CandidateSource::Database || item.source == CandidateSource::UserDatabase) &&
               candidate_letters(item) == typed && fold_autocorrect_letters(item.pinyin) == typed;
    });
}

void keep_literal_whole_word_first(std::vector<WordItem> &candidates, const std::string &raw_input)
{
    if (candidates.empty() || candidate_letters(candidates.front()) == fold_autocorrect_letters(raw_input))
    {
        return;
    }
    const auto literal = find_literal_whole_word(candidates, raw_input);
    if (literal != candidates.end())
    {
        std::rotate(candidates.begin(), literal, literal + 1);
    }
}

unsigned literal_mixed_match(const WordItem &item, const std::string &raw_input)
{
    return item.source == CandidateSource::Database || item.source == CandidateSource::UserDatabase
               ? quanpin::literal_mixed_pinyin_match(raw_input, item.pinyin, item.canonical_pinyin)
               : 0;
}

bool literal_jianpin_match(const WordItem &item, const std::string &raw_input)
{
    return (item.source == CandidateSource::Database || item.source == CandidateSource::UserDatabase) &&
           quanpin::literal_jianpin_pinyin_match(raw_input, item.pinyin, item.canonical_pinyin);
}

// 读音就是 key 这条切分的行（整键块）。
bool reads_full_key(const WordItem &item, const std::string &key)
{
    return item.canonical_pinyin == key;
}

void keep_literal_mixed_words_first(std::vector<WordItem> &candidates, const std::string &raw_input)
{
    // Stable groups preserve dictionary/user order without manufacturing frequency weights.
    const auto whole_end = std::stable_partition(candidates.begin(), candidates.end(), [&](const WordItem &item) {
        return literal_mixed_match(item, raw_input) == 1;
    });
    std::stable_partition(whole_end, candidates.end(),
                          [&](const WordItem &item) { return literal_mixed_match(item, raw_input) == 2; });
}

std::string escape_sql_text(std::string text)
{
    size_t pos = 0;
    while ((pos = text.find('\'', pos)) != std::string::npos)
    {
        text.insert(pos, 1, '\'');
        pos += 2;
    }
    return text;
}

} // namespace

QuanpinDictionary::QuanpinDictionary(std::string db_path, metasequoia::RuntimePaths paths)
    : cache_(128), series_cache_(128), segmentation_cache_(128), prefix_miss_cache_(128), resolution_cache_(128),
      lattice_best_path_cache_(64), paths_(std::move(paths)),
      db_path_(db_path.empty() ? metasequoia::path_to_utf8(paths_.dictionary(metasequoia::assets::main_dictionary))
                               : std::move(db_path))
{

    const int exit = sqlite3_open(db_path_.c_str(), &db_);
    if (exit != SQLITE_OK)
    {
        (void)0;
    }
    else
    {
        // A learning write (or the settings app) holds the write lock for a few
        // milliseconds at commit; without a busy timeout a query landing in that
        // window fails with SQLITE_BUSY and the page comes back empty.
        sqlite3_busy_timeout(db_, quanpin::kDictionaryBusyTimeoutMs);
    }

    quanpin::warm_up(db_, statement_cache_);
    reset_cache_if_database_changed();
}

QuanpinDictionary::~QuanpinDictionary()
{
    for (auto &[sql, stmt] : statement_cache_)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
    }
    if (db_ != nullptr)
    {
        sqlite3_close(db_);
    }
}

std::vector<WordItem> QuanpinDictionary::query_exact(const std::string &raw_input, const std::string &segmentation,
                                                     unsigned autocorrect_types)
{
    if (raw_input.empty())
    {
        current_candidate_list_.clear();
        fault_preedit_with_cases_.clear();
        return {};
    }

    // 每次查询先清掉上一次的容错布局：它只对当前这串有效。同一串的重复查询
    // （series_cache_ 命中路径，仲裁不会重跑）不清——清了缓存命中就没有显示可读，
    // 预编辑会退回字面切分、和首选候选对不上。注意先比较再覆盖 pinyin_sequence_。
    const bool fault_input_changed = pinyin_sequence_ != raw_input;
    if (fault_input_changed)
    {
        fault_preedit_with_cases_.clear();
    }
    pinyin_sequence_ = raw_input;
    const auto segments =
        resolve_segments(raw_input, segmentation, quanpin::correction_aliases_enabled(autocorrect_types));

    // Typing autocorrection: when the spelling is not a legal pinyin
    // combination (the correction cut already fell back to greedy), try to
    // rewrite the whole string into legal syllables. The corrected
    // segmentation becomes the primary key so that selection and weight
    // updates land on the right dictionary entries, and the original
    // (garbage-leaning) candidates stay behind as a fallback tail.
    // Memoize the k-best correction search: it is the expensive part of every
    // keystroke, yet a pure function of this input tuple, so a re-typed or
    // backspaced prefix should reuse it instead of re-running the k=9 beam.
    const std::string resolution_key = std::to_string(autocorrect_types) + '\x1f' + raw_input + '\x1f' + segmentation;
    SeriesQueryResolution resolution;
    if (const auto *cached_resolution = resolution_cache_.find(resolution_key))
    {
        resolution = *cached_resolution;
    }
    else
    {
        resolution = resolve_series_query(raw_input, segments, autocorrect_types);
        resolution_cache_.insert(resolution_key, resolution);
    }
    pinyin_segmentation_ = resolution.segmentation;
    // 容错仲裁的显示串随 resolution 缓存回来：同一串的重复查询命中 series_cache_ 时不重跑
    // 仲裁，不在这里恢复的话预编辑会退回字面切分、和首选候选对不上。
    if (!resolution.fault_preedit.empty())
    {
        fault_preedit_with_cases_ = resolution.fault_preedit;
    }
    // The alternative readings must be published even on the cache-hit path:
    // mark_autocorrect_candidates runs after every query, cached or not.
    pinyin_alternative_segmentations_.clear();
    for (const auto &alternative : resolution.alternative_corrected_cuts)
    {
        pinyin_alternative_segmentations_.push_back(quanpin::join_segments(alternative));
    }
    // Costlier readings are still corrections, so they must be marked as such
    // even though they rank below the primary tier (see the tail append below).
    for (const auto &alternative : resolution.costlier_corrected_cuts)
    {
        pinyin_alternative_segmentations_.push_back(quanpin::join_segments(alternative));
    }
    // 合法输入上的纠错读法不进这张表：它们多半会被裁决丢掉，而标记按读音字母匹配，
    // 丢掉的读法会把原读法里字母恰好相同的前缀单字误标（xiee 的 xie 读法让 写/些/血
    // 全带上纠错星标）。真正用上的那条在 arbitrate_legal_corrections 里直接打标。

    // Autocorrected results get their own cache slot so they never leak the
    // fallback tail into plain (correct) spellings sharing the same key.
    if (series_cache_.find(resolution.cache_key))
    {
        reset_cache_if_database_changed();
        if (const auto *cached = series_cache_.find(resolution.cache_key))
        {
            current_candidate_list_ = *cached;
            return current_candidate_list_;
        }
    }

    std::vector<quanpin::Segments> alternative_segmentations;
    std::unordered_set<std::string> seen_segmentations = {pinyin_segmentation_};
    // Keep costlier readings out of the frequency-competing merge tier; they are
    // appended after it below so dictionary frequency never lifts a dearer
    // correction above the cheaper primary. Seeding "seen" here also blocks the
    // greedy correction paths from re-introducing them into the merge tier.
    for (const auto &costlier : resolution.costlier_corrected_cuts)
    {
        seen_segmentations.insert(quanpin::join_segments(costlier));
    }
    const auto append_alternative = [&](const quanpin::Segments &candidate) {
        const std::string key = quanpin::join_segments(candidate);
        if (!key.empty() && seen_segmentations.insert(key).second &&
            alternative_segmentations.size() < kSyllableGraphPathLimit)
        {
            alternative_segmentations.push_back(candidate);
        }
    };

    // Correction-mode segmentation is part of autocorrection and must follow the
    // same switch. query() defaults autocorrect_types to 0, so running this
    // unconditionally changed the default behaviour for every caller: a misspelled
    // input such as "sahng" started offering the corrected candidate even with
    // autocorrection explicitly turned off.
    if (autocorrect_types != 0)
    {
        // Correction alternatives first: they explain the letters the user
        // actually typed, so they outrank the phonetic-shape alias readings that
        // follow (the alias layer rewrites legal-looking spellings regardless).
        for (const auto &candidate : resolution.alternative_corrected_cuts)
        {
            append_alternative(candidate);
        }
        const auto correction_paths = quanpin::cut_pinyin_by_mode(
            raw_input, "correction", quanpin::correction_aliases_enabled(autocorrect_types));
        for (const auto &candidate : correction_paths)
        {
            append_alternative(candidate);
        }
    }

    if (raw_input.find('\'') == std::string::npos && segments.size() <= kMaxSyllablesForMultipleSegmentations &&
        quanpin::has_only_complete_pinyin_segments(segments))
    {
        const auto complete_paths = quanpin::enumerate_complete_segmentations(quanpin::build_syllable_graph(raw_input),
                                                                              kSyllableGraphPathLimit);
        for (const auto &candidate : complete_paths)
        {
            append_alternative(candidate);
        }
    }

    std::vector<WordItem> result;
    std::vector<WordItem> literal_mixed;
    // 字面整词提升只对两个及以上字母的输入成立：它的用途是让「nbn」这类整词读法领衔。
    // 一个字母的输入任何单字都能整串吃下，提升只会把「嗯」「哦」这类单字母读音的语气词
    // 顶到所有常用字前面——打 n 的首位会变成「嗯」而不是「你」，而这与词频完全相反。
    const bool promotes_literal_whole_word = fold_autocorrect_letters(raw_input).size() > 1;
    if (resolution.corrected_input)
    {
        result = query_series(raw_input, pinyin_segmentation_, resolution.corrected_segments);
        const std::string fallback_segmentation =
            segmentation.empty() ? quanpin::join_segments(segments) : segmentation;
        const auto literal = query_series(raw_input, fallback_segmentation, segments);
        // 纯简拼字面整词与混合简拼同样领衔：全辅音串照常进纠错（形状分不出 nbn 与漏了元音
        // 的 bng），但词库里真有这个简拼读法时（nbn「能不能」、bqng「并且能够」），纠错读法
        // 只排在它后面，仍可选、仍带纠错标记。
        for (const auto &item : literal)
        {
            if (promotes_literal_whole_word &&
                (literal_mixed_match(item, raw_input) || literal_jianpin_match(item, raw_input)))
                literal_mixed.push_back(item);
        }
        append_unique_words(result, literal);

        // Query-time disambiguation (patent M3): the alternative readings of the
        // same typo compete with the primary cut under dictionary word
        // frequency; the best one keeps a protected slot near the top.
        if (!alternative_segmentations.empty())
        {
            result = merge_alternative_segmentations(raw_input, pinyin_segmentation_, resolution.corrected_segments,
                                                     alternative_segmentations, std::move(result));
        }
        // Costlier readings sit below the whole primary cost tier: append them
        // last so a high-frequency dearer correction (gau -> gai, weight 13)
        // can never precede the cheaper one (gau -> gua, weight 10) on
        // dictionary frequency alone. Only the context rerank above may lift one,
        // and only after paying its larger typo cost.
        for (const auto &costlier : resolution.costlier_corrected_cuts)
        {
            append_unique_words(result, query_series(raw_input, quanpin::join_segments(costlier), costlier));
        }
    }
    else
    {
        result = query_series(raw_input, pinyin_segmentation_, segments);
        for (const auto &item : result)
        {
            if (promotes_literal_whole_word && literal_mixed_match(item, raw_input))
                literal_mixed.push_back(item);
        }
        if (!alternative_segmentations.empty())
        {
            result = merge_alternative_segmentations(raw_input, pinyin_segmentation_, segments,
                                                     alternative_segmentations, std::move(result));
        }
        if (!resolution.legal_corrected_cuts.empty())
        {
            result = arbitrate_legal_corrections(raw_input, segments, resolution.legal_corrected_cuts,
                                                 std::move(result));
        }
        if (promotes_literal_whole_word)
            keep_literal_whole_word_first(result, raw_input);
    }
    // k-best 空手而归或预算饱和的非法长句（shuishanshurFayonghuneicjiaoltiyangqun
    // 形态：rfa→ru、neicjiaol 缺字母、句中简拼合计远超 3 边，预算内只会产出一条
    // 便宜的漏字读法把候选带偏）：容错槽位词格是唯一能长出正确切分的通道。
    // 短串（<=4 槽）不进——那是 autocorrect_cut_kbest 的既有势力范围，行为零变。
    // 放在 if/else 之后：预算饱和的输入 corrected_input 为真走上面分支，候选已按
    // 便宜读法装好，这里用胜出读音的整键块顶到最前。字面切分与槽位都从 raw_input
    // 现算，不由这里转发。
    const bool correction_budget_saturated =
        resolution.corrected_input && resolution.corrected_segments.size() > quanpin::kMaxShortAutocorrectSyllables;
    const bool fault_takeover = !resolution.corrected_input || correction_budget_saturated;
    if (fault_takeover)
    {
        quanpin::Segments winning_segments;
        std::string winning_display;
        result =
            arbitrate_fault_slots(raw_input, autocorrect_types, std::move(result), winning_segments, winning_display);
        // 预编辑必须跟着胜出读音走（layout-and-unit-boundaries：切分即编辑单元）。Quanpin 的
        // 显示串由 build_pinyin_segmentation_with_cases 重建，那条路要求读音与敲的字母逐音节
        // 相同——跨槽的展开读法（r 展开成 ru）永远过不了那道比对，显示会退回字面切分，和首选
        // 候选对不上。所以把分段显示一并交出去。
        if (!winning_segments.empty() && !winning_display.empty())
        {
            pinyin_segmentation_ = quanpin::join_segments(winning_segments);
            fault_preedit_with_cases_ = winning_display;
        }
        resolution.fault_preedit = fault_preedit_with_cases_;
    }
    if (!literal_mixed.empty())
    {
        // Merge after reranking, with original metadata and frequency order winning same-word deduplication.
        keep_literal_mixed_words_first(literal_mixed, raw_input);
        append_unique_words(literal_mixed, result);
        result = std::move(literal_mixed);
    }
    series_cache_.insert(resolution.cache_key, result);
    current_candidate_list_ = result;
    return current_candidate_list_;
}

std::optional<WordItem> QuanpinDictionary::find_candidate(const std::string &key, const std::string &value)
{
    const std::string table = quanpin::build_table_name(quanpin::split_segments(key));
    if (!db_ || table.empty())
        return std::nullopt;
    sqlite3_stmt *stmt = nullptr;
    const std::string sql = "SELECT weight FROM \"" + table + "\" WHERE key=?1 AND value=?2 LIMIT 1";
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return std::nullopt;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> guard(stmt, sqlite3_finalize);
    if (sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_step(stmt) != SQLITE_ROW)
        return std::nullopt;
    return WordItem(key, value, sqlite3_column_int64(stmt, 0), CandidateSource::Database, key);
}

bool QuanpinDictionary::can_expand_initial_candidates(const std::string &code, const std::vector<WordItem> &candidates)
{
    if (code.size() != 1)
    {
        return false;
    }
    // 首字母候选第一次只取 24 条；正好截满才说明库里可能还有，展开过之后数目就不再是 24。
    constexpr size_t kInitialCandidateLimit = 24;
    return static_cast<size_t>(std::count_if(candidates.begin(), candidates.end(), [&](const WordItem &item) {
               return item.source == CandidateSource::Database && item.pinyin == code;
           })) == kInitialCandidateLimit;
}

bool QuanpinDictionary::expand_initial_candidates(const std::string &code, std::vector<WordItem> &candidates)
{
    if (!can_expand_initial_candidates(code, candidates))
    {
        return false;
    }

    const auto is_limited_initial = [&](const WordItem &item) {
        return item.source == CandidateSource::Database && item.pinyin == code;
    };
    const size_t limited_count =
        static_cast<size_t>(std::count_if(candidates.begin(), candidates.end(), is_limited_initial));

    auto expanded = query_initial(code, INT_MAX);
    if (expanded.size() <= limited_count)
    {
        return false;
    }
    for (auto &item : expanded)
    {
        item.canonical_pinyin = item.pinyin;
        item.pinyin = code;
    }

    std::vector<WordItem> merged;
    merged.reserve(candidates.size() - limited_count + expanded.size());
    bool inserted = false;
    for (auto &item : candidates)
    {
        if (is_limited_initial(item))
        {
            if (!inserted)
            {
                merged.insert(merged.end(), expanded.begin(), expanded.end());
                inserted = true;
            }
            continue;
        }
        merged.push_back(std::move(item));
    }

    candidates = std::move(merged);
    cache_.insert(code, expanded);
    series_cache_.insert(series_cache_key(pinyin_sequence_, pinyin_segmentation_), candidates);
    current_candidate_list_ = candidates;
    return true;
}

std::vector<WordItem> QuanpinDictionary::query_series(const std::string &raw_input, const std::string &segmentation,
                                                      const quanpin::Segments &segments)
{
    if (segments.empty())
    {
        return query_single_path(raw_input, segmentation, segments);
    }

    std::vector<WordItem> result;
    for (size_t count = segments.size(); count > 0; --count)
    {
        quanpin::Segments partial_segments(segments.begin(), segments.begin() + static_cast<std::ptrdiff_t>(count));
        const std::string partial_segmentation = quanpin::join_segments(partial_segments);
        const std::string partial_input = remove_delimiters(partial_segmentation);
        auto partial_result = query_single_path(partial_input, partial_segmentation, partial_segments);
        result.insert(result.end(), partial_result.begin(), partial_result.end());
    }

    if (result.size() < kSparsePinyinFallbackThreshold)
    {
        result = append_sparse_pinyin_fallbacks(segments, std::move(result));
    }

    return result;
}

std::vector<WordItem> QuanpinDictionary::query_single_path(const std::string &raw_input,
                                                           const std::string &segmentation,
                                                           const quanpin::Segments &segments)
{
    const std::string cache_key = segmentation.empty() ? raw_input : segmentation;
    if (const auto *cached = cache_.find(cache_key))
    {
        return *cached;
    }

    std::vector<WordItem> result = query_database(segments, segmentation);
    cache_.insert(cache_key, result);
    return result;
}

std::vector<WordItem> QuanpinDictionary::query_prefix_path(const std::string &raw_input,
                                                           const std::string &segmentation,
                                                           const quanpin::Segments &segments)
{
    const std::string cache_key = segmentation.empty() ? raw_input : segmentation;
    if (const auto *cached = cache_.find(cache_key))
    {
        return *cached;
    }
    if (prefix_miss_cache_.find(cache_key))
    {
        return {};
    }

    std::vector<WordItem> result = query_database(segments, segmentation);
    if (result.empty())
    {
        prefix_miss_cache_.insert(cache_key, true);
    }
    else
    {
        // 空结果与 query_single_path 的查询结果一致。
        cache_.insert(cache_key, result);
    }
    return result;
}

quanpin::Segments QuanpinDictionary::resolve_segments(const std::string &raw_input, const std::string &segmentation,
                                                      bool include_correction_aliases)
{
    // 单一归一咽喉点：显式 segmentation 与自动切分两条路径都过这里，进入查询
    // 管线的 segments 由此保证已归一恰一次。查库、调频、造词各调用点因此
    // 不必各自处理别名。
    quanpin::Segments segments = segmentation.empty() ? get_or_compute_segments(raw_input, include_correction_aliases)
                                                      : quanpin::split_segments(segmentation);
    return normalize_umlaut_aliases(std::move(segments));
}

quanpin::Segments QuanpinDictionary::get_or_compute_segments(const std::string &raw_input,
                                                             bool include_correction_aliases)
{
    // 两种掩码状态下同名输入的切分可能不同（手误别名层在 mask != 0 时才跑），缓存键
    // 带上该标志，避免「开着纠错算出来的 shang」被关掉纠错的同名查询复用。
    const std::string cache_key = (include_correction_aliases ? "1:" : "0:") + raw_input;
    if (const auto *cached = segmentation_cache_.find(cache_key))
    {
        return *cached;
    }

    const auto cuts = quanpin::cut_pinyin_by_mode(raw_input, "correction", include_correction_aliases);
    const auto segments = cuts.empty() ? quanpin::Segments{} : cuts.front();
    segmentation_cache_.insert(cache_key, segments);
    return segments;
}

std::vector<quanpin::Segments> QuanpinDictionary::cut_for_write(const std::string &pinyin) const
{
    return quanpin::cut_pinyin_by_mode(pinyin, "correction", correction_aliases_enabled_);
}

int QuanpinDictionary::handleVkCode(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch)
{
    (void)modifiers_down;

    if (vk == ImeKey::Backspace)
    {
        if (!pinyin_sequence_.empty())
        {
            pinyin_sequence_.pop_back();
        }
    }
    else if (vk == ImeKey::Escape || vk == ImeKey::Return || vk == ImeKey::Space)
    {
        reset_state();
        return OK;
    }
    else if (vk == ImeKey::Apostrophe)
    {
        pinyin_sequence_.push_back('\'');
    }
    else if (is_alpha_vk(vk))
    {
        if (wch >= u'A' && wch <= u'Z')
        {
            pinyin_sequence_.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(wch))));
        }
        else if (wch >= u'a' && wch <= u'z')
        {
            pinyin_sequence_.push_back(static_cast<char>(wch));
        }
        else
        {
            pinyin_sequence_.push_back(static_cast<char>(vk + ('a' - 'A')));
        }
    }

    query(pinyin_sequence_);
    return OK;
}

std::vector<WordItem> QuanpinDictionary::query_database(const quanpin::Segments &segments,
                                                        const std::string &segmentation)
{
    if (db_ == nullptr)
    {
        return {};
    }

    try
    {
        if (segments.size() == 1 && segments.front().size() == 1)
        {
            constexpr int kInitialCandidateLimit = 24;
            auto result = query_initial(segments.front(), kInitialCandidateLimit);
            const std::string matched_code = segmentation.empty() ? segments.front() : segmentation;
            for (auto &item : result)
            {
                item.canonical_pinyin = item.pinyin;
                item.pinyin = matched_code;
            }
            return result;
        }

        // segments 已在 resolve_segments 归一，直接按标准键查库。
        const auto flat_items = quanpin::query_segments_keyed_flat(segments, db_, statement_cache_, INT_MAX);
        std::vector<WordItem> result;
        result.reserve(flat_items.size());
        const std::string code = segmentation.empty() ? quanpin::join_segments(segments) : segmentation;
        for (const auto &item : flat_items)
        {
            result.emplace_back(code, item.value, item.weight, CandidateSource::Database, item.key);
        }
        return result;
    }
    catch (const std::exception &)
    {
        (void)0;
        return {};
    }
}

std::vector<WordItem> QuanpinDictionary::query_initial(const std::string &code, int limit)
{
    if (db_ == nullptr || code.size() != 1)
    {
        return {};
    }

    const auto rows = quanpin::query_initial(db_, code, limit);
    std::vector<WordItem> result;
    result.reserve(rows.size());
    for (const auto &item : rows)
    {
        result.emplace_back(item.key, item.value, item.weight, CandidateSource::Database, item.key);
    }
    return result;
}

std::vector<WordItem> QuanpinDictionary::merge_alternative_segmentations(
    const std::string &raw_input, const std::string &primary_segmentation, const quanpin::Segments &primary_segments,
    const std::vector<quanpin::Segments> &alternative_segmentations, std::vector<WordItem> result)
{
    const auto alternative_items = quanpin::query_exact_segmentations_keyed_flat(
        alternative_segmentations, db_, statement_cache_, kAlternativeSegmentationCandidateLimit);
    if (alternative_items.empty())
    {
        return result;
    }

    const auto primary_full = query_single_path(raw_input, primary_segmentation, primary_segments);
    std::vector<WordItem> alternative_full;
    alternative_full.reserve(alternative_items.size());
    for (const auto &item : alternative_items)
    {
        alternative_full.emplace_back(item.key, item.value, item.weight, CandidateSource::Database, item.key);
    }

    std::vector<WordItem> merged_full = primary_full;
    merged_full.insert(merged_full.end(), alternative_full.begin(), alternative_full.end());
    std::stable_sort(merged_full.begin(), merged_full.end(),
                     [](const WordItem &lhs, const WordItem &rhs) { return lhs.weight > rhs.weight; });
    std::unordered_set<std::string> seen_full_words;
    merged_full.erase(std::remove_if(merged_full.begin(), merged_full.end(),
                                     [&](const WordItem &item) { return !seen_full_words.insert(item.word).second; }),
                      merged_full.end());

    // Weights rank candidates reliably within one pinyin key, but are not directly comparable across
    // different segmentations. Keep the best alternative interpretation visible without letting every
    // segmentation occupy a protected slot on the first page -- but only when the best alternative
    // word is not dwarfed by the primary reading's top candidate, otherwise the slot goes to noise
    // like 西鄂 for "xie" instead of a reading the user might actually have meant.
    const std::int64_t primary_top_weight = primary_full.empty() ? 0 : primary_full.front().weight;
    const bool promote_alternative =
        static_cast<std::int64_t>(alternative_items.front().weight) * kAlternativeSegmentationPromotionRatio >=
        primary_top_weight;
    const std::string &best_alternative_word = alternative_items.front().value;
    const auto best_alternative = std::find_if(merged_full.begin(), merged_full.end(), [&](const WordItem &item) {
        return item.word == best_alternative_word;
    });
    // 这个保护位只负责「把首页外的备选读音拉进首页」，不负责给它排座次。已经排进首页的
    // 候选一律不动：它的位置是权重排出来的，而用户调频写的就是权重，再钉一次等于把调频
    // 的结果覆盖掉。吉安 就是这么被弹到第 2 位的——调频按 promote 把它放到 index 4，
    // 它因此成了 ji'an 组里权重最高的词、过了上面的门槛，于是又被拽到 index 1，用户看到
    // 的是「选一次就跳到第二」。西安（自然位置 16，在首页外）不受影响，照旧进 index 1。
    const size_t best_alternative_index =
        best_alternative == merged_full.end()
            ? 0
            : static_cast<size_t>(std::distance(merged_full.begin(), best_alternative));
    if (promote_alternative && best_alternative != merged_full.end() &&
        best_alternative_index >= kAlternativeSegmentationFirstPageSize)
    {
        WordItem promoted = std::move(*best_alternative);
        merged_full.erase(best_alternative);
        merged_full.insert(merged_full.begin() + static_cast<std::ptrdiff_t>(kBestAlternativeSegmentationMaxIndex),
                           std::move(promoted));
    }

    std::vector<WordItem> merged = std::move(merged_full);
    const size_t primary_full_count = primary_full.size() < result.size() ? primary_full.size() : result.size();
    std::vector<WordItem> remaining(result.begin() + static_cast<std::ptrdiff_t>(primary_full_count), result.end());
    append_unique_words(merged, remaining);
    return merged;
}

// 合法输入上的手误（ziazheliya、jioa、jiuzheeyang、nia）按噪声信道路径分打分：
//   总分 = 词格最佳路径分 - 每处纠正的手误代价（换位 2.0，多字/漏字 3.0）
// 原读法代价为 0。最高分领衔，另一方的最佳读法占第 2 位：纠错领衔时原读法永远在
// 第 2 位（纠错可能误判，原读法要留在手边）；原读法领衔时，纠错读法只在分差不超过
// kLegalInputRunnerUpGapLog 时出现，否则整组不出——碰巧能纠成别的音节的输入很多，
// 语言模型都不认的读法不该挂在第 2 位。
// 打分用于判断用户想打哪个读音，
// 是另一件事。用户在原读法键上调过频或造过词时，纠错不抢领衔（同上下文接管）。
std::vector<WordItem> QuanpinDictionary::arbitrate_legal_corrections(
    const std::string &raw_input, const quanpin::Segments &plain_segments,
    const std::vector<quanpin::AutocorrectCut> &corrected_cuts, std::vector<WordItem> result)
{
    // 字面切分本身就是真词时（邪恶 xie'e、答案 da'an），不认改变字母数的读法：少一个
    // 音节的句子在语言模型里天然分高，「些」「但」会稳定挂在第 2 位，而这些输入几乎都是
    // 照原样打的。换位读法不改音节数，没有这个偏差，照常参与（你啊 / 奶）。
    const bool literal_is_word = find_literal_whole_word(result, raw_input) != result.end();
    std::optional<double> best_total;
    const quanpin::AutocorrectCut *best_cut = nullptr;
    for (const auto &cut : corrected_cuts)
    {
        double penalty = 0.0;
        bool changes_length = false;
        for (const auto &segment : cut.segments)
        {
            if (!segment.corrected)
            {
                continue;
            }
            const bool same_length = segment.raw_text.size() == segment.syllable.size();
            changes_length = changes_length || !same_length;
            penalty += same_length ? kLegalInputTranspositionPenaltyLog : kLegalInputLengthChangePenaltyLog;
        }
        if (literal_is_word && changes_length)
        {
            continue;
        }
        const auto score = lattice_best_path_score(cut_syllables(cut));
        if (!score.has_value())
        {
            continue;
        }
        const double total = *score - penalty;
        if (!best_total.has_value() || total > *best_total)
        {
            best_total = total;
            best_cut = &cut;
        }
    }
    if (best_cut == nullptr)
    {
        return result;
    }
    const auto plain_total = lattice_best_path_score(plain_segments);

    const quanpin::Segments corrected_segments = cut_syllables(*best_cut);
    const std::string corrected_key = quanpin::join_segments(corrected_segments);
    std::vector<WordItem> corrected = query_series(raw_input, corrected_key, corrected_segments);
    if (corrected.empty())
    {
        return result;
    }
    // 只给纠错读法的整读音候选打标（与 mark_autocorrect_candidates 同一判据：读音字母
    // 等于纠错读法、又不同于敲的字母），前缀单字不标。标记随结果进缓存。
    const std::string typed_letters = fold_autocorrect_letters(raw_input);
    const std::string corrected_letters = fold_autocorrect_letters(corrected_key);
    for (auto &item : corrected)
    {
        if (item.corrected_from.empty() && fold_autocorrect_letters(item.pinyin) == corrected_letters &&
            corrected_letters != typed_letters)
        {
            item.corrected_from = typed_letters;
        }
    }

    const bool correction_leads = (!plain_total.has_value() || *best_total > *plain_total) &&
                                  !user_prefers_reading(quanpin::join_segments(plain_segments));
    if (!correction_leads && (!plain_total.has_value() || *plain_total - *best_total > kLegalInputRunnerUpGapLog))
    {
        return result;
    }

    std::vector<WordItem> &leader = correction_leads ? corrected : result;
    std::vector<WordItem> &runner = correction_leads ? result : corrected;
    std::vector<WordItem> merged;
    if (!leader.empty())
    {
        merged.push_back(leader.front());
    }
    if (!runner.empty())
    {
        append_unique_words(merged, {runner.front()});
    }
    append_unique_words(merged, leader);
    append_unique_words(merged, runner);
    return merged;
}

std::optional<double> QuanpinDictionary::lattice_best_path_score(const quanpin::Segments &cut)
{
    const auto path = lattice_best_path(cut);
    return path.has_value() ? std::optional<double>(path->log_prob) : std::nullopt;
}

// 容错读音的分段预编辑：读音与原始字母按槽对齐（与 fault_reading_raw_length 同一套槽模型），
// 逐槽把读音音节拼回原字母大小写，只在槽界插入分隔符。QuanpinRawBoundaries 要求显示串的
// 字母数与原串相等，所以只有逐字母等长的槽才做对应，否则返回空串（调用方保持原切分）。
// 单字母槽展开后会吃掉多个读音音节（c -> ce、l -> liu），所以按槽跨度消费读音，而不是
// 逐下标一一对应：一个槽的读音音节数由「首字母与该槽相同」的连续音节决定，展开后仍只
// 对应原来那一个字母。
std::string QuanpinDisplayAtWinningSlots(const std::string &raw_input, const quanpin::Segments &reading)
{
    const auto slots = quanpin::build_fault_slots(raw_input);
    if (slots.empty() || reading.empty())
    {
        return {};
    }
    std::string cased;
    cased.reserve(raw_input.size());
    for (const char ch : raw_input)
    {
        if (ch != '\'')
        {
            cased.push_back(ch);
        }
    }
    std::string display;
    display.reserve(cased.size() + slots.size());
    size_t consumed = 0;
    size_t read_index = 0;
    for (size_t i = 0; i < slots.size(); ++i)
    {
        const auto &slot = slots[i];
        const size_t letters = slot.raw_text.size();
        if (consumed + letters > cased.size() || read_index >= reading.size())
        {
            return {};
        }
        if (slot.kind == quanpin::FaultSlotKind::Determining)
        {
            const auto &syllable = reading[read_index];
            // 字面读法直接过；漏字变体（仲裁的 loose scan 允许 yang 读 yan）按同一条
            // 形态约束放行——能从槽原文删一个字母得到。显示串画的是原字母，槽边界
            // 不变，变体只影响这个槽消费几个读音音节（漏字变体仍是一个音节）。
            const bool literal = syllable == slot.base_syllable ||
                                 (syllable.size() == letters && quanpin::canonical_umlaut_spelling(syllable) ==
                                                                    quanpin::canonical_umlaut_spelling(slot.raw_text));
            if (!literal && !quanpin::is_deletion_variant(slot.raw_text, syllable))
            {
                return {};
            }
            ++read_index;
        }
        else if (letters == 1)
        {
            // 展开/纠错只改槽内读音：单字母槽显示用户敲的那个字母。展开后的音节全是
            // 该字母开头的全拼，跨度到「下一个不再以该字母开头」为止；至少消费一个。
            const char initial = slot.raw_text.front();
            do
            {
                if (reading[read_index].empty() || reading[read_index].front() != initial)
                {
                    return {};
                }
                ++read_index;
            } while (read_index < reading.size() && reading[read_index].front() == initial &&
                     reading[read_index].size() > 1 && i + 1 < slots.size() &&
                     slots[i + 1].kind != quanpin::FaultSlotKind::Determining &&
                     slots[i + 1].raw_text.front() == initial);
        }
        else
        {
            // 多字母非法槽：读音与原字母差一个字（漏/多字纠正）就对不上了。
            if (letters != reading[read_index].size())
            {
                return {};
            }
            ++read_index;
        }
        if (i > 0)
        {
            display.push_back('\'');
        }
        display.append(cased, consumed, letters);
        consumed += letters;
    }
    if (consumed != cased.size() || read_index != reading.size() || display.empty())
    {
        return {};
    }
    return display;
}

// 长句容错仲裁（方案 C）。字面贪心切分对 14 音节带错长句切出 shu'r'fa / c / l 这类
// 「每段都有解释」的槽位，k-best 纠错被 3 边预算卡死返回空，切分层没有任何含正确
// 读法的候选。这里把槽位图交给词格：合法槽固定读音（走缓存的普通跨度查询），单字母
// 槽由词库区间扫描现算简拼展开候选（行键在该槽位上以同首字母开头，键与字面不同的
// 部分就是展开出的全拼），Fault 槽用纠错表目标作前缀扫描。每个跨度一次 SQL、行数
// 有界（beam 由 decode_fault_lattice 承担），候选集合全部来自词库真实命中。
// 裁决：decode_fault_lattice 只看 kenlm（octagram 禁令），路径分扣手误代价——纠错表
// 目标按 kAutocorrectWeightToLog、简拼展开按 kJianpinExpandPenaltyLog 折算。
// 字面切分含非法槽、词格解不出普通路径，原读法没有分可比，胜出读音直接接管；
// 用户在原串上的调频记录不拦（原串键不是词库键，调频写不上去）。
std::vector<WordItem> QuanpinDictionary::arbitrate_fault_slots(const std::string &raw_input,
                                                               const unsigned autocorrect_types,
                                                               std::vector<WordItem> result,
                                                               quanpin::Segments &winning_segments,
                                                               std::string &winning_display)
{
    winning_segments.clear();
    winning_display.clear();
    const auto slots = quanpin::build_fault_slots(raw_input);
    if (!quanpin::fault_slots_eligible(slots, autocorrect_types))
    {
        return result;
    }

    quanpin::WordLatticeOptions options;
    // 与 lattice_best_path 同参：不带模糊音，裁决只认敲定的读音。跨度行数与 n-best
    // 收窄：这条解码只为选出胜出读音，不供展示；每键前缀都要跑一遍，查询量必须
    // 比主词格小一档（10-20 任务性能预算：单次增量 ≤2× 长句解码耗时）。
    options.span_limit = 16;
    options.nbest = 3;
    const auto lookup = lattice_lookup(options.span_limit, false);

    const size_t slot_count = slots.size();
    constexpr size_t kMaxFaultSpanSlots = 5;
    // 一个跨度至多盖住两个可展开槽：样例（r、c、l 各自独立）够了；更多可展开槽的
    // 跨度组合面指数涨，有界放弃。
    constexpr size_t kMaxExpandableSlotsPerSpan = 2;
    constexpr size_t kMaxFaultTargetScans = 4;
    // 字面槽变体扫描（漏字母：ti'yang -> ti'yan）每跨度至多几个。
    constexpr size_t kMaxLooseDeterminingScans = 2;
    // 跨度 [start, end) 的字面切段（槽 raw_text），查表名与精确跨度都用它。
    const auto span_pieces = [&slots](const size_t start, const size_t end) {
        quanpin::Segments pieces;
        pieces.reserve(end - start);
        for (size_t i = start; i < end; ++i)
        {
            pieces.push_back(slots[i].raw_text);
        }
        return pieces;
    };

    std::vector<std::vector<quanpin::FaultLatticeEdge>> edges(slot_count);
    for (size_t start = 0; start < slot_count; ++start)
    {
        const size_t max_end = (std::min)(slot_count, start + kMaxFaultSpanSlots);
        for (size_t end = start + 1; end <= max_end; ++end)
        {
            size_t first_expandable = end;
            size_t expandable = 0;
            for (size_t i = start; i < end; ++i)
            {
                if (slots[i].kind != quanpin::FaultSlotKind::Determining)
                {
                    if (first_expandable == end)
                    {
                        first_expandable = i;
                    }
                    ++expandable;
                }
            }
            if (expandable > kMaxExpandableSlotsPerSpan)
            {
                continue;
            }

            // 展开跨度的扫描定界：行键 = 各槽读音用 ' 连接，第一个可展开槽之前的
            // Determining 槽逐字固定，可展开槽的读音以槽首字母开头（简拼展开）或等于
            // 纠错目标（Fault 槽）——所以扫描下界取「固定头部 + 第一个可展开槽读法的
            // 完整前缀」，上界把下界末字母 +1。首个可展开槽之后的槽不进扫描前缀
            // （前面槽的展开会改变它们的键内位置），由解析行键后的逐槽核对兜住。
            // 注意不能把字面段直接接进上界（shu'r'fa 的展开键 shu'ru'fa 落在
            // [shu'r, shu's) 而不在 [shu'r'fa, …) 内）。
            const std::string raw_key = [&] {
                std::string key;
                for (size_t i = start; i < end; ++i)
                {
                    if (i > start)
                    {
                        key.push_back('\'');
                    }
                    key += slots[i].raw_text;
                }
                return key;
            }();
            // 表按跨度槽数 + 首槽首字母选；raw_text 段落数与槽数一致。
            const std::string table = quanpin::build_table_name(span_pieces(start, end));

            // 去重同一词条：不同读音键命中的同一行只留罚得最少的那份。
            std::unordered_map<std::string, quanpin::FaultLatticeEdge> best_edges;
            if (expandable == 0)
            {
                // 全 Determining：无展开读音，走缓存的普通精确跨度查询。ü 归一后的键
                // 可能与字面差一个别名写法，那正是词库存的写法，不逐槽核对。
                for (auto &row : lookup(span_pieces(start, end)))
                {
                    quanpin::FaultLatticeEdge edge;
                    edge.start = start;
                    edge.end = end;
                    edge.word = row.value;
                    edge.key = row.key.empty() ? raw_key : row.key;
                    edge.weight = row.weight;
                    edge.penalty = row.penalty;
                    best_edges[edge.word] = std::move(edge);
                }
            }
            else
            {
                // 扫描前缀集合：SingleInitial 槽一个前缀（槽首字母），Fault 槽每个
                // 纠错目标一个（各有界）。
                std::string head;
                for (size_t i = start; i < first_expandable; ++i)
                {
                    if (i > start)
                    {
                        head.push_back('\'');
                    }
                    head += slots[i].raw_text;
                }
                if (first_expandable > start)
                {
                    head.push_back('\'');
                }
                std::vector<std::string> scan_prefixes;
                const auto &slot = slots[first_expandable];
                if (slot.kind == quanpin::FaultSlotKind::SingleInitial)
                {
                    scan_prefixes.push_back(head + slot.raw_text.front());
                }
                else
                {
                    for (const auto &target : quanpin::fault_slot_correction_targets(slot.raw_text, autocorrect_types))
                    {
                        scan_prefixes.push_back(head + target.first);
                        if (scan_prefixes.size() >= kMaxFaultTargetScans)
                        {
                            break;
                        }
                    }
                }

                for (const auto &scan_prefix : scan_prefixes)
                {
                    std::string upper = scan_prefix;
                    // 末字母 +1 作开区间上界；前缀末位必是字母。
                    upper.back() = static_cast<char>(upper.back() + 1);
                    const auto keyed = quanpin::query_key_range_keyed(db_, statement_cache_, table, scan_prefix, upper,
                                                                      options.span_limit);
                    for (const auto &row : keyed)
                    {
                        const auto syllables = quanpin::split_segments(row.key);
                        if (syllables.size() != end - start)
                        {
                            continue;
                        }
                        double penalty = 0.0;
                        bool valid = true;
                        for (size_t i = start; i < end && valid; ++i)
                        {
                            const auto &slot = slots[i];
                            const auto &reading = syllables[i - start];
                            switch (slot.kind)
                            {
                            case quanpin::FaultSlotKind::Determining:
                                // 前面槽的展开会移动该槽的键位置，只有逐槽等于字面
                                // （ü 归一后）才不是跨边界重切。
                                if (quanpin::canonical_umlaut_spelling(reading) !=
                                    quanpin::canonical_umlaut_spelling(slot.base_syllable))
                                {
                                    valid = false;
                                }
                                break;
                            case quanpin::FaultSlotKind::SingleInitial:
                                if (reading != slot.raw_text)
                                {
                                    penalty += kJianpinExpandPenaltyLog;
                                }
                                break;
                            case quanpin::FaultSlotKind::Fault: {
                                const auto targets =
                                    quanpin::fault_slot_correction_targets(slot.raw_text, autocorrect_types);
                                const auto found = std::find_if(targets.begin(), targets.end(), [&](const auto &entry) {
                                    return entry.first == reading;
                                });
                                if (found == targets.end())
                                {
                                    valid = false;
                                }
                                else
                                {
                                    penalty += static_cast<double>(found->second) * kAutocorrectWeightToLog;
                                }
                                break;
                            }
                            }
                        }
                        if (!valid)
                        {
                            continue;
                        }
                        auto &slot_edge = best_edges[row.value];
                        const double candidate_score = static_cast<double>(row.weight) * std::pow(10.0, -penalty);
                        const double current_score =
                            static_cast<double>(slot_edge.weight) * std::pow(10.0, -slot_edge.penalty);
                        if (slot_edge.word.empty() || candidate_score > current_score)
                        {
                            quanpin::FaultLatticeEdge edge;
                            edge.start = start;
                            edge.end = end;
                            edge.word = row.value;
                            edge.key = row.key;
                            edge.weight = row.weight;
                            edge.penalty = penalty;
                            slot_edge = std::move(edge);
                        }
                    }
                }
            }
            for (auto &[value, edge] : best_edges)
            {
                (void)value;
                edges[start].push_back(std::move(edge));
            }
            best_edges.clear();

            // 字面槽的容错变体扫描：跨度内某个 Determining 槽读成同首字母的别的合法
            // 音节（ti'yang 的 yang 漏了 g -> ti'yan 体验）。这类槽字面切分合法，k-best
            // 的漏字纠错对它们无能为力（整串走不进纠错闸），却正是长句里第二类手误。
            // 扫描前缀 = 前面全部字面槽 + 该槽首字母，只有前面槽全部 Determining 时才
            // 定得下来（展开槽之后的键位置会漂移）；每跨度至多两个，行数由 span_limit
            // 截断。变体读法按漏字代价计罚（kAutocorrectDeletionWeight，与合法输入
            // 纠错的漏字同档），展开槽与变体槽不同时出现在一个扫描里。
            size_t loose_scans = 0;
            for (size_t i = start + 1; i < end && loose_scans < kMaxLooseDeterminingScans; ++i)
            {
                if (slots[i].kind != quanpin::FaultSlotKind::Determining)
                {
                    continue;
                }
                bool prefix_determined = true;
                for (size_t j = start; j < i; ++j)
                {
                    if (slots[j].kind != quanpin::FaultSlotKind::Determining)
                    {
                        prefix_determined = false;
                        break;
                    }
                }
                if (!prefix_determined)
                {
                    continue;
                }
                std::string loose_prefix;
                for (size_t j = start; j < i; ++j)
                {
                    if (j > start)
                    {
                        loose_prefix.push_back('\'');
                    }
                    loose_prefix += slots[j].raw_text;
                }
                // i == start（跨度首槽做变体）时前面没有字面槽，前缀直接是槽首字母；
                // 不能无条件 push '\''，否则前缀变成 "'s"，扫描区间会覆盖所有 s 开头的键。
                if (i > start)
                {
                    loose_prefix.push_back('\'');
                }
                loose_prefix.push_back(slots[i].raw_text.front());
                std::string loose_upper = loose_prefix;
                loose_upper.back() = static_cast<char>(loose_upper.back() + 1);
                ++loose_scans;
                for (const auto &row : quanpin::query_key_range_keyed(db_, statement_cache_, table, loose_prefix,
                                                                      loose_upper, options.span_limit))
                {
                    const auto syllables = quanpin::split_segments(row.key);
                    if (syllables.size() != end - start)
                    {
                        continue;
                    }
                    double penalty = 0.0;
                    bool valid = true;
                    for (size_t j = start; j < end && valid; ++j)
                    {
                        const auto &slot = slots[j];
                        const auto &reading = syllables[j - start];
                        if (j == i)
                        {
                            // 漏字变体形态约束：字面读法不罚；变体必须能从槽原文删
                            // 一个字母得到（shu -> sh/su、yang -> yan/yag）。前缀区间
                            // 扫描会扫进 se/si 这类同首字母的无关音节，只按首字母与
                            // 长度把关挡不住，删一字母可得（双指针子序列）才是漏字的形态。
                            if (reading == quanpin::canonical_umlaut_spelling(slot.base_syllable))
                            {
                                continue;
                            }
                            if (!quanpin::is_deletion_variant(slot.raw_text, reading))
                            {
                                valid = false;
                                break;
                            }
                            penalty +=
                                static_cast<double>(quanpin::kAutocorrectDeletionWeight) * kAutocorrectWeightToLog;
                            continue;
                        }
                        if (quanpin::canonical_umlaut_spelling(reading) !=
                            quanpin::canonical_umlaut_spelling(slot.base_syllable))
                        {
                            valid = false;
                        }
                    }
                    if (!valid)
                    {
                        continue;
                    }
                    auto &slot_edge = best_edges[row.value];
                    const double candidate_score = static_cast<double>(row.weight) * std::pow(10.0, -penalty);
                    const double current_score =
                        static_cast<double>(slot_edge.weight) * std::pow(10.0, -slot_edge.penalty);
                    if (slot_edge.word.empty() || candidate_score > current_score)
                    {
                        quanpin::FaultLatticeEdge edge;
                        edge.start = start;
                        edge.end = end;
                        edge.word = row.value;
                        edge.key = row.key;
                        edge.weight = row.weight;
                        edge.penalty = penalty;
                        slot_edge = std::move(edge);
                    }
                }
            }
            for (auto &[value, edge] : best_edges)
            {
                (void)value;
                edges[start].push_back(std::move(edge));
            }
        }
    }

    const auto paths = quanpin::decode_fault_lattice(slot_count, edges, options);
    if (paths.empty())
    {
        return result;
    }
    // paths 已按「路径分 - 手误代价」排好；胜出读音的键就是实际读法（含展开与纠错目标）。
    const quanpin::Segments winner_segments = quanpin::split_segments(paths.front().key);
    if (winner_segments.empty() || !quanpin::has_only_complete_pinyin_segments(winner_segments))
    {
        return result;
    }

    const std::string winner_key = quanpin::join_segments(winner_segments);
    std::vector<WordItem> corrected = query_series(raw_input, winner_key, winner_segments);
    if (corrected.empty())
    {
        return result;
    }
    // 与 arbitrate_legal_corrections 同判据打纠错标：读音字母不同于敲的字母才标。
    const std::string typed_letters = fold_autocorrect_letters(raw_input);
    const std::string corrected_letters = fold_autocorrect_letters(winner_key);
    // 胜出读音只把单字母槽展开、合法音节原样保留时，这次改写是简拼本身，不是拼写纠错，
    // 候选窗不显示纠正标记。纠错标记本身保留，预编辑与排序的分支判断照旧。
    const bool pure_jianpin = quanpin::fault_winner_is_pure_jianpin(slots, winner_segments);
    if (corrected_letters != typed_letters)
    {
        for (auto &item : corrected)
        {
            if (item.corrected_from.empty() && fold_autocorrect_letters(item.pinyin) == corrected_letters)
            {
                item.corrected_from = typed_letters;
                item.jianpin_expansion = pure_jianpin;
            }
        }
    }

    winning_segments = winner_segments;
    winning_display = QuanpinDisplayAtWinningSlots(raw_input, winner_segments);
    // 胜出读音的整键块领衔，原字面候选紧随其后（纠错可能误判，原候选留在手边）。
    std::vector<WordItem> winner_full;
    std::vector<WordItem> winner_prefix;
    for (auto &item : corrected)
    {
        (reads_full_key(item, winner_key) ? winner_full : winner_prefix).push_back(std::move(item));
    }
    if (winner_full.empty())
    {
        winner_full.swap(winner_prefix);
    }
    std::vector<WordItem> merged;
    if (!winner_full.empty())
    {
        merged.push_back(winner_full.front());
    }
    append_unique_words(merged, winner_full);
    append_unique_words(merged, result);
    append_unique_words(merged, winner_prefix);
    return merged;
}

std::optional<quanpin::LatticePath> QuanpinDictionary::lattice_best_path(const quanpin::Segments &cut)
{
    if (cut.empty() || !quanpin::has_only_complete_pinyin_segments(cut))
    {
        return std::nullopt;
    }
    const std::string cache_key = quanpin::join_segments(cut);
    if (const auto *cached = lattice_best_path_cache_.find(cache_key))
    {
        return *cached;
    }
    // 仲裁回到只用 kenlm：切分/纠错裁决不再让 octagram 参与。搭配项是当前同音/切分被带偏的
    // 放大器之一，而 librime 的切分器也不由 grammar 驱动（见 design D1）。
    quanpin::WordLatticeOptions lattice_options;
    // 不带模糊音：这个分用来裁决切分与纠错，模糊读音不参与投票。
    // 带上它，字面读法会借模糊读音的分压过纠错（jiuzheeyang 的「就这恶言」压过「就这样」）。
    const auto lookup = lattice_lookup(lattice_options.span_limit, false);
    auto cut_paths = quanpin::decode_word_lattice(cut, lookup, lattice_options);
    std::optional<quanpin::LatticePath> best;
    if (!cut_paths.empty())
    {
        best = std::move(cut_paths.front());
    }
    lattice_best_path_cache_.insert(cache_key, best);
    return best;
}

// 用户在这个读音键上有过调频或造词记录。只在边际已达标、要决定是否接管时才查，
// 不给每次按键加一次日志查询。
bool QuanpinDictionary::user_prefers_reading(const std::string &key)
{
    return user_dictionary::has_user_upsert_for_key(
        metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)),
        user_dictionary::DictionaryKind::Pinyin, key);
}

std::vector<WordItem> QuanpinDictionary::append_sparse_pinyin_fallbacks(const quanpin::Segments &segments,
                                                                        std::vector<WordItem> result)
{
    for (const auto &fallback_segments : quanpin::sparse_pinyin_fallback_segments(segments))
    {
        if (fallback_segments.empty())
        {
            continue;
        }

        const std::string fallback_segmentation = quanpin::join_segments(fallback_segments);
        const std::string fallback_input = remove_delimiters(fallback_segmentation);
        const auto fallback_result = query_single_path(fallback_input, fallback_segmentation, fallback_segments);
        append_unique_words(result, fallback_result);
    }
    return result;
}

void QuanpinDictionary::append_unique_words(std::vector<WordItem> &result, const std::vector<WordItem> &extra)
{
    // 两边都是整串查询结果，未截断时各有成百上千条，逐条线性比对会在一次按键里做上百万次字符串比较。
    // 先按最终大小预留，push_back 不再搬动元素，集合里的 string_view 在整个合并期间都有效。
    result.reserve(result.size() + extra.size());
    std::unordered_set<std::string_view> seen;
    seen.reserve(result.size() + extra.size());
    for (const auto &existing : result)
    {
        seen.insert(existing.word);
    }
    for (const auto &item : extra)
    {
        if (seen.count(item.word) == 0)
        {
            result.push_back(item);
            seen.insert(result.back().word);
        }
    }
}

void QuanpinDictionary::mark_autocorrect_candidates(std::vector<WordItem> &candidates, const std::string &raw_input)
{
    // A candidate comes from a corrected interpretation exactly when its code
    // letters equal any correction cut's letters (primary or ranked
    // alternative) while those differ from the typed letters. The letters-only
    // comparison alone would also sweep up prefix candidates (keneng -> ke,
    // single-letter jianpin expansions) that the user spelled correctly; both
    // rules together keep those unmarked. The ü-style alias rewrite (nue->nve,
    // jv->ju) is a first-class marking source: it runs in resolve_segments
    // regardless of the autocorrect switches, so an alias-rewritten query marks
    // its candidates with the typed spelling, while a standard spelling exits
    // at the all-equal gate because every set equals the typed letters.
    std::vector<std::string> corrected_letter_sets;
    corrected_letter_sets.reserve(1 + pinyin_alternative_segmentations_.size());
    corrected_letter_sets.push_back(fold_autocorrect_letters(pinyin_segmentation_));
    for (const auto &alternative : pinyin_alternative_segmentations_)
    {
        corrected_letter_sets.push_back(fold_autocorrect_letters(alternative));
    }
    corrected_letter_sets.erase(std::remove_if(corrected_letter_sets.begin(), corrected_letter_sets.end(),
                                               [](const std::string &letters) { return letters.empty(); }),
                                corrected_letter_sets.end());
    const std::string raw_letters = fold_autocorrect_letters(raw_input);
    if (corrected_letter_sets.empty() ||
        std::all_of(corrected_letter_sets.begin(), corrected_letter_sets.end(),
                    [&](const std::string &letters) { return letters == raw_letters; }))
    {
        return;
    }
    for (auto &item : candidates)
    {
        if (!item.corrected_from.empty() || literal_mixed_match(item, raw_input))
        {
            continue;
        }
        const std::string item_letters = fold_autocorrect_letters(item.pinyin);
        // Match only against readings that actually differ from the typed
        // letters. An alternative cut can fold back to exactly raw_letters
        // (letters removed by the fold but rewritten by the cut); matching that
        // set would stamp corrected_from onto a candidate the user spelled
        // correctly. The all-equal gate above only guards the case where EVERY
        // set equals raw_letters, so this per-set filter is needed.
        if (std::any_of(corrected_letter_sets.begin(), corrected_letter_sets.end(),
                        [&](const std::string &letters) { return letters != raw_letters && item_letters == letters; }))
        {
            item.corrected_from = raw_letters;
        }
    }
}

int QuanpinDictionary::create_word(std::string pinyin, std::string word)
{
    pinyin = remove_delimiters(pinyin);
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
    {
        return ERROR_CODE;
    }

    pinyin = quanpin::join_segments(cuts.front());
    const std::string jp = quanpin::segments_to_jianpin(cuts.front());
    if (!do_validate(pinyin, jp, word))
    {
        return ERROR_CODE;
    }

    return store_new_word(pinyin, jp, word, /*permanent=*/false);
}

int QuanpinDictionary::store_new_word(const std::string &pinyin, const std::string &jp, const std::string &word,
                                      bool permanent)
{
    const std::string journal = metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal));
    if (check_data(build_sql_for_checking_word(pinyin, word)))
    {
        // 已经在词库里。亲手造出的词如果还是一个临时自动新词，就地转正。
        if (permanent && user_dictionary::promote_temporary_pinyin_word(
                             metasequoia::path_to_utf8(paths_.dictionary(metasequoia::assets::main_dictionary)),
                             journal, pinyin, word))
        {
            reset_cache();
        }
        return OK;
    }

    const std::int64_t weight =
        permanent ? user_dictionary::kFormalPinyinWordWeight : user_dictionary::kTemporaryPinyinWordWeight;
    if (insert_data(build_sql_for_inserting_word(pinyin, jp, word, weight)) != OK)
    {
        return ERROR_CODE;
    }
    if (permanent)
    {
        (void)user_dictionary::record_user_insert(journal, user_dictionary::DictionaryKind::Pinyin, pinyin, word,
                                                  user_dictionary::kFormalPinyinWordWeight);
    }
    else
    {
        std::int64_t main_weight = user_dictionary::kTemporaryPinyinWordWeight;
        if (!user_dictionary::record_automatic_pinyin_insert(
                journal, pinyin, word, static_cast<std::int64_t>(std::time(nullptr)), &main_weight))
        {
            // 日志写不进就不留这一行：主库里有、日志里没有的词下次装新词库时会无声消失，也永远不会过期。
            (void)delete_data(build_sql_for_deleting_word(pinyin, word));
            return ERROR_CODE;
        }
        // 日志里已是正式词条（主库被重建过、少了这一行）：主库这一行按日志记的正式权重写，不留成临时权重。
        if (main_weight != user_dictionary::kTemporaryPinyinWordWeight)
            (void)update_data(build_sql_for_setting_word_weight(pinyin, word, main_weight));
    }
    reset_cache();
    return OK;
}

int QuanpinDictionary::create_word_from_canonical_pinyin(std::string pinyin, std::string word, bool permanent)
{
    const auto segments = quanpin::split_segments(pinyin);
    const size_t han_count = count_han_chars_for_phrase(word);
    if (segments.empty() || segments.size() != han_count ||
        std::any_of(segments.begin(), segments.end(), [](const std::string &segment) {
            return segment.empty() || !quanpin::is_complete_pinyin_input(segment);
        }))
    {
        return ERROR_CODE;
    }

    pinyin = quanpin::join_segments(segments);
    const std::string jp = quanpin::segments_to_jianpin(segments);
    // 不再走 do_validate：这里的音节边界由调用方（canonical 键）显式给定，上面已按
    // split_segments 校验过段数、逐段完整性，jp 也是每段一字母、长度必然等于字数。
    // do_validate 会先 remove_delimiters 再用贪心 correction 重切，把 qi'e'huan 断成
    // qie'huan（段数 3→2），从而误杀这条合法切分。
    return store_new_word(pinyin, jp, word, permanent);
}

int QuanpinDictionary::update_weight_by_word(std::string word)
{
    return update_weight_by_pinyin_and_word(remove_delimiters(pinyin_segmentation_), std::move(word));
}

int QuanpinDictionary::update_weight_by_pinyin_and_word(std::string pinyin, std::string word)
{
    pinyin = remove_delimiters(pinyin);
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
        return ERROR_CODE;
    auto segments = cuts.front();
    // 别名拼写（nue/lue 等词库不存在的键）不得承载用户调频数据：改写为标准键，
    // 保证权重更新落在标准字典行上（PRD R3）。
    segments = normalize_umlaut_aliases(std::move(segments));
    const size_t han_count = count_han_chars_for_phrase(word);
    if (segments.size() > han_count)
        segments.resize(han_count);
    const std::string normalized = quanpin::join_segments(segments);
    if (update_data(build_sql_for_updating_word(normalized, word)) != OK)
    {
        return ERROR_CODE;
    }
    (void)user_dictionary::record_pinyin_upsert_from_database(
        db_path_, normalized, word, metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)));
    reset_cache();
    return OK;
}

int QuanpinDictionary::delete_by_pinyin_and_word(std::string pinyin, std::string word)
{
    pinyin = remove_delimiters(pinyin);
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
        return ERROR_CODE;
    const std::string normalized = quanpin::join_segments(cuts.front());
    if (!user_dictionary::delete_dictionary_candidate(
            db_path_, metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)),
            user_dictionary::DictionaryKind::Pinyin, normalized, word))
        return ERROR_CODE;
    reset_cache();
    return OK;
}

int QuanpinDictionary::insert_word_to_series_cache(const std::string &pinyin, const std::string &word,
                                                   CandidateSource source)
{
    if (pinyin.empty() || word.empty())
    {
        return ERROR_CODE;
    }

    const auto cuts = cut_for_write(pinyin);
    const std::string segmentation = cuts.empty() ? pinyin : quanpin::join_segments(cuts.front());
    const std::string cache_key = series_cache_key(pinyin, segmentation);
    return insert_word_to_series_cache_key(cache_key, pinyin, word, source);
}

int QuanpinDictionary::insert_word_to_series_cache(const std::string &raw_input, const std::string &segmentation,
                                                   unsigned autocorrect_types, const std::string &word,
                                                   CandidateSource source)
{
    if (raw_input.empty() || word.empty())
    {
        return ERROR_CODE;
    }

    const auto segments =
        resolve_segments(raw_input, segmentation, quanpin::correction_aliases_enabled(autocorrect_types));
    const auto resolution = resolve_series_query(raw_input, segments, autocorrect_types);
    return insert_word_to_series_cache_key(resolution.cache_key, raw_input, word, source);
}

int QuanpinDictionary::insert_word_to_series_cache_key(const std::string &cache_key, const std::string &pinyin,
                                                       const std::string &word, CandidateSource source)
{
    auto list = series_cache_.get(cache_key).value_or(std::vector<WordItem>{});

    const auto exists = std::find_if(list.begin(), list.end(), [&](const WordItem &item) { return item.word == word; });
    if (exists == list.end())
    {
        if (list.empty())
        {
            list.emplace_back(pinyin, word, 1, source);
        }
        else
        {
            list.insert(list.begin() + std::min<size_t>(1, list.size()), WordItem(pinyin, word, 1, source));
        }
    }

    series_cache_.insert(cache_key, list);
    return OK;
}

void QuanpinDictionary::reset_state()
{
    pinyin_sequence_.clear();
    pinyin_segmentation_.clear();
    fault_preedit_with_cases_.clear();
    pinyin_alternative_segmentations_.clear();
    current_candidate_list_.clear();
}

void QuanpinDictionary::reset_cache()
{
    cache_.clear();
    series_cache_.clear();
    segmentation_cache_.clear();
    prefix_miss_cache_.clear();
    lattice_best_path_cache_.clear();
    lattice_span_cache_.clear();
    latin_words_stale_ = true;
}

quanpin::WordLatticeLookup QuanpinDictionary::lattice_lookup(int limit, bool with_fuzzy)
{
    const auto fuzzy = with_fuzzy ? fuzzy_pinyin_ : metasequoia::FuzzyPinyinOptions{};
    if (!char_reading_totals_)
    {
        char_reading_totals_ = quanpin::load_char_reading_totals(db_);
    }
    auto db_lookup = quanpin::make_lattice_db_lookup(db_, statement_cache_, limit, fuzzy, char_reading_totals_);
    // 字母词按跨度里拼起来的字母匹配：ka'lao'k 一样认出 ka'la'o'k 的卡拉OK。表在这里（查询线程上）载好，
    // 按值捕获：这次查询里缓存若被清掉、表被重读，这个查询函数仍用它拿到的那一份。
    auto lookup = [this, latin = latin_words(), db_lookup = std::move(db_lookup)](const quanpin::Segments &span) {
        auto rows = db_lookup(span);
        quanpin::prepend_latin_lexemes(*latin, span, rows);
        return rows;
    };
    return [this, lookup = std::move(lookup), limit, fuzzy](const quanpin::Segments &span) {
        // 超过上限整体清掉，免得一次长时间输入把内存撑大。
        constexpr std::size_t kLatticeSpanCacheLimit = 8192;
        std::string key = quanpin::join_segments(span);
        key.push_back('#');
        key += std::to_string(limit);
        if (fuzzy.rules)
        {
            key += "#f";
        }
        auto found = lattice_span_cache_.find(key);
        if (found == lattice_span_cache_.end())
        {
            if (lattice_span_cache_.size() >= kLatticeSpanCacheLimit)
            {
                lattice_span_cache_.clear();
            }
            found = lattice_span_cache_.emplace(std::move(key), lookup(span)).first;
        }
        return found->second;
    };
}

void QuanpinDictionary::set_fuzzy_pinyin(metasequoia::FuzzyPinyinOptions options)
{
    if (fuzzy_pinyin_.rules == options.rules)
    {
        return;
    }
    fuzzy_pinyin_ = options;
    // 词格跨度、最佳路径分和按它们排出的候选列表都按旧规则算出。规则只在设置页改，
    // 清一次比给每层缓存的键都带上规则简单，也不会让关掉模糊音后读到带模糊行的旧列表。
    reset_cache();
}

void QuanpinDictionary::reset_cache_if_database_changed()
{
    if (db_ == nullptr)
    {
        return;
    }
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db_, "PRAGMA data_version", -1, &statement, nullptr) != SQLITE_OK)
    {
        return;
    }
    if (sqlite3_step(statement) != SQLITE_ROW)
    {
        sqlite3_finalize(statement);
        return;
    }
    const sqlite3_int64 current_version = sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
    if (data_version_ >= 0 && current_version != data_version_)
    {
        reset_cache();
    }
    data_version_ = current_version;
}

std::vector<std::string> QuanpinDictionary::select_data(const std::string &sql_str)
{
    std::vector<std::string> candidate_list;
    if (db_ == nullptr)
    {
        return candidate_list;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return candidate_list;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        candidate_list.push_back(std::string(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 2))));
    }
    sqlite3_finalize(stmt);
    return candidate_list;
}

std::vector<WordItem> QuanpinDictionary::select_complete_data(const std::string &sql_str)
{
    std::vector<WordItem> candidate_list;
    if (db_ == nullptr)
    {
        return candidate_list;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return candidate_list;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        candidate_list.emplace_back(std::string(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0))),
                                    std::string(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 2))),
                                    sqlite3_column_int64(stmt, 3), CandidateSource::Database,
                                    std::string(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0))));
    }
    sqlite3_finalize(stmt);
    return candidate_list;
}

int QuanpinDictionary::check_data(const std::string &sql_str)
{
    if (db_ == nullptr)
    {
        return false;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return false;
    }

    const bool exists = sqlite3_step(stmt) == SQLITE_ROW;
    sqlite3_finalize(stmt);
    return exists;
}

int QuanpinDictionary::insert_data(const std::string &sql_str)
{
    if (db_ == nullptr)
    {
        return ERROR_CODE;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return ERROR_CODE;
    }
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? OK : ERROR_CODE;
}

int QuanpinDictionary::update_data(const std::string &sql_str)
{
    if (db_ == nullptr)
    {
        return ERROR_CODE;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return ERROR_CODE;
    }
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? OK : ERROR_CODE;
}

int QuanpinDictionary::delete_data(const std::string &sql_str)
{
    if (db_ == nullptr)
    {
        return ERROR_CODE;
    }

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql_str.c_str(), -1, &stmt, 0) != SQLITE_OK)
    {
        (void)0;
        return ERROR_CODE;
    }
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? OK : ERROR_CODE;
}

std::string QuanpinDictionary::build_sql_for_creating_word(const std::string &pinyin)
{
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
    {
        return "";
    }

    std::string sql;
    for (size_t i = 1; i <= cuts.front().size(); ++i)
    {
        std::vector<std::string> partial(cuts.front().begin(), cuts.front().begin() + i);
        const std::string key = quanpin::join_segments(partial);
        const std::string table = quanpin::build_table_name(partial);
        const std::string each =
            fmt::format("select * from(select * from {} where key = '{}' order by weight desc)", table, key);
        sql = sql.empty() ? each : each + " union all " + sql;
    }
    return sql;
}

std::string QuanpinDictionary::build_sql_for_checking_word(const std::string &key, const std::string &value)
{
    const auto cuts = cut_for_write(key);
    if (cuts.empty())
    {
        return "";
    }
    const std::string table = quanpin::build_table_name(cuts.front());
    return fmt::format("select 1 from {} where key = '{}' and value = '{}';", table, escape_sql_text(key),
                       escape_sql_text(value));
}

std::string QuanpinDictionary::build_sql_for_inserting_word(const std::string &key, const std::string &jp,
                                                            const std::string &value, std::int64_t weight)
{
    const auto cuts = cut_for_write(key);
    if (cuts.empty())
    {
        return "";
    }
    const std::string table = quanpin::build_table_name(cuts.front());
    return fmt::format("insert into {} (key, jp, value, weight) values ('{}', '{}', '{}', '{}');", table,
                       escape_sql_text(key), escape_sql_text(jp), escape_sql_text(value), weight);
}

std::string QuanpinDictionary::build_sql_for_setting_word_weight(const std::string &key, const std::string &value,
                                                                 std::int64_t weight)
{
    const auto cuts = cut_for_write(key);
    if (cuts.empty())
    {
        return "";
    }
    const std::string table = quanpin::build_table_name(cuts.front());
    return fmt::format("update {} set weight = {} where key = '{}' and value = '{}';", table, weight,
                       escape_sql_text(key), escape_sql_text(value));
}

std::string QuanpinDictionary::build_sql_for_updating_word(const std::string &word)
{
    return build_sql_for_updating_word(remove_delimiters(pinyin_segmentation_), word);
}

std::string QuanpinDictionary::build_sql_for_updating_word(std::string pinyin, const std::string &word)
{
    pinyin = remove_delimiters(pinyin);
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
    {
        return "";
    }

    size_t han_cnt = count_han_chars_for_phrase(word);
    auto segments = cuts.front();
    if (segments.size() > han_cnt)
    {
        segments.resize(han_cnt);
    }

    pinyin = quanpin::join_segments(segments);
    const std::string jp = quanpin::segments_to_jianpin(segments);
    if (!do_validate(pinyin, jp, word))
    {
        return "";
    }

    const std::string table = quanpin::build_table_name(segments);
    return fmt::format("update {0} set weight = ( select MAX(weight) + 1 from {0} AS sub where sub.key = '{1}') "
                       "where key = '{1}' and value = '{2}';",
                       table, escape_sql_text(pinyin), escape_sql_text(word));
}

std::string QuanpinDictionary::build_sql_for_deleting_word(std::string pinyin, const std::string &word)
{
    pinyin = remove_delimiters(pinyin);
    const auto cuts = cut_for_write(pinyin);
    if (cuts.empty())
    {
        return "";
    }

    const std::string normalized = quanpin::join_segments(cuts.front());
    const std::string jp = quanpin::segments_to_jianpin(cuts.front());
    if (!do_validate(normalized, jp, word))
    {
        return "";
    }

    return fmt::format("delete from {} where key = '{}' and value = '{}';", quanpin::build_table_name(cuts.front()),
                       escape_sql_text(normalized), escape_sql_text(word));
}

bool QuanpinDictionary::do_validate(const std::string &key, const std::string &jp, const std::string &value)
{
    const std::string pure_key = remove_delimiters(key);
    if (pure_key.empty())
    {
        return false;
    }

    const size_t han_count = count_han_chars_for_phrase(value);
    if (jp.size() != han_count)
    {
        return false;
    }

    const auto cuts = cut_for_write(pure_key);
    if (cuts.empty())
    {
        return false;
    }

    return cuts.front().size() == han_count;
}

std::vector<WordItem> QuanpinDictionary::fuzzy_candidates(const std::string &segmentation,
                                                          metasequoia::FuzzyPinyinOptions options)
{
    std::vector<WordItem> result;
    if (!options.rules || !db_)
        return result;
    reset_cache_if_database_changed();
    const auto cache_key = "fuzzy:" + std::to_string(options.rules) + ":" + segmentation;
    if (const auto *cached = series_cache_.find(cache_key))
        return *cached;
    const auto segments = quanpin::split_segments(segmentation);
    std::size_t budget = 128;
    for (std::size_t count = segments.size(); count > 0 && budget > 1; --count)
    {
        const quanpin::Segments prefix(segments.begin(), segments.begin() + count);
        const auto paths = quanpin::fuzzy_segmentations(prefix, options, std::min<std::size_t>(64, budget));
        if (paths.empty())
            continue;
        budget -= paths.size();
        const auto rows = quanpin::query_exact_segmentations_keyed_flat(paths, db_, statement_cache_, 128);
        for (const auto &row : rows)
        {
            WordItem item(quanpin::join_segments(prefix), row.value, row.weight, CandidateSource::Database, row.key);
            item.fuzzy = true;
            result.push_back(std::move(item));
        }
    }
    series_cache_.insert(cache_key, result);
    return result;
}

std::vector<WordItem> QuanpinDictionary::query(const std::string &raw_input, const std::string &segmentation,
                                               unsigned autocorrect, metasequoia::FuzzyPinyinOptions fuzzy)
{
    // 词格要按同一套规则收模糊读音，先于 query_exact 下发。
    set_fuzzy_pinyin(fuzzy);
    // 写回路径随后按这次查询的切分重切（cut_for_write），状态要和查询一致。
    correction_aliases_enabled_ = quanpin::correction_aliases_enabled(autocorrect);
    auto result = query_exact(raw_input, segmentation, autocorrect);
    if (fuzzy.rules && !raw_input.empty())
    {
        // Keep ordinary cache slots free of preference-specific candidates.
        const auto typed =
            segmentation.empty()
                ? quanpin::join_segments(resolve_segments(raw_input, segmentation, correction_aliases_enabled_))
                : segmentation;
        // Specificity is how many typed letters a candidate accounts for, not the raw
        // length of its stored key: alternative cuts ("xi'e" for "xie", "you'di'an"
        // for "you'dian") and fuzzy variants carry apostrophes, so comparing pinyin
        // size() verbatim lifted rarer re-segmentations above the exact reading.
        const auto matched_letters = [](const WordItem &item) {
            size_t letters = 0;
            for (const char ch : item.pinyin)
            {
                letters += ch != '\'';
            }
            return letters;
        };
        result = quanpin::merge_fuzzy_candidates(std::move(result), fuzzy_candidates(typed, fuzzy), matched_letters);
    }
    // Labeling runs after every mutation (including the fuzzy merge) so the
    // returned list and the published candidate list always agree.
    if (fuzzy.rules)
        keep_literal_mixed_words_first(result, raw_input);
    mark_autocorrect_candidates(result, raw_input);
    if (!raw_input.empty())
    {
        const auto segments = resolve_segments(raw_input, segmentation, correction_aliases_enabled_);
        const std::string code = segmentation.empty() ? quanpin::join_segments(segments) : segmentation;
        insert_latin_words(result, raw_input, code);
    }
    current_candidate_list_ = result;
    return result;
}

std::shared_ptr<const quanpin::LatinWords> QuanpinDictionary::latin_words()
{
    auto refreshed =
        quanpin::refresh_latin_words(latin_words_, latin_words_stale_, latin_words_version_, db_, statement_cache_);
    // 字母词真换了（设置页加、改、删了词）：词格按跨度、按切分缓存的结果里还是旧的字母词，一并清掉。
    // 没走 reset_cache 的查询路径（缓存没命中）也就不会拿旧跨度组句。两份缓存都只在查找时读、读完即用，
    // 这里清不会撞上正在用的条目。
    if (latin_words_ && refreshed != latin_words_)
    {
        lattice_span_cache_.clear();
        lattice_best_path_cache_.clear();
    }
    latin_words_ = std::move(refreshed);
    return latin_words_;
}

void QuanpinDictionary::insert_latin_words(std::vector<WordItem> &result, const std::string &raw_input,
                                           const std::string &code_for_selection)
{
    const std::string code = quanpin::latin_code(raw_input);
    if (code.size() < quanpin::kLatinWordMinimumCode)
        return;
    const auto latin = latin_words();
    if (latin->empty())
        return;
    const auto completions = code.size() >= quanpin::kLatinWordMinimumCompletionCode
                                 ? latin->completions(code, quanpin::kLatinWordCompletionLimit)
                                 : std::vector<const quanpin::LatinWord *>{};
    quanpin::insert_latin_candidates(result, latin->exact(code), completions, code_for_selection, code_for_selection);
}
