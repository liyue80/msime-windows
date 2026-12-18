#include "pinyin_candidate_provider.h"

PinyinCandidateProvider::PinyinCandidateProvider(metasequoia::RuntimePaths paths) : quanpin_engine_(std::move(paths)) {}

std::vector<WordItem> PinyinCandidateProvider::query(const QueryRequest &request)
{
    if (!request.valid)
    {
        return {};
    }
    return quanpin_engine_.query(request);
}

bool PinyinCandidateProvider::can_expand_initial_candidates(const QueryRequest &request,
                                                            const std::vector<WordItem> &candidates) const
{
    return quanpin_engine_.can_expand_initial_candidates(request, candidates);
}

bool PinyinCandidateProvider::expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates)
{
    return quanpin_engine_.expand_initial_candidates(request, candidates);
}

void PinyinCandidateProvider::reset_cache()
{
    quanpin_engine_.reset_cache();
}

void PinyinCandidateProvider::reset_sentence_cache()
{
    quanpin_engine_.reset_sentence_cache();
}

int PinyinCandidateProvider::create_word(SchemeType, std::string pinyin, std::string word)
{
    return quanpin_engine_.create_word(std::move(pinyin), std::move(word));
}

int PinyinCandidateProvider::update_weight_by_pinyin_and_word(SchemeType, std::string pinyin, std::string word)
{
    return quanpin_engine_.update_weight_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

int PinyinCandidateProvider::delete_by_pinyin_and_word(SchemeType, std::string pinyin, std::string word)
{
    return quanpin_engine_.delete_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

int PinyinCandidateProvider::cache_dynamic_candidate(SchemeType, const std::string &pinyin, const std::string &word,
                                                     CandidateSource source)
{
    return quanpin_engine_.insert_word_to_series_cache(pinyin, word, source);
}

std::optional<WordItem> PinyinCandidateProvider::find_candidate(SchemeType, const std::string &key,
                                                                const std::string &value)
{
    return quanpin_engine_.find_candidate(key, value);
}

int PinyinCandidateProvider::cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                                                 CandidateSource source)
{
    return quanpin_engine_.insert_word_to_series_cache(request, word, source);
}
