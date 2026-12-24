include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
  URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM)
set(INSTALL_GTEST OFF)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

add_executable(signalforge_tests
  backtester_property_test.cpp
  backtester_test.cpp
  csv_export_test.cpp
  point_in_time_test.cpp
  random_test.cpp
  synthetic_market_test.cpp
  time_test.cpp
  validation_test.cpp)
target_link_libraries(signalforge_tests PRIVATE signalforge_core signalforge_warnings
                                                GTest::gtest_main)
gtest_discover_tests(signalforge_tests)

add_test(NAME cli.generate
         COMMAND signalforge generate --out ${CMAKE_CURRENT_BINARY_DIR}/cli --securities 5 --days 30)
add_test(NAME cli.rejects_unknown_option COMMAND signalforge generate --bogus 1)
set_tests_properties(cli.rejects_unknown_option PROPERTIES WILL_FAIL ON)

# The Python reference repeats each of these backtests and compares every trade and daily value.
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
function(add_reference_test name)
  set(directory ${CMAKE_CURRENT_BINARY_DIR}/reference/${name})
  add_test(NAME reference.${name}.run COMMAND signalforge backtest --out ${directory} ${ARGN})
  add_test(NAME reference.${name}.match
           COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/reference/backtest.py ${directory})
  set_tests_properties(reference.${name}.run PROPERTIES FIXTURES_SETUP reference_${name})
  set_tests_properties(reference.${name}.match PROPERTIES FIXTURES_REQUIRED reference_${name})
endfunction()

add_reference_test(default --days 750)
add_reference_test(eventful --days 750 --securities 60 --seed 2 --split-rate 0.8
                   --delisting-rate 0.3 --restatement-rate 0.5 --delisting-loss 0.3)
# Large orders hit the volume limit and the cash limit.
add_reference_test(large --days 500 --seed 3 --cash 50000000 --positions 10 --rebalance 1
                   --impact 0.2)
# Small ones leave little room for rounding share counts.
add_reference_test(small --days 500 --seed 4 --cash 5000 --positions 5 --rebalance 7)
