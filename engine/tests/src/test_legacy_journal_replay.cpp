#include "../../core/data_path.h"
#include "../../user_dictionary/user_dictionary_journal.h"

#include <sqlite3.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace
{
struct Database
{
    sqlite3 *handle = nullptr;
    explicit Database(const std::filesystem::path &path)
    {
        if (sqlite3_open(metasequoia::path_to_utf8(path).c_str(), &handle) != SQLITE_OK)
            throw std::runtime_error("cannot open test database");
    }
    ~Database()
    {
        if (handle)
            sqlite3_close(handle);
    }
    void exec(const char *sql)
    {
        char *error = nullptr;
        if (sqlite3_exec(handle, sql, nullptr, nullptr, &error) != SQLITE_OK)
        {
            const std::string message = error ? error : "sqlite error";
            sqlite3_free(error);
            throw std::runtime_error(message);
        }
    }
    long long integer(const char *sql)
    {
        sqlite3_stmt *statement = nullptr;
        if (sqlite3_prepare_v2(handle, sql, -1, &statement, nullptr) != SQLITE_OK ||
            sqlite3_step(statement) != SQLITE_ROW)
        {
            sqlite3_finalize(statement);
            throw std::runtime_error("sqlite query failed");
        }
        const long long value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }
};
} // namespace

int main()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = std::filesystem::temp_directory_path() /
                           ("msime-legacy-journal-" + std::to_string(stamp));
    std::filesystem::create_directories(directory);
    try
    {
        const auto main_path = directory / "msime.db";
        const auto user_path = directory / "msime_user.db";
        {
            Database main_db(main_path);
            main_db.exec("CREATE TABLE tbl_1_a(key TEXT NOT NULL, jp TEXT NOT NULL, value TEXT NOT NULL, "
                         "weight INTEGER NOT NULL, PRIMARY KEY(key, value));"
                         "INSERT INTO tbl_1_a VALUES('a','a','\xe5\x95\x8a',100);");
            Database user_db(user_path);
            user_db.exec("CREATE TABLE user_dictionary_operations("
                         "dictionary TEXT NOT NULL,key TEXT NOT NULL,value TEXT NOT NULL,operation TEXT NOT NULL,"
                         "weight INTEGER NOT NULL DEFAULT 0,display TEXT NOT NULL DEFAULT '',"
                         "user_inserted INTEGER NOT NULL DEFAULT 0,weight_edited INTEGER NOT NULL DEFAULT 0,"
                         "learning_count INTEGER NOT NULL DEFAULT 0,last_learned_at INTEGER NOT NULL DEFAULT 0,"
                         "updated_at INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(dictionary,key,value));"
                         "INSERT INTO user_dictionary_operations VALUES"
                         "('pinyin','a','\xe5\x95\x8a','upsert',200,'',1,0,0,0,1),"
                         "('english','test','test','upsert',10,'',1,0,0,0,2);"
                         "CREATE TABLE quick_phrase_slots(id INTEGER PRIMARY KEY);"
                         "CREATE TABLE english_slots(id INTEGER PRIMARY KEY);"
                         "CREATE TABLE date_time_format_order(id INTEGER PRIMARY KEY);");
        }
        const auto result = user_dictionary::replay(metasequoia::path_to_utf8(user_path),
                                                    metasequoia::path_to_utf8(main_path));
        if (!result.error.empty() || result.failed != 0 || result.applied != 1 || result.skipped != 1)
        {
            std::fprintf(stderr, "unexpected replay result: error=%s applied=%d skipped=%d failed=%d\n",
                         result.error.c_str(), result.applied, result.skipped, result.failed);
            std::filesystem::remove_all(directory);
            return 1;
        }
        Database main_db(main_path);
        if (main_db.integer("SELECT weight FROM tbl_1_a WHERE key='a' AND value='\xe5\x95\x8a'") != 200)
        {
            std::fprintf(stderr, "legacy replay did not apply the pinyin row\n");
            std::filesystem::remove_all(directory);
            return 1;
        }
        if (!user_dictionary::ensure_user_database(metasequoia::path_to_utf8(user_path)))
        {
            std::fprintf(stderr, "user journal schema cleanup failed\n");
            std::filesystem::remove_all(directory);
            return 1;
        }
        Database cleaned(user_path);
        if (cleaned.integer("PRAGMA user_version") != 6 ||
            cleaned.integer("SELECT COUNT(*) FROM user_dictionary_operations WHERE dictionary='english'") != 0 ||
            cleaned.integer("SELECT COUNT(*) FROM user_dictionary_operations WHERE dictionary='pinyin'") != 1 ||
            cleaned.integer("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN "
                            "('quick_phrase_slots','english_slots','date_time_format_order')") != 0)
        {
            std::fprintf(stderr, "user journal schema cleanup left legacy state\n");
            std::filesystem::remove_all(directory);
            return 1;
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        std::filesystem::remove_all(directory);
        return 1;
    }
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::puts("Legacy journal replay test passed");
    return 0;
}
