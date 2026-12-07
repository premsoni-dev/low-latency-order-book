cmake_minimum_required(VERSION 3.16)
project(low_latency_order_book CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG")

find_package(Threads REQUIRED)

add_executable(bench src/bench.cpp)
target_include_directories(bench PRIVATE include)
target_link_libraries(bench PRIVATE Threads::Threads)

# Tests keep assert() enabled even in Release.
add_executable(tests tests/test_order_book.cpp)
target_include_directories(tests PRIVATE include)
target_compile_options(tests PRIVATE -UNDEBUG -O2 -Wall -Wextra -fsanitize=address,undefined)
target_link_options(tests PRIVATE -fsanitize=address,undefined)
target_link_libraries(tests PRIVATE Threads::Threads)
