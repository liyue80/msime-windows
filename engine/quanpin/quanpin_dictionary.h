#pragma once
#include "../core/runtime_paths.h"
#include "../core/data_path.h"
#include "../contracts/assets/assets.h"

#include "../common/cache.h"
#include "../core/key_event.h"
#include "../core/word_item.h"
#include "latin_words.h"
#include "quanpin_query.h"
#include "../core/fuzzy_pinyin_options.h"
#include <sqlite3.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <optional>

// Result of the autocorrect k-best search for one query: the primary corrected
// segmentation plus the ranked alternative readings. Purely a function of
// (raw_input, segmentation, autocorrect_types) and the static correction tables
// -- independent of dictionary contents -- so it is safe to memoize without
// tying it to the database-version invalidation the other caches use.
struct SeriesQueryResolution
{
    std::string segmentation;
    std::string cache_key;
    quanpin::Segments corrected_segments;
    // Alternative k-best readings that share the primary cut's edit cost (same
    // corrected-edge count and summed weight). These are genuinely ambiguous
    // among equally-likely corrections, so they frequency-compete with the
    // primary in merge_alternative_segmentations (the uanli -> {quan,cuan,...}
    // disambiguation). Empty when the primary reading is unique at its cost.
    std::vector<quanpin::Segments> alternative_corrected_cuts;
    // Readings that are strictly costlier than the primary (e.g. a neighbor
    // reading gau -> gai, weight 13, when the primary is the transposition
    // gau -> gua, weight 10). They stay visible but must never outrank the
    // cheaper tier by dictionary frequency, so they are appended after the
    // primary tier rather than merged into it. 例外是词格整句打分：只由结构性手误
    // （换位、漏字、多字）构成的贵档读法，语言模型分扣掉手误代价后明显胜出时可以领衔
    // （shiideya：多字的「是的呀」胜过换位的「是爹呀」）。
    std::vector<quanpin::Segments> costlier_corrected_cuts;
    // 纠错表权重之和（AutocorrectCut::weight）：主切所在档一个，贵档逐条一个，
    // 与 costlier_corrected_cuts 平行。整句打分时换算成手误代价。
    int corrected_weight = 0;
    std::vector<int> costlier_weights;
    // 合法输入上的手误读法（quanpin::legal_input_correction_cuts）。主切仍是
    // 用户敲出的合法切分，这些读法与它按整句打分争领衔，见 arbitrate_legal_corrections。
    std::vector<quanpin::AutocorrectCut> legal_corrected_cuts;
    bool corrected_input = false;
    // 容错槽位仲裁胜出时的分段显示（大小写原样，槽界插分隔符）。随 resolution 缓存复用：
    // series_cache_ 命中的重复查询不会重跑仲裁，靠它把显示带回来。
    std::string fault_preedit;
};

class QuanpinDictionary
{
  public:
    static const int OK = 0;
    static const int ERROR_CODE = -1;

