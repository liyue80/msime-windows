set(TEST_EXECUTABLE_NAME "MetasequoiaImeServerTests")

add_executable(${TEST_EXECUTABLE_NAME}
    src/test_retained_server.cpp
)
target_include_directories(${TEST_EXECUTABLE_NAME} PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
    "${MSIME_REPO_ROOT}"
)
target_compile_definitions(${TEST_EXECUTABLE_NAME} PRIVATE
    NOMINMAX=1
    "MSIME_DEFAULT_CONFIG_PATH=\"${MSIME_REPO_ROOT}/installer/default_config/config.default.toml\""
)
target_link_libraries(${TEST_EXECUTABLE_NAME} PRIVATE MetasequoiaIme::Engine)
add_test(NAME ${TEST_EXECUTABLE_NAME} COMMAND ${TEST_EXECUTABLE_NAME})

add_executable(test_original_input_candidate
    src/test_original_input_candidate.cpp
)
target_include_directories(test_original_input_candidate PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
    "${MSIME_REPO_ROOT}"
)
target_compile_definitions(test_original_input_candidate PRIVATE NOMINMAX=1)
target_link_libraries(test_original_input_candidate PRIVATE MetasequoiaIme::Engine)
add_test(NAME original_input_candidate COMMAND test_original_input_candidate)
