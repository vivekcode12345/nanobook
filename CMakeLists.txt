cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
project(NanoBook LANGUAGES CXX VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Sanitizer option (ON by default in Debug builds, OFF for Release)
if(NOT CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "Debug")
    option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" ON)
else()
    option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
endif()

if(ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# Fetch Catch2 via FetchContent
include(FetchContent)
FetchContent_Declare(
    catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.2
)
FetchContent_MakeAvailable(catch2)

# Static library: nanobook_core
add_library(nanobook_core STATIC src/order_book.cpp)
target_include_directories(nanobook_core PUBLIC include/)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(nanobook_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Test executable: nanobook_tests
add_executable(nanobook_tests
    tests/test_order_book.cpp
    tests/test_memory_pool.cpp
    tests/test_spsc_queue.cpp
)
target_link_libraries(nanobook_tests PRIVATE nanobook_core Catch2::Catch2WithMain)
target_include_directories(nanobook_tests PRIVATE include/)

# Benchmark executable: nanobook_bench
add_executable(nanobook_bench bench/bench_order_book.cpp)
target_link_libraries(nanobook_bench PRIVATE nanobook_core)
target_include_directories(nanobook_bench PRIVATE include/)

# Allocation check executable: verifies zero hot-path heap allocations.
# Built only when sanitizers are OFF (sanitizers interpose operator new themselves).
if(NOT ENABLE_SANITIZERS)
    add_executable(nanobook_alloc_check tests/alloc_check.cpp)
    target_link_libraries(nanobook_alloc_check PRIVATE nanobook_core)
    target_include_directories(nanobook_alloc_check PRIVATE include/)
endif()

# Register tests with CTest
include(CTest)
add_test(NAME nanobook_tests COMMAND nanobook_tests)
if(NOT ENABLE_SANITIZERS)
    add_test(NAME alloc_check COMMAND nanobook_alloc_check)
endif()