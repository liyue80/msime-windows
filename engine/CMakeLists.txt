cmake_minimum_required(VERSION 3.25)

project(MetasequoiaImeEngine VERSION 0.9.0 LANGUAGES CXX) # x-release-please-version

include(CTest)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Boost REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

if(TARGET SQLite3::SQLite3)
    set(METASEQUOIA_IME_SQLITE_TARGET SQLite3::SQLite3)
else()
    set(METASEQUOIA_IME_SQLITE_TARGET SQLite::SQLite3)
endif()

get_target_property(METASEQUOIA_IME_SPDLOG_INCLUDE_DIRS spdlog::spdlog_header_only INTERFACE_INCLUDE_DIRECTORIES)

set(METASEQUOIA_IME_ENGINE_SOURCES
    common/string_utils.cpp
    core/session.cpp
    core/punctuation_policy.cpp
    core/runtime_paths.cpp
    core/pinyin_decoder.cpp
    core/ime_session.cpp
    core/input_session.cpp
    core/input_session_composition.cpp
    core/input_session_editing.cpp
    core/input_session_candidates.cpp
    neural/sentence_model.cpp
    neural/neural_decoder.cpp
    neural/rescore_worker.cpp
    providers/pinyin_candidate_provider.cpp
    providers/provider_registry.cpp
    quanpin/engine.cpp
    quanpin/latin_words.cpp
    quanpin/prefix_completion.cpp
    quanpin/quanpin_dictionary.cpp
    quanpin/quanpin_query.cpp
    quanpin/quanpin_utils.cpp
    quanpin/lattice_rerank.cpp
    quanpin/word_lattice.cpp
    schemes/quanpin_scheme.cpp
    user_dictionary/user_dictionary_journal.cpp
    user_dictionary/personal_dictionary.cpp
    user_dictionary/dictionary_state.cpp
    googlepinyinime-rev/src/share/dictbuilder.cpp
    googlepinyinime-rev/src/share/dictlist.cpp
    googlepinyinime-rev/src/share/dicttrie.cpp
    googlepinyinime-rev/src/share/lpicache.cpp
    googlepinyinime-rev/src/share/matrixsearch.cpp
    googlepinyinime-rev/src/share/mystdlib.cpp
    googlepinyinime-rev/src/share/ngram.cpp
    googlepinyinime-rev/src/share/pinyinime.cpp
    googlepinyinime-rev/src/share/searchutility.cpp
    googlepinyinime-rev/src/share/spellingtable.cpp
    googlepinyinime-rev/src/share/spellingtrie.cpp
    googlepinyinime-rev/src/share/splparser.cpp
    googlepinyinime-rev/src/share/sync.cpp
    googlepinyinime-rev/src/share/userdict.cpp
    googlepinyinime-rev/src/share/utf16char.cpp
    googlepinyinime-rev/src/share/utf16reader.cpp
)

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" MSIME_NEURAL_PROCESSOR)
if(MSIME_NEURAL_PROCESSOR MATCHES "^(amd64|x86_64|x86|i[3-6]86)$")
    if(MSVC)
        list(APPEND METASEQUOIA_IME_ENGINE_SOURCES neural/int8_linear_avx2.cpp)
        set_property(SOURCE neural/int8_linear_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2)
        set(MSIME_NEURAL_AVX2 1)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        list(APPEND METASEQUOIA_IME_ENGINE_SOURCES neural/int8_linear_avx2.cpp)
        set_property(SOURCE neural/int8_linear_avx2.cpp APPEND PROPERTY COMPILE_OPTIONS -mavx2 -mfma)
        set(MSIME_NEURAL_AVX2 1)
    endif()
endif()

# The vendored decoder accepts UTF-8 paths. Adapt its namespace-local file IO to native
# Windows paths without editing googlepinyinime-rev or changing the process locale.
if(WIN32)
    if(MSVC)
        set(METASEQUOIA_PINYIN_FILE_IO_OPTIONS "/FI${CMAKE_CURRENT_SOURCE_DIR}/core/pinyin_file_io.h")
    else()
        set(METASEQUOIA_PINYIN_FILE_IO_OPTIONS -include "${CMAKE_CURRENT_SOURCE_DIR}/core/pinyin_file_io.h")
    endif()
    set_property(SOURCE googlepinyinime-rev/src/share/dicttrie.cpp googlepinyinime-rev/src/share/userdict.cpp
        APPEND PROPERTY COMPILE_OPTIONS ${METASEQUOIA_PINYIN_FILE_IO_OPTIONS})
endif()

add_subdirectory(ngram)

add_library(MetasequoiaImeEngine STATIC ${METASEQUOIA_IME_ENGINE_SOURCES})
add_library(MetasequoiaIme::Engine ALIAS MetasequoiaImeEngine)

target_include_directories(MetasequoiaImeEngine
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/utfcpp/source
    SYSTEM PRIVATE
        ${METASEQUOIA_IME_SPDLOG_INCLUDE_DIRS}
)

target_compile_definitions(MetasequoiaImeEngine PRIVATE FMT_HEADER_ONLY=1 SPDLOG_FMT_EXTERNAL)
if(MSIME_NEURAL_AVX2)
    target_compile_definitions(MetasequoiaImeEngine PRIVATE MSIME_NEURAL_AVX2=1)
endif()

