cmake_minimum_required(VERSION 3.16)
project(figgie_sim LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /EHsc)
    # MSVC defines min/max macros that conflict with std::min/std::max.
    add_compile_definitions(NOMINMAX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

enable_testing()

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()

# ---------------------------------------------------------------------------
# Third-party dependencies used by the WebSocket transport.
# ---------------------------------------------------------------------------
FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

FetchContent_Declare(
    zlib
    URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib131.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(zlib)

if(TARGET zlibstatic)
    set(FIGGIE_ZLIB_TARGET zlibstatic)
elseif(TARGET zlib)
    set(FIGGIE_ZLIB_TARGET zlib)
else()
    message(FATAL_ERROR "zlib target was not created")
endif()

FetchContent_Declare(
    uwebsockets
    GIT_REPOSITORY https://github.com/uNetworking/uWebSockets.git
    GIT_TAG master
)
FetchContent_Declare(
    usockets
    GIT_REPOSITORY https://github.com/uNetworking/uSockets.git
    GIT_TAG master
)

FetchContent_Populate(uwebsockets)
FetchContent_Populate(usockets)

if(WIN32)
    set(LIBUV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LIBUV_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        libuv
        GIT_REPOSITORY https://github.com/libuv/libuv.git
        GIT_TAG v1.x
    )
    FetchContent_MakeAvailable(libuv)
endif()

file(GLOB_RECURSE USOCKETS_C_SOURCES CONFIGURE_DEPENDS
    ${usockets_SOURCE_DIR}/src/*.c
)

add_library(usockets STATIC ${USOCKETS_C_SOURCES})
target_include_directories(usockets PUBLIC ${usockets_SOURCE_DIR}/src)
target_compile_definitions(usockets PUBLIC LIBUS_NO_SSL)

if(WIN32)
    target_compile_definitions(usockets PUBLIC LIBUS_USE_LIBUV)
    target_link_libraries(usockets PUBLIC uv_a ws2_32 iphlpapi userenv psapi)
endif()

add_library(uwebsockets INTERFACE)
target_include_directories(uwebsockets INTERFACE
    ${uwebsockets_SOURCE_DIR}/src
    ${usockets_SOURCE_DIR}/src
)
target_link_libraries(uwebsockets INTERFACE usockets ${FIGGIE_ZLIB_TARGET})

# ---------------------------------------------------------------------------
# Core library: engine, server, order book, settlement, etc.
# ---------------------------------------------------------------------------
add_library(figgie_core STATIC
    src/deck.cpp
    src/settlement.cpp
    src/order_book.cpp
    src/engine.cpp
    src/server.cpp
    src/round_runner.cpp
    src/tournament.cpp
    src/agents/chaos_bot.cpp
    src/agents/naive_bot.cpp
    src/agents/sell_bot.cpp
    src/agent_factory.cpp
)

target_include_directories(figgie_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    # The agent factory references the out-of-tree BayesBot and RlBot headers
    # so the CLI can spawn `--agent N=bayes` / `N=rl`. The headers are
    # interface-only; symbols are linked into consumers that pull in
    # figgie_bayes_bot and figgie_rl_bot.
    ${CMAKE_CURRENT_SOURCE_DIR}/../bot/include
)

# ---------------------------------------------------------------------------
# Out-of-tree agents (in ../bot). Provides figgie_bayes_bot and figgie_rl_bot and
# registers their own CTest entries.
# ---------------------------------------------------------------------------
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../bot
                 ${CMAKE_BINARY_DIR}/bot_build)

# ---------------------------------------------------------------------------
# WebSocket transport and JSON wire protocol.
# ---------------------------------------------------------------------------
add_library(figgie_ws STATIC
    src/wire_json.cpp
    src/ws_server.cpp
)

target_link_libraries(figgie_ws PUBLIC
    figgie_core
    nlohmann_json::nlohmann_json
    uwebsockets
)

# ---------------------------------------------------------------------------
# CLI executable
# ---------------------------------------------------------------------------
add_executable(figgie_sim src/main.cpp)
target_link_libraries(figgie_sim PRIVATE figgie_core figgie_ws figgie_bayes_bot figgie_rl_bot)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
set(FIGGIE_TESTS
    test_deck
    test_trades
    test_order_book
    test_quotes
    test_events
    test_timing
    test_settlement
    test_tournament
    test_bots
    test_wire_json
    test_ws_smoke
)

foreach(test_name ${FIGGIE_TESTS})
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE figgie_core figgie_ws figgie_bayes_bot figgie_rl_bot)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

# ---------------------------------------------------------------------------
# Benchmarks
# ---------------------------------------------------------------------------
add_executable(bench_order_book benchmarks/order_book_benchmark.cpp)
target_link_libraries(bench_order_book PRIVATE figgie_core)

add_executable(bench_ws_roundtrip benchmarks/ws_roundtrip_benchmark.cpp)
target_link_libraries(bench_ws_roundtrip PRIVATE figgie_core figgie_ws figgie_bayes_bot figgie_rl_bot)
