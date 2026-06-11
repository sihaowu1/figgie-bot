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
