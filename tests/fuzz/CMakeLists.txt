# The fuzz target of the configuration. Clang only: libFuzzer comes with it. The sanitizers that run
# beside it are set for the whole build by tests/fuzz/fuzz.sh, so yaml-cpp is instrumented too.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "PULSA_BUILD_FUZZERS needs Clang, for libFuzzer")
endif()

add_executable(pulsa-fuzz-config fuzz_config.cpp)
target_link_libraries(pulsa-fuzz-config PRIVATE pulsa-core pulsa_warnings)
target_compile_options(pulsa-fuzz-config PRIVATE -fsanitize=fuzzer)
target_link_options(pulsa-fuzz-config PRIVATE -fsanitize=fuzzer)
