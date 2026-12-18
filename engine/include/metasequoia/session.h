#pragma once

#include "../../core/input_session_types.h"
#include "../../core/runtime_paths.h"
#include "../../core/fuzzy_pinyin_options.h"
#include <memory>

namespace metasequoia
{
struct SessionOptions
{
    RuntimePaths paths;
    SchemeType scheme = SchemeType::Quanpin;
    unsigned autocorrect_types = 0;
    bool chinese_punctuation = true;
    bool learning = true;
    FuzzyPinyinOptions fuzzy_pinyin;
    FrequencyAdjustmentOptions frequency;
};

struct SessionSnapshot
{
    SchemeType scheme;
    std::string preedit;
    std::string raw_segmentation;
    std::string normalized_segmentation;
    std::vector<WordItem> candidates;
    std::string editing_text;
    std::size_t caret_position = 0;
};

class Session
{
  public:
    explicit Session(SessionOptions options);
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    KeyResult character(char value);
    KeyResult command(Command value);
    KeyResult candidate_key(char value);
    KeyResult punctuation(char value);
    void set_chinese_punctuation_enabled(bool enabled);
    KeyResult select(std::size_t index);
    KeyResult select_edge(std::size_t index, CandidateEdge edge);
    KeyResult pin(std::size_t index);
    KeyResult remove(std::size_t index);
    KeyResult fix_position(std::size_t index, int position);
    KeyResult clear_position(std::size_t index);
    KeyResult finish();
    KeyResult finish(std::size_t first_index);
    void switch_scheme(SchemeType scheme);
    SessionSnapshot snapshot() const;
    std::optional<OnlineQuery> online_query() const;
    bool apply_online_candidate(const OnlineQuery &query, std::string candidate, CandidateSource source);

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace metasequoia
