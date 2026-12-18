#pragma once

#include "engine/core/input_session.h"
#include <Windows.h>
#include <string>
#include <vector>
#include <optional>

class IInputSession
{
  public:
    using WordItem = ::WordItem;
    using SelectionTransition = metasequoia::InputSession::SelectionTransition;
    using CloudQueryState = metasequoia::InputSession::CloudQueryState;
    using CreatingWordProgress = metasequoia::InputSession::CreatingWordProgress;

    virtual ~IInputSession() = default;

    virtual void handle_key(UINT vk, UINT modifiers_down, WCHAR wch) = 0;
    virtual void recompute_candidates() = 0;
    virtual void refresh_configuration() {}
    virtual SchemeType current_scheme_type() const = 0;
    virtual void switch_scheme(SchemeType scheme_type) = 0;

    virtual void reset_state() = 0;
    virtual void reset_cache() = 0;
    virtual void reset_sentence_cache() = 0;

    virtual const std::vector<WordItem> &get_candidates() const = 0;
    virtual bool can_expand_initial_candidates() const = 0;
    virtual bool expand_initial_candidates() = 0;
    virtual std::optional<WordItem> find_candidate(const std::string &key, const std::string &value)
    {
        return std::nullopt;
    }

    virtual const std::string &get_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_sequence_with_cases() const = 0;
    virtual const std::string &get_pure_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_segmentation() const = 0;
    virtual std::string get_pinyin_segmentation_with_cases() const = 0;
    virtual std::vector<std::size_t> segment_raw_boundaries() const = 0;
    virtual std::string get_quanpin() const = 0;
    virtual bool is_all_complete_pure_pinyin() const = 0;
    virtual bool reads_as_pinyin() const = 0;

    virtual void set_rescoring_context(std::string) {}
    virtual void set_pinyin_sequence(const std::string &pinyin_sequence) = 0;
    virtual void set_pinyin_sequence_with_cases(const std::string &pinyin_sequence) = 0;

    virtual void set_caret(std::optional<std::size_t> caret) = 0;
    virtual std::size_t prefix_end() const = 0;
    virtual std::string pending_suffix() const = 0;

    virtual int store_user_phrase(std::string pinyin, std::string word) = 0;
    virtual int store_user_phrase_from_canonical_pinyin(std::string pinyin, std::string word,
                                                        bool permanent = false) = 0;
    static constexpr int kRemoveCandidateSucceeded = 0;
    virtual int remove_candidate(std::string pinyin, std::string word) = 0;
    virtual int cache_dynamic_candidate(const std::string &pinyin, const std::string &word, CandidateSource source) = 0;
    virtual SelectionTransition advance_composition_after_selection(const std::string &selected_pinyin,
                                                                    const std::string &selected_word,
                                                                    const std::string &selected_canonical_pinyin) = 0;
    virtual CloudQueryState get_cloud_query_state() const = 0;
    virtual std::optional<metasequoia::OnlineQuery> online_query() const = 0;
    virtual bool apply_online_candidate(const metasequoia::OnlineQuery &query, std::string candidate,
                                        CandidateSource source) = 0;
    virtual CreatingWordProgress update_creating_word_progress(
        const std::string &current_pinyin, const std::string &current_word, const std::string &selected_word,
        const SelectionTransition &selection_transition) const = 0;
};
