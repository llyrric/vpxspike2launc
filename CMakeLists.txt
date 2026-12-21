cmake_minimum_required(VERSION 3.20)
project(Spike2LaunchPlugin CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(Spike2LaunchPlugin MODULE src/Spike2LaunchPlugin.cpp)
target_include_directories(Spike2LaunchPlugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vpx-plugin-sdk/plugins)
target_compile_definitions(Spike2LaunchPlugin PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(Spike2LaunchPlugin PRIVATE /O2 /utf-8 /Zc:__cplusplus /EHsc /W3)
set_target_properties(Spike2LaunchPlugin PROPERTIES
   PREFIX ""
   OUTPUT_NAME "plugin-spike2launch64"
   MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

add_executable(match_test test/match_test.cpp)
target_include_directories(match_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vpx-plugin-sdk/plugins)
target_compile_definitions(match_test PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(match_test PRIVATE /utf-8 /Zc:__cplusplus /EHsc)