target_link_libraries(MetasequoiaImeEngine
    PUBLIC
        Boost::headers
        fmt::fmt-header-only
        ${METASEQUOIA_IME_SQLITE_TARGET}
        Threads::Threads
        metasequoia_ime_ngram
)

if(WIN32)
    target_link_libraries(MetasequoiaImeEngine PUBLIC ole32 shell32)
endif()

if(MSVC)
    # NOMINMAX and the UNICODE pair stay PUBLIC: they change what the Windows headers declare and
    # what the TCHAR-flavoured entry points resolve to, so a consumer that disagrees with the engine
    # would be compiling against a different API surface. WIN32_LEAN_AND_MEAN is only an
    # include-time trim of Windows.h, and forcing it on consumers breaks any of them that go on to
    # include a header needing the fuller surface - COM-based SDK headers, for instance, rely on the
    # `interface` macro that combaseapi.h provides.
    target_compile_definitions(MetasequoiaImeEngine PUBLIC NOMINMAX UNICODE _UNICODE)
    target_compile_definitions(MetasequoiaImeEngine PRIVATE WIN32_LEAN_AND_MEAN)
    target_compile_options(MetasequoiaImeEngine PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
else()
    target_compile_options(MetasequoiaImeEngine PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(test_segmentation_contract tests/src/test_segmentation_contract.cpp)
    target_link_libraries(test_segmentation_contract PRIVATE MetasequoiaIme::Engine)
    add_test(NAME segmentation_contract COMMAND test_segmentation_contract)

    add_executable(test_candidate_consistency tests/src/test_candidate_consistency.cpp)
    if(MSVC)
        target_compile_options(test_candidate_consistency PRIVATE /utf-8)
    endif()
    target_link_libraries(test_candidate_consistency PRIVATE MetasequoiaIme::Engine)
    add_test(NAME candidate_consistency COMMAND test_candidate_consistency)

    add_executable(test_retained_contracts contracts/tests/retained_contracts.cpp)
    if(MSVC)
        target_compile_options(test_retained_contracts PRIVATE /utf-8)
    endif()
    add_test(NAME windows_ipc_contract COMMAND test_retained_contracts)

    add_executable(test_punctuation_contract contracts/tests/punctuation_contract.cpp)
    if(MSVC)
        target_compile_options(test_punctuation_contract PRIVATE /utf-8)
    endif()
    add_test(NAME punctuation_contract COMMAND test_punctuation_contract)

    add_executable(test_platform_api tests/src/test_platform_api.cpp tests/src/test_public_session.cpp)
    target_link_libraries(test_platform_api PRIVATE MetasequoiaIme::Engine)
    add_test(NAME platform_api COMMAND test_platform_api)

    add_executable(test_data_path tests/src/test_data_path.cpp)
    target_link_libraries(test_data_path PRIVATE MetasequoiaIme::Engine)
    add_test(NAME data_path COMMAND test_data_path)

    add_executable(test_legacy_journal_replay tests/src/test_legacy_journal_replay.cpp)
    if(MSVC)
        target_compile_options(test_legacy_journal_replay PRIVATE /utf-8)
    endif()
    target_link_libraries(test_legacy_journal_replay PRIVATE MetasequoiaIme::Engine)
    add_test(NAME legacy_journal_replay COMMAND test_legacy_journal_replay)

    add_executable(test_neural_model_format tests/src/test_neural_model_format.cpp)
    if(MSVC)
        target_compile_options(test_neural_model_format PRIVATE /utf-8)
    endif()
    target_link_libraries(test_neural_model_format PRIVATE MetasequoiaIme::Engine)
    add_test(NAME neural_model_format COMMAND test_neural_model_format)

    if(MSIME_NEURAL_AVX2)
        add_executable(test_neural_int8_linear tests/src/test_neural_int8_linear.cpp)
        target_link_libraries(test_neural_int8_linear PRIVATE MetasequoiaIme::Engine)
        add_test(NAME neural_int8_linear COMMAND test_neural_int8_linear)
    endif()

    add_executable(eval_quanpin_sentence tests/src/eval_quanpin_sentence.cpp)
    target_link_libraries(eval_quanpin_sentence PRIVATE MetasequoiaIme::Engine)

    add_executable(eval_prefix_completion tests/src/eval_prefix_completion.cpp)
    if(MSVC)
        target_compile_options(eval_prefix_completion PRIVATE /utf-8)
    endif()
    target_link_libraries(eval_prefix_completion PRIVATE MetasequoiaIme::Engine)

    add_executable(eval_quanpin_autocorrect tests/src/eval_quanpin_autocorrect.cpp)
    if(MSVC)
        target_compile_options(eval_quanpin_autocorrect PRIVATE /utf-8)
    endif()
    target_link_libraries(eval_quanpin_autocorrect PRIVATE MetasequoiaIme::Engine)

    add_executable(bench_neural_rescore tests/src/bench_neural_rescore.cpp)
    target_link_libraries(bench_neural_rescore PRIVATE MetasequoiaIme::Engine)

    if(WIN32)
        add_executable(bench_key_latency_diag tests/src/bench_key_latency_diag.cpp)
        target_link_libraries(bench_key_latency_diag PRIVATE MetasequoiaIme::Engine)
    endif()
endif()

option(METASEQUOIA_IME_BUILD_VOICE "Build shared voice input capabilities" OFF)
if(METASEQUOIA_IME_BUILD_VOICE)
    add_subdirectory(voice)
endif()
