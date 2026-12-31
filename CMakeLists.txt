cmake_minimum_required(VERSION 3.10)
project(cirsat)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/lib
)

add_subdirectory(lib)
add_subdirectory(src)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
add_subdirectory(examples)

option(BUILD_TESTING "Build the testing tree." OFF)

if(BUILD_TESTING)
    enable_testing()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test)
    add_subdirectory(test)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_executable(cirsat cirsat.cpp)
target_link_libraries(cirsat PUBLIC cirsat_lib lorina)

# Reuse the source Makefile so REPEAT and JOBS work from either directory.
if(CMAKE_GENERATOR STREQUAL "Unix Makefiles" AND NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    foreach(suite IN ITEMS bench compare)
        add_custom_target(${suite}
            COMMAND "$(MAKE)" -C "${CMAKE_CURRENT_SOURCE_DIR}" ${suite} "BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
            USES_TERMINAL VERBATIM)
    endforeach()
endif()
