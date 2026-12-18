#include "session_factory.h"

#include "config/ime_config.h"
#include "engine_input_session.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "utils/common_utils.h"
#include <ctime>
#include <memory>
#include <mutex>
#include <string>

std::shared_ptr<IInputSession> CreateInputSessionFromConfig()
{
    (void)user_dictionary::enable_write_ahead_log(CommonUtils::get_ime_data_path() + "\\msime.db");
    static std::once_flag expire_once;
    std::call_once(expire_once, [] {
        (void)user_dictionary::expire_temporary_pinyin_words(CommonUtils::get_ime_data_path() + "\\msime.db",
                                                             user_dictionary::default_user_db_path(),
                                                             static_cast<std::int64_t>(std::time(nullptr)));
    });
    return std::make_shared<EngineInputSession>(SchemeType::Quanpin);
}

std::string DescribeConfiguredInputSessionBackendFromConfig()
{
    return GetConfiguredSessionBackend();
}

std::string DescribeEffectiveInputSessionBackendFromConfig()
{
    return "engine-quanpin";
}
