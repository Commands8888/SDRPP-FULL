cmake_minimum_required(VERSION 3.16...3.24)
project(openwebrx_source)

set(SRC src/main.cpp src/owrx_client.cpp src/owrx_session.cpp)

include(${SDRPP_MODULE_CMAKE})

target_link_libraries(openwebrx_source PRIVATE Threads::Threads)
target_include_directories(openwebrx_source PRIVATE "src/")

# Decoder and message tests (no network), plus a live smoke run with
# --live <url>. Like core's tests they sit beside sdrpp_core's shared
# library, which they load.
if (OPT_BUILD_TESTS AND NOT ANDROID AND NOT WIN32)
    add_executable(owrx_client_tests tests/owrx_client_tests.cpp src/owrx_client.cpp)
    target_include_directories(owrx_client_tests PRIVATE "src/")
    target_link_libraries(owrx_client_tests PRIVATE sdrpp_core Threads::Threads)
    if (SDRPP_RUNTIME_OUTPUT_DIRECTORY)
        set_target_properties(owrx_client_tests PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${SDRPP_RUNTIME_OUTPUT_DIRECTORY}")
    endif ()
    add_test(NAME owrx_client_tests COMMAND owrx_client_tests)

    add_executable(owrx_session_tests tests/owrx_session_tests.cpp src/owrx_client.cpp src/owrx_session.cpp)
    target_include_directories(owrx_session_tests PRIVATE "src/" "${CMAKE_SOURCE_DIR}/core/tests")
    target_link_libraries(owrx_session_tests PRIVATE sdrpp_core Threads::Threads)
    if (SDRPP_RUNTIME_OUTPUT_DIRECTORY)
        set_target_properties(owrx_session_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SDRPP_RUNTIME_OUTPUT_DIRECTORY}")
    endif ()
    add_test(NAME owrx_session_tests COMMAND owrx_session_tests)
    set_tests_properties(owrx_session_tests PROPERTIES TIMEOUT 25)
endif ()
