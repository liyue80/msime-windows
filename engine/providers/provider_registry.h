#pragma once

#include "pinyin_candidate_provider.h"
#include "../core/scheme_type.h"
#include <string>

class ProviderRegistry
{
  public:
    explicit ProviderRegistry(metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    ICandidateProvider &resolve(SchemeType scheme_type);
    std::optional<WordItem> find_candidate(SchemeType scheme_type, const std::string &key, const std::string &value);
    const std::string &fault_segmentation_with_cases() const
    {
        return pinyin_provider_.fault_segmentation_with_cases();
    }
    bool can_expand_initial_candidates(const QueryRequest &request, const std::vector<WordItem> &candidates) const;
    bool expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates);
    void reset_cache(SchemeType scheme_type);
    void reset_sentence_cache()
    {
        pinyin_provider_.reset_sentence_cache();
    }
    int create_word(SchemeType scheme_type, std::string pinyin, std::string word);
    int update_weight_by_pinyin_and_word(SchemeType scheme_type, std::string pinyin, std::string word);
    int delete_by_pinyin_and_word(SchemeType scheme_type, std::string pinyin, std::string word);
    int cache_dynamic_candidate(SchemeType scheme_type, const std::string &pinyin, const std::string &word,
                                CandidateSource source);
    int cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                            CandidateSource source);

  private:
    PinyinCandidateProvider pinyin_provider_;
};
