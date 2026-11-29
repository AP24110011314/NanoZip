cmake_minimum_required(VERSION 3.20)
project(NanoZip VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NANOZIP_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(NANOZIP_BUILD_TESTS "Build NanoZip unit and integration tests" ON)
option(NANOZIP_WERROR "Treat compiler warnings as errors" OFF)
option(NANOZIP_LTO "Enable Link Time Optimization for Release builds" ON)

if(NANOZIP_LTO AND NOT NANOZIP_SANITIZE AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT NANOZIP_IPO_SUPPORTED OUTPUT NANOZIP_IPO_ERR)
    if(NANOZIP_IPO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()
endif()

find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    if(EXISTS "/opt/homebrew/lib/pkgconfig")
        set(ENV{PKG_CONFIG_PATH} "/opt/homebrew/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")
    endif()
    pkg_check_modules(SODIUM QUIET IMPORTED_TARGET libsodium)
endif()
if(NOT SODIUM_FOUND)
    find_path(SODIUM_INCLUDE_DIR sodium.h HINTS /opt/homebrew/include /usr/local/include)
    find_library(SODIUM_LIBRARY sodium HINTS /opt/homebrew/lib /usr/local/lib)
    if(SODIUM_INCLUDE_DIR AND SODIUM_LIBRARY)
        add_library(PkgConfig::SODIUM UNKNOWN IMPORTED)
        set_target_properties(PkgConfig::SODIUM PROPERTIES
            IMPORTED_LOCATION "${SODIUM_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${SODIUM_INCLUDE_DIR}"
        )
        set(SODIUM_FOUND TRUE)
    endif()
endif()

add_library(nanozip_warnings INTERFACE)
target_compile_options(nanozip_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
)
if(NANOZIP_WERROR)
    target_compile_options(nanozip_warnings INTERFACE -Werror)
endif()

if(NANOZIP_SANITIZE)
    target_compile_options(nanozip_warnings INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -g
    )
    target_link_options(nanozip_warnings INTERFACE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
    )
endif()

# Core library (pure C++17: never depends on HTTP or CLI)
add_library(nanozip_core STATIC
    src/core/analyzer.cpp
    src/core/archive.cpp
    src/core/bitio.cpp
    src/core/canonical.cpp
    src/core/codec.cpp
    src/core/container.cpp
    src/core/crc32.cpp
    src/core/crypto.cpp
    src/core/errors.cpp
    src/core/huffman.cpp
    src/core/lz77h.cpp
    src/core/rle.cpp
    src/core/sha256.cpp
    src/core/stats.cpp
    src/core/thread_pool.cpp
    src/core/version.cpp
)
set_target_properties(nanozip_core PROPERTIES OUTPUT_NAME nanozip)
target_include_directories(nanozip_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(nanozip_core
    PUBLIC
        Threads::Threads
    PRIVATE
        nanozip_warnings
)
if(SODIUM_FOUND)
    target_compile_definitions(nanozip_core PUBLIC NANOZIP_HAS_SODIUM=1)
    target_link_libraries(nanozip_core PUBLIC PkgConfig::SODIUM)
endif()

# Server / service layer library (depends on nanozip_core, never vice-versa)
add_library(nanozip_server STATIC
    src/server/benchmark.cpp
    src/server/config.cpp
    src/server/history.cpp
    src/server/http_server.cpp
    src/server/job_manager.cpp
    src/server/logger.cpp
)
target_include_directories(nanozip_server
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    SYSTEM PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(nanozip_server
    PRIVATE
        NANOZIP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(nanozip_server
    PUBLIC
        nanozip_core
        Threads::Threads
    PRIVATE
        nanozip_warnings
)

# CLI + web server executable
add_executable(nanozip
    src/cli/main.cpp
    src/cli/menu.cpp
    src/cli/tree_printer.cpp
)
target_include_directories(nanozip
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    SYSTEM PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(nanozip
    PRIVATE
        nanozip_server
        nanozip_core
        nanozip_warnings
        Threads::Threads
)

# Tests
if(NANOZIP_BUILD_TESTS)
    enable_testing()

    add_library(catch2_amalgamated STATIC
        third_party/catch2/catch_amalgamated.cpp
    )
    target_include_directories(catch2_amalgamated
        SYSTEM PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/catch2
    )
    if(NANOZIP_SANITIZE)
        target_compile_options(catch2_amalgamated PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(catch2_amalgamated INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    endif()

    add_executable(nanozip_tests
        tests/unit/test_smoke.cpp
        tests/unit/test_analyzer.cpp
        tests/unit/test_archive.cpp
        tests/unit/test_bitio.cpp
        tests/unit/test_huffman.cpp
        tests/unit/test_container.cpp
        tests/unit/test_phase7.cpp
        tests/unit/test_scalability.cpp
        tests/unit/test_sha256.cpp
        tests/fuzz/test_container_fuzz.cpp
        tests/integration/test_cli.cpp
        tests/integration/test_api.cpp
    )
    add_dependencies(nanozip_tests nanozip)
    target_compile_definitions(nanozip_tests
        PRIVATE
            NANOZIP_CLI_PATH="$<TARGET_FILE:nanozip>"
            NANOZIP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_include_directories(nanozip_tests
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        SYSTEM PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    )
    target_link_libraries(nanozip_tests
        PRIVATE
            nanozip_server
            nanozip_core
            catch2_amalgamated
            nanozip_warnings
    )

    add_test(NAME nanozip_tests COMMAND nanozip_tests)
endif()
