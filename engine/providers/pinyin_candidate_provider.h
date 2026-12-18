#pragma once

#include "candidate_provider.h"
#include "../quanpin/engine.h"

class PinyinCandidateProvider : public ICandidateProvider
{
  public:
    explicit PinyinCandidateProvider(metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    std::vector<WordItem> query(const QueryRequest &request) override;
    std::optional<WordItem> find_candidate(SchemeType scheme, const std::string &key,
                                           const std::string &value) override;
    bool can_expand_initial_candidates(const QueryRequest &request, const std::vector<WordItem> &candidates) const;
    bool expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates);
    void reset_cache() override;
    void reset_sentence_cache();
    int create_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int update_weight_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int delete_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int cache_dynamic_candidate(SchemeType scheme, const std::string &pinyin, const std::string &word,
                                CandidateSource source) override;
    int cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                            CandidateSource source) override;
    const std::string &fault_segmentation_with_cases() const
    {
        return quanpin_engine_.fault_segmentation_with_cases();
    }

  private:
    QuanpinEngine quanpin_engine_;
};
