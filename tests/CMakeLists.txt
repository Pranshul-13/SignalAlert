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
  evaluation_test.cpp
  parallel_test.cpp
  point_in_time_test.cpp
  random_test.cpp
  ranking_test.cpp
  sharadar_test.cpp
  sweep_test.cpp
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

add_test(NAME cli.rank COMMAND signalforge rank --out ${CMAKE_CURRENT_BINARY_DIR}/rank --days 400)
set_tests_properties(cli.rank PROPERTIES PASS_REGULAR_EXPRESSION "Lowest scores")
add_test(NAME cli.rejects_bad_weights COMMAND signalforge rank --out x --weights 1,2,3)
set_tests_properties(cli.rejects_bad_weights PROPERTIES WILL_FAIL ON)

# The whole program must write the same files at every thread count.
set(sweep --days 700 --securities 40 --positions 5,10 --rebalance 5,21 --resamples 200)
foreach(threads 1 7)
  add_test(NAME sweep.${threads}_threads
           COMMAND signalforge sweep --out ${CMAKE_CURRENT_BINARY_DIR}/sweep_${threads} ${sweep}
                   --threads ${threads})
  set_tests_properties(sweep.${threads}_threads PROPERTIES FIXTURES_SETUP sweep)
endforeach()
foreach(file sweep.csv reality_check.json)
  add_test(NAME sweep.same_${file}
           COMMAND ${CMAKE_COMMAND} -E compare_files ${CMAKE_CURRENT_BINARY_DIR}/sweep_1/${file}
                   ${CMAKE_CURRENT_BINARY_DIR}/sweep_7/${file})
  set_tests_properties(sweep.same_${file} PROPERTIES FIXTURES_REQUIRED sweep)
endforeach()
add_test(NAME cli.rejects_bad_lists COMMAND signalforge sweep --out x --positions 5,,10)
set_tests_properties(cli.rejects_bad_lists PROPERTIES WILL_FAIL ON)

add_test(NAME filing_reader
         COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/filing_reader_test.py)
add_test(NAME news_reader
         COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/news_reader_test.py)

add_test(NAME cli.rejects_mixed_sources COMMAND signalforge backtest --out x --from y --seed 1)
set_tests_properties(cli.rejects_mixed_sources PROPERTIES WILL_FAIL ON)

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
# Splits, restatements and delistings all affect the factors.
set(eventful --days 750 --securities 60 --seed 2 --split-rate 0.8 --delisting-rate 0.3
    --restatement-rate 0.5 --delisting-loss 0.3 --rebalance 10)
add_reference_test(ranking --strategy ranking ${eventful})
add_reference_test(walk_forward --strategy walk_forward ${eventful})
add_reference_test(equal --strategy equal ${eventful})

# The evaluation shares one market between its strategies.
set(directory ${CMAKE_CURRENT_BINARY_DIR}/evaluation)
add_test(NAME evaluation.run COMMAND signalforge evaluate --out ${directory} --securities 60)
set_tests_properties(evaluation.run PROPERTIES FIXTURES_SETUP evaluation)
foreach(strategy ranking walk_forward benchmark)
  add_test(NAME evaluation.${strategy}.match
           COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/reference/backtest.py
                   ${directory}/${strategy} ${directory}/market)
  set_tests_properties(evaluation.${strategy}.match PROPERTIES FIXTURES_REQUIRED evaluation)
endforeach()

# A generated market, rewritten the way Sharadar publishes data, must survive being imported. The
# reference then repeats a backtest on the imported market.
set(directory ${CMAKE_CURRENT_BINARY_DIR}/import)
set(script ${CMAKE_CURRENT_SOURCE_DIR}/sharadar_round_trip.py)
add_test(NAME import.generate
         COMMAND signalforge generate --out ${directory}/original --securities 40 --days 750
                 --seed 5 --split-rate 0.5 --delisting-rate 0.3 --restatement-rate 0.3)
add_test(NAME import.write
         COMMAND Python3::Interpreter ${script} write ${directory}/original ${directory}/tables)
add_test(NAME import.run
         COMMAND signalforge backtest --from ${directory}/tables --out ${directory}/backtest)
add_test(NAME import.compare
         COMMAND Python3::Interpreter ${script} compare ${directory}/original
                 ${directory}/backtest/market)
add_test(NAME import.reference
         COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/reference/backtest.py
                 ${directory}/backtest)
add_test(NAME import.rank
         COMMAND signalforge backtest --from ${directory}/tables --out ${directory}/ranked
                 --strategy walk_forward --rebalance 10 --delisting-loss 0.4)
add_test(NAME import.rank_reference
         COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/reference/backtest.py
                 ${directory}/ranked)
set_tests_properties(import.rank PROPERTIES FIXTURES_REQUIRED import_tables
                                            FIXTURES_SETUP import_ranked)
set_tests_properties(import.rank_reference PROPERTIES FIXTURES_REQUIRED import_ranked)
set_tests_properties(import.generate PROPERTIES FIXTURES_SETUP import_original)
set_tests_properties(import.write PROPERTIES FIXTURES_REQUIRED import_original
                                             FIXTURES_SETUP import_tables)
set_tests_properties(import.run PROPERTIES FIXTURES_REQUIRED import_tables
                                           FIXTURES_SETUP import_result)
set_tests_properties(import.compare import.reference PROPERTIES FIXTURES_REQUIRED import_result)

# A program of its own, because it counts every heap allocation.
if(TARGET signalforge_exchange)
  add_executable(signalforge_exchange_tests exchange_test.cpp)
  target_link_libraries(signalforge_exchange_tests PRIVATE signalforge_exchange
                                                           signalforge_warnings GTest::gtest_main)
  gtest_discover_tests(signalforge_exchange_tests)
  add_test(NAME exchange.recovery
           COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/exchange_recovery_test.py
                   $<TARGET_FILE:signalforge_exchange_server> ${CMAKE_CURRENT_BINARY_DIR}/recovery)
endif()
