add_executable(cratebridge_tests test_main.cpp)
target_link_libraries(cratebridge_tests PRIVATE cratebridge_core)
target_compile_definitions(cratebridge_tests PRIVATE
  CRATEBRIDGE_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/fixtures"
)
add_test(NAME cratebridge_unit_and_integration COMMAND cratebridge_tests)
