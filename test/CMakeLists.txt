# Include catch2 directory (v2.2.1)
include_directories(catch2)

# Automatically collect all .cpp files under the test folder
file(GLOB_RECURSE FILENAMES 
    RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    *.cpp
)

# Print the list of collected test files
message(STATUS "Collected test files: ${FILENAMES}")

add_executable(run_tests ${FILENAMES})
target_link_libraries(run_tests PUBLIC cirsat_lib fmt lorina)
target_compile_definitions(run_tests PRIVATE CIRSAT_BENCHMARK_DIR="${PROJECT_SOURCE_DIR}/benchmarks")
add_test(NAME cirsat_tests COMMAND run_tests)

if (ENABLE_COVERAGE)
  target_link_libraries(run_tests PUBLIC gcov)
endif()
target_compile_definitions(run_tests PUBLIC CATCH_CONFIG_CONSOLE_WIDTH=300)

function(add_solver_test name input expected)
  add_test(NAME ${name}
    COMMAND "${CMAKE_COMMAND}"
      "-DSOLVER=$<TARGET_FILE:cirsat>"
      "-DINPUT=${input}"
      "-DEXPECTED=${expected}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/check_result.cmake")
  set_tests_properties(${name} PROPERTIES TIMEOUT 10)
endfunction()

set(fixtures "${CMAKE_CURRENT_SOURCE_DIR}/cases")
set(aiger "${PROJECT_SOURCE_DIR}/benchmarks/aiger")
add_solver_test(cli_sat "${fixtures}/and.aig" SAT)
add_solver_test(cli_unsat "${fixtures}/contradiction.aig" UNSAT)
add_solver_test(solve_9sym "${aiger}/SAT/9sym.aig" SAT)
add_solver_test(solve_c17_miter "${aiger}/UNSAT/ISCAS85/c17_miter.aiger" UNSAT)
add_solver_test(solve_c432 "${aiger}/UNSAT/ISCAS85/c432.aiger" UNSAT)

find_package(Python3 3.6 REQUIRED COMPONENTS Interpreter)
add_test(NAME regression_checks
         COMMAND "${Python3_EXECUTABLE}" -B -S "${CMAKE_CURRENT_SOURCE_DIR}/regression_test.py")
