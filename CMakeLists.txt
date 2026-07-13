cmake_minimum_required(VERSION 3.16)
project(temporal_kv CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")

include_directories(include)

add_library(tkv_core
    src/wal.cpp
    src/sstable.cpp
    src/lsm_engine.cpp
)

add_executable(tkv_cli src/main.cpp)
target_link_libraries(tkv_cli tkv_core)

add_executable(tkv_bench benchmark/benchmark.cpp)
target_link_libraries(tkv_bench tkv_core)

enable_testing()
add_subdirectory(tests)
