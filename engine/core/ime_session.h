#pragma once

#include "composition_state.h"
#include "input_session_types.h"
#include "scheme_type.h"
#include "sentence_association_options.h"
#include "../providers/provider_registry.h"
#include "../schemes/input_scheme.h"
#include <memory>

class ImeSession
{
  public:
    explicit ImeSession(SchemeType scheme_type = SchemeType::Quanpin,
                        metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());

    void handle_key(ImeKeyCode vk, ImeModifierMask modifiers_down = 0, ImeCharacter wch = 0);
    void switch_scheme(SchemeType scheme_type);
    void set_quanpin_autocorrect_types(unsigned autocorrect_types);
    void set_fuzzy_pinyin_options(metasequoia::FuzzyPinyinOptions options) { fuzzy_pinyin_ = options; }
    void set_prefix_completion_options(metasequoia::PrefixCompletionOptions options) { prefix_completion_ = options; }
    void set_sentence_association(const SentenceAssociationOptions &options) { sentence_association_ = options; }
    void set_rescoring_context(std::string context) { rescoring_context_ = std::move(context); }
    void replace_quanpin_raw_input(const std::string &raw_input, const std::string &raw_input_with_cases);
    void replace_active_raw_input(const std::string &raw_input, const std::string &raw_input_with_cases);
    std::vector<WordItem> query_raw_candidates(const std::string &raw_input, const std::string &raw_input_with_cases);
    void reset();
    void reset_cache();
    void reset_sentence_cache();
    int create_word(std::string pinyin, std::string word);
    int update_weight_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word);
    int delete_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word);
    int cache_dynamic_candidate(const std::string &pinyin, const std::string &word, CandidateSource source);
    int cache_dynamic_candidate_for_current_request(const std::string &word, CandidateSource source);
    int apply_dynamic_candidate(const std::string &word, CandidateSource source);
    std::optional<WordItem> find_candidate(SchemeType scheme, const std::string &key, const std::string &value);
    SchemeType current_scheme_type() const;
    const std::string &get_preedit() const;
    const QueryRequest &get_request() const;
    const std::vector<WordItem> &get_candidates() const;
    bool can_expand_initial_candidates() const;
    bool expand_initial_candidates();
    const std::string &fault_segmentation_with_cases() const
    {
        return provider_registry_.fault_segmentation_with_cases();
    }

  private:
    void apply_request_options(QueryRequest &request) const;
    void refresh_candidates();
    void configure_quanpin_scheme(IInputScheme *scheme) const;
    void bind_quanpin_scheme();
    std::unique_ptr<IInputScheme> create_scheme(SchemeType scheme_type) const;

    ProviderRegistry provider_registry_;
    std::unique_ptr<IInputScheme> scheme_;
    CompositionState state_;
    unsigned quanpin_autocorrect_types_ = 0;
    metasequoia::FuzzyPinyinOptions fuzzy_pinyin_;
    metasequoia::PrefixCompletionOptions prefix_completion_;
    SentenceAssociationOptions sentence_association_;
    std::string rescoring_context_;
};
