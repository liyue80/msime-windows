#include "../include/metasequoia/session.h"
#include "input_session.h"
#include <stdexcept>

namespace metasequoia
{
class Session::Impl
{
  public:
    explicit Impl(const SessionOptions &options) : session(options.scheme, options.autocorrect_types, true, true, options.paths)
    {
        session.set_fuzzy_pinyin_options(options.fuzzy_pinyin);
        if (!session.set_frequency_adjustment(options.frequency))
            throw std::invalid_argument("Invalid session options");
        session.enable_fixed_positions();
    }
    InputSession session;
};

Session::Session(SessionOptions options)
{
    options.paths.validate();
    impl_ = std::make_unique<Impl>(options);
    impl_->session.set_chinese_punctuation_enabled(options.chinese_punctuation);
    impl_->session.set_candidate_learning_enabled(options.learning);
}
Session::~Session() = default;
KeyResult Session::character(char value) { return impl_->session.handle_character(value); }
KeyResult Session::command(Command value) { return impl_->session.handle_command(value); }
KeyResult Session::candidate_key(char value) { return impl_->session.handle_candidate_key(value); }
KeyResult Session::punctuation(char value) { return impl_->session.handle_punctuation(value); }
void Session::set_chinese_punctuation_enabled(bool enabled) { impl_->session.set_chinese_punctuation_enabled(enabled); }
KeyResult Session::select(std::size_t index) { return impl_->session.select_candidate(index); }
KeyResult Session::select_edge(std::size_t index, CandidateEdge edge) { return impl_->session.select_candidate_edge(index, edge); }
KeyResult Session::pin(std::size_t index) { return impl_->session.pin_candidate(index); }
KeyResult Session::remove(std::size_t index) { return impl_->session.remove_candidate(index); }
KeyResult Session::fix_position(std::size_t index, int position)
{
    if (position < 1 || position > 5)
        return {};
    return impl_->session.set_candidate_position(index, position);
}
KeyResult Session::clear_position(std::size_t index) { return impl_->session.set_candidate_position(index, 0); }
KeyResult Session::finish() { return finish(0); }
KeyResult Session::finish(std::size_t first_index) { return impl_->session.finish_composition(first_index); }
void Session::switch_scheme(SchemeType scheme) { (void)scheme; }
SessionSnapshot Session::snapshot() const
{
    const auto &session = impl_->session;
    return SessionSnapshot{session.scheme_type(), session.preedit(), session.raw_segmentation(),
                           session.normalized_segmentation(), session.candidates(), session.editing_text(),
                           session.caret_position()};
}
std::optional<OnlineQuery> Session::online_query() const { return impl_->session.online_query(); }
bool Session::apply_online_candidate(const OnlineQuery &query, std::string candidate, CandidateSource source)
{
    return impl_->session.apply_online_candidate(query, std::move(candidate), source);
}
} // namespace metasequoia
