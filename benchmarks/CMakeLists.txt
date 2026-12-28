include(FetchContent)
FetchContent_Declare(
  benchmark
  URL https://github.com/google/benchmark/archive/refs/tags/v1.9.4.tar.gz
  URL_HASH SHA256=b334658edd35efcf06a99d9be21e4e93e092bd5f95074c1673d5c8705d95c104
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM)
set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)
FetchContent_MakeAvailable(benchmark)

add_executable(signalforge_benchmarks engine_benchmark.cpp)
target_link_libraries(signalforge_benchmarks PRIVATE signalforge_core signalforge_warnings
                                                     benchmark::benchmark_main)

if(TARGET signalforge_exchange)
  target_sources(signalforge_benchmarks PRIVATE exchange_benchmark.cpp)
  target_link_libraries(signalforge_benchmarks PRIVATE signalforge_exchange)
endif()
