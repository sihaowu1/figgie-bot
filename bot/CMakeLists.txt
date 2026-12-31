# Out-of-tree library providing the market-aware Bayesian agent. Pulled in
# from simulation/CMakeLists.txt via add_subdirectory.

add_library(figgie_bayes_bot STATIC
    src/bayes_bot.cpp
)

target_include_directories(figgie_bayes_bot PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(figgie_bayes_bot PUBLIC figgie_core)

# Progressive-lineup MAP-correctness test. Registered with CTest so a plain
# `ctest --test-dir <build>` picks it up alongside the simulation's own tests.
add_executable(test_bayes_bot tests/test_bayes_bot.cpp)
target_link_libraries(test_bayes_bot PRIVATE figgie_bayes_bot figgie_core)
# Reuse the simulation's tiny test harness.
target_include_directories(test_bayes_bot PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../simulation/tests
)
add_test(NAME test_bayes_bot COMMAND test_bayes_bot)

# Standalone 1000-game benchmark (not registered with CTest; run manually:
# bayes_benchmark [rounds_per_lineup]).
add_executable(bayes_benchmark benchmarks/bayes_benchmark.cpp)
target_link_libraries(bayes_benchmark PRIVATE figgie_bayes_bot figgie_core)

# ---------------------------------------------------------------------------
# RlBot: neural policy trained with PPO. The trained weights are compiled in
# from src/rl/rl_weights.inc (regenerate with train_rl --export).
# ---------------------------------------------------------------------------
add_library(figgie_rl_bot STATIC
    src/rl_bot.cpp
    src/rl/features.cpp
    src/rl/mlp.cpp
    src/rl/ppo.cpp
    src/rl/suit_net.cpp
    src/rl/trajectory.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(figgie_rl_bot PUBLIC figgie_bayes_bot figgie_core Threads::Threads)

# The matrix kernels are plain loops that rely on the compiler to vectorise.
option(FIGGIE_RL_AVX2 "Build the RlBot matrix kernels for AVX2 CPUs" ON)
if(MSVC)
    set(_rl_simd /fp:fast)
    if(FIGGIE_RL_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
        list(APPEND _rl_simd /arch:AVX2)
    endif()
else()
    set(_rl_simd -O3 -ffast-math)
    if(FIGGIE_RL_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
        list(APPEND _rl_simd -mavx2 -mfma)
    endif()
endif()
set_source_files_properties(src/rl/mlp.cpp PROPERTIES COMPILE_OPTIONS "${_rl_simd}")

add_executable(test_rl_bot tests/test_rl_bot.cpp)
target_link_libraries(test_rl_bot PRIVATE figgie_core figgie_rl_bot)
target_include_directories(test_rl_bot PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../simulation/tests
)
add_test(NAME test_rl_bot COMMAND test_rl_bot)

add_executable(train_rl tools/train_rl.cpp)
target_link_libraries(train_rl PRIVATE figgie_core figgie_rl_bot)

# Paired RlBot vs BayesBot comparison (run manually: rl_benchmark --rounds N).
add_executable(rl_benchmark benchmarks/rl_benchmark.cpp)
target_link_libraries(rl_benchmark PRIVATE figgie_core figgie_rl_bot)
