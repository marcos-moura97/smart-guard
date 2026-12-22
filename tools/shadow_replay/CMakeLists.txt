# Host build of the fall detector replay tool (no Pico SDK needed).
#   cmake -S tools/shadow_replay -B build/shadow_replay && cmake --build build/shadow_replay
cmake_minimum_required(VERSION 3.16)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)

project(smart_guard_shadow_replay C CXX)

set(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_subdirectory(${PROJECT_ROOT}/lib/smart_guard_core
                 ${CMAKE_BINARY_DIR}/smart_guard_core_build)

add_executable(shadow_replay main.cpp)
target_link_libraries(shadow_replay PRIVATE smart_guard_core)