    explicit QuanpinDictionary(std::string db_path = {},
                               metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    ~QuanpinDictionary();

    // Autocorrection is gated by a quanpin::kAutocorrect* type mask (0 = off).
    std::vector<WordItem> query(const std::string &raw_input, const std::string &segmentation = "",
                                unsigned autocorrect_types = 0, metasequoia::FuzzyPinyinOptions fuzzy = {});
    std::vector<WordItem> fuzzy_candidates(const std::string &segmentation, metasequoia::FuzzyPinyinOptions options);
    // 只判断 expand_initial_candidates 的前置条件，不查库；库里恰好只有 24 条时它仍会展开失败。
    static bool can_expand_initial_candidates(const std::string &code, const std::vector<WordItem> &candidates);
    bool expand_initial_candidates(const std::string &code, std::vector<WordItem> &candidates);
    std::optional<WordItem> find_candidate(const std::string &key, const std::string &value);
    int handleVkCode(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch = 0);

    int create_word(std::string pinyin, std::string word);
    // permanent 为 true 表示用户在造词模式里亲手造的词：直接以正式权重入库、不参与 30 天过期；
    // 默认按自动新词处理，先临时保留，第二次选用才转正。
    int create_word_from_canonical_pinyin(std::string pinyin, std::string word, bool permanent = false);
    int update_weight_by_word(std::string word);
    int update_weight_by_pinyin_and_word(std::string pinyin, std::string word);
    int delete_by_pinyin_and_word(std::string pinyin, std::string word);
    int insert_word_to_series_cache(const std::string &pinyin, const std::string &word, CandidateSource source);
    int insert_word_to_series_cache(const std::string &raw_input, const std::string &segmentation,
                                    unsigned autocorrect_types, const std::string &word, CandidateSource source);

    void reset_state();
    void reset_cache();
    const std::string &get_pinyin_sequence() const
    {
        return pinyin_sequence_;
    }

    const std::string &get_pinyin_segmentation() const
    {
        return pinyin_segmentation_;
    }

    // 容错仲裁选中读音后的分段显示（大小写原样）。空表示没有容错布局，调用方照旧重建。
    const std::string &fault_segmentation_with_cases() const
    {
        return fault_preedit_with_cases_;
    }

    const std::vector<WordItem> &get_current_candidate_list() const
    {
        return current_candidate_list_;
    }

  private:
    std::vector<WordItem> query_exact(const std::string &raw_input, const std::string &segmentation,
                                      unsigned autocorrect_types);
    std::vector<WordItem> query_series(const std::string &raw_input, const std::string &segmentation,
                                       const quanpin::Segments &segments);
    std::vector<WordItem> query_single_path(const std::string &raw_input, const std::string &segmentation,
                                            const quanpin::Segments &segments);
    std::vector<WordItem> query_prefix_path(const std::string &raw_input, const std::string &segmentation,
                                            const quanpin::Segments &segments);
    quanpin::Segments resolve_segments(const std::string &raw_input, const std::string &segmentation,
                                       bool include_correction_aliases);
    quanpin::Segments get_or_compute_segments(const std::string &raw_input, bool include_correction_aliases);
    std::vector<WordItem> query_database(const quanpin::Segments &segments, const std::string &segmentation);
    std::vector<WordItem> query_initial(const std::string &code, int limit);
    std::vector<WordItem> append_sparse_pinyin_fallbacks(const quanpin::Segments &segments,
                                                         std::vector<WordItem> result);
    std::vector<WordItem> merge_alternative_segmentations(
        const std::string &raw_input, const std::string &primary_segmentation,
        const quanpin::Segments &primary_segments, const std::vector<quanpin::Segments> &alternative_segmentations,
        std::vector<WordItem> result);
    std::vector<WordItem> arbitrate_legal_corrections(const std::string &raw_input,
                                                      const quanpin::Segments &plain_segments,
                                                      const std::vector<quanpin::AutocorrectCut> &corrected_cuts,
                                                      std::vector<WordItem> result);
    // 长句容错仲裁（方案 C）：字面切分含非法槽、槽多于短串上限且 k-best 被预算卡死的
    // 输入，按容错槽位建词格（合法槽固定、单字母槽简拼展开、Fault 槽纠错表目标），由
    // decode_fault_lattice 以词库权重启发式解 n-best，路径分扣手误代价后把胜出
    // 读音的整键块顶到 result 最前（字面候选留在其后）。winning_segments / winning_display
    // 返回胜出读音与其分段显示（显示为空表示读音不能逐字母对回原串，预编辑保持原切分）；
    // 不接管或词格解不出路径时返回原候选、两者置空。
    std::vector<WordItem> arbitrate_fault_slots(const std::string &raw_input, unsigned autocorrect_types,
                                                std::vector<WordItem> result, quanpin::Segments &winning_segments,
                                                std::string &winning_display);
    // 词格对一条完整切分的启发式最佳路径分；单音节也能打分。不是全合法音节或解不出路径时为空。
    std::optional<double> lattice_best_path_score(const quanpin::Segments &cut);
    // 同上，返回整条最佳路径。按切分缓存：一次按键里同一条切分会被字面切分与纠错两轮裁决各打一次分。
    std::optional<quanpin::LatticePath> lattice_best_path(const quanpin::Segments &cut);
    // 词格跨度查询，套一层按（跨度, limit）的缓存；随 reset_cache 清空。with_fuzzy 为假时
    // 不收模糊读音。
    quanpin::WordLatticeLookup lattice_lookup(int limit, bool with_fuzzy = true);
    // 字母词表，第一次用到时从 db_ 载入，词库被写过后重读（见 quanpin::refresh_latin_words）。
    // 调用方按值拿着用完：重读换掉的旧表要等手上这份放掉才释放。
    std::shared_ptr<const quanpin::LatinWords> latin_words();
    // 打出的字母串整串等于某个字母词的编码时把它插进候选，三个字母起再补两条以它开头的更长的词
    // （txu 补 T恤衫）。排位见 quanpin::insert_latin_candidates。
    void insert_latin_words(std::vector<WordItem> &result, const std::string &raw_input,
                            const std::string &code_for_selection);
    void set_fuzzy_pinyin(metasequoia::FuzzyPinyinOptions options);
    bool user_prefers_reading(const std::string &key);
    static void append_unique_words(std::vector<WordItem> &result, const std::vector<WordItem> &extra);
    void mark_autocorrect_candidates(std::vector<WordItem> &candidates, const std::string &raw_input);

    std::vector<std::string> select_data(const std::string &sql_str);
    std::vector<WordItem> select_complete_data(const std::string &sql_str);
    int check_data(const std::string &sql_str);
    int insert_data(const std::string &sql_str);
    int update_data(const std::string &sql_str);
    int delete_data(const std::string &sql_str);

    std::string build_sql_for_creating_word(const std::string &pinyin);
    std::string build_sql_for_checking_word(const std::string &key, const std::string &value);
    std::string build_sql_for_inserting_word(const std::string &key, const std::string &jp, const std::string &value,
                                             std::int64_t weight);
    std::string build_sql_for_setting_word_weight(const std::string &key, const std::string &value,
                                                  std::int64_t weight);
    // create_word / create_word_from_canonical_pinyin 校验完读音之后的共同入库路径。
    int store_new_word(const std::string &pinyin, const std::string &jp, const std::string &word, bool permanent);
    std::string build_sql_for_updating_word(const std::string &word);
    std::string build_sql_for_updating_word(std::string pinyin, const std::string &word);
    std::string build_sql_for_deleting_word(std::string pinyin, const std::string &word);
    bool do_validate(const std::string &key, const std::string &jp, const std::string &value);
    // 写回路径（调频、造词、删词、建 SQL、校验）去掉分隔符后的重切。按最近一次
    // query 的纠错状态切，写回才会落在查询出的同一个键上：开关关掉时查询按字面切
    // hao'yong'a，这里若仍跑别名层会切成 hao'yong'ga，UPDATE 匹配不到任何行。
    std::vector<quanpin::Segments> cut_for_write(const std::string &pinyin) const;
    void reset_cache_if_database_changed();
    int insert_word_to_series_cache_key(const std::string &cache_key, const std::string &pinyin,
                                        const std::string &word, CandidateSource source);

  private:
    CircularBuffer<std::string, std::vector<WordItem>> cache_;
    CircularBuffer<std::string, std::vector<WordItem>> series_cache_;
    CircularBuffer<std::string, quanpin::Segments> segmentation_cache_;
    // 词库里一个词都查不到的前缀（值无意义），随 cache_ 一起清。
    CircularBuffer<std::string, bool> prefix_miss_cache_;
    // Memoizes the k-best correction search keyed on its full input tuple so a
    // repeated keystroke (backspace / re-type) never re-runs the k=9 beam. Not
    // cleared with the dictionary caches: its value depends only on the input
    // and the static correction tables, never on dictionary rows.
    CircularBuffer<std::string, SeriesQueryResolution> resolution_cache_;
    // 见 lattice_best_path。随 reset_cache 清空：分数取决于词库行。
    CircularBuffer<std::string, std::optional<quanpin::LatticePath>> lattice_best_path_cache_;
    // 见 lattice_lookup。
    std::unordered_map<std::string, std::vector<quanpin::LatticeLexeme>> lattice_span_cache_;
    // 多音单字各读音的权重和，词格第一次查跨度时载入，此后不随 reset_cache 重载。
    // 见 quanpin::load_char_reading_totals。
    std::shared_ptr<const quanpin::CharReadingTotals> char_reading_totals_;
    // 见 latin_words()。reset_cache 只置 stale，下次用到时重读（设置页加的字母词由此生效）。
    std::shared_ptr<const quanpin::LatinWords> latin_words_;
    bool latin_words_stale_ = false;
    sqlite3_int64 latin_words_version_ = -1;
    sqlite3 *db_ = nullptr;
    sqlite3_int64 data_version_ = -1;
    metasequoia::RuntimePaths paths_;
    // 词格跨度查询带的模糊音规则，由 query 随请求更新，变化时清缓存（裁决按它算）。
    metasequoia::FuzzyPinyinOptions fuzzy_pinyin_;
    // 手误别名层是否参与切分，由 query 按请求的纠错掩码更新，写回路径据此重切（见 cut_for_write）。
    // 还没查询过时保持历史行为（开）。
    bool correction_aliases_enabled_ = true;
    std::unordered_map<std::string, sqlite3_stmt *> statement_cache_;
    std::string db_path_;

    std::string pinyin_sequence_;
    std::string pinyin_segmentation_;
    // 容错仲裁选中读音后的分段显示（原串大小写、含分隔符）。空表示当前串没有容错布局。
    std::string fault_preedit_with_cases_;
    // Joined alternative correction cuts (k-best readings after the primary)
    // backing mark_autocorrect_candidates on every query, cached or not.
    std::vector<std::string> pinyin_alternative_segmentations_;
    std::vector<WordItem> current_candidate_list_;
};
