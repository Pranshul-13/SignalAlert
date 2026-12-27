cmake_minimum_required(VERSION 3.25)
project(SignalForge VERSION 0.1.0 LANGUAGES CXX)

option(SIGNALFORGE_BUILD_TESTS "Build the unit tests" ON)
option(SIGNALFORGE_WERROR "Treat compiler warnings as errors" OFF)
option(SIGNALFORGE_SANITIZE "Build with address and undefined-behavior sanitizers" OFF)
option(SIGNALFORGE_SANITIZE_THREADS "Build with the thread sanitizer" OFF)
option(SIGNALFORGE_BUILD_BENCHMARKS "Build the benchmarks" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(SIGNALFORGE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all
                      -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(SIGNALFORGE_SANITIZE_THREADS)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

add_library(signalforge_warnings INTERFACE)
target_compile_options(signalforge_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow
                                                      -Wconversion -Wsign-conversion)
if(SIGNALFORGE_WERROR)
  target_compile_options(signalforge_warnings INTERFACE -Werror)
endif()

add_library(signalforge_core
  src/backtest_export.cpp
  src/backtester.cpp
  src/csv_export.cpp
  src/csv_reader.cpp
  src/evaluation.cpp
  src/factor_table.cpp
  src/file_util.cpp
  src/parallel.cpp
  src/point_in_time.cpp
  src/random.cpp
  src/ranking.cpp
  src/sharadar.cpp
  src/strategy.cpp
  src/sweep.cpp
  src/synthetic_market.cpp
  src/time.cpp
  src/validation.cpp)
target_include_directories(signalforge_core PUBLIC include)
target_compile_definitions(signalforge_core PRIVATE SIGNALFORGE_VERSION="${PROJECT_VERSION}")
find_package(Threads REQUIRED)
target_link_libraries(signalforge_core PRIVATE signalforge_warnings PUBLIC Threads::Threads)

add_executable(signalforge apps/main.cpp)
target_link_libraries(signalforge PRIVATE signalforge_core signalforge_warnings)

# The order book and its server use Linux sockets.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(signalforge_exchange src/exchange/journal.cpp src/exchange/server.cpp)
  target_link_libraries(signalforge_exchange PUBLIC signalforge_core
                                             PRIVATE signalforge_warnings)
  add_executable(signalforge_exchange_server apps/exchange_server.cpp)
  set_target_properties(signalforge_exchange_server PROPERTIES OUTPUT_NAME signalforge_exchange)
  target_link_libraries(signalforge_exchange_server PRIVATE signalforge_exchange
                                                            signalforge_warnings)
  add_executable(signalforge_exchange_load apps/exchange_load.cpp)
  target_link_libraries(signalforge_exchange_load PRIVATE signalforge_exchange
                                                          signalforge_warnings)
endif()

if(SIGNALFORGE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(SIGNALFORGE_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()
