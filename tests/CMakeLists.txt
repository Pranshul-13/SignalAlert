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
  csv_export_test.cpp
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
