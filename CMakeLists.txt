cmake_minimum_required(VERSION 3.25)

project(SignalBuckle VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(SB_BUILD_PLUGIN "Build the VST3 plug-in (needs external/vst3sdk)" ON)
option(SB_BUILD_TESTS "Build engine tests and offline tools" ON)

# ---- DSP core (no VST3 dependency) -------------------------------------------------------------
add_library(sb_core STATIC core/src/engine.cpp core/src/motion.cpp)
target_include_directories(sb_core PUBLIC core/include)
set_target_properties(sb_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # no -ffast-math: the null tests rely on exact IEEE behaviour
    target_compile_options(sb_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---- offline tools and tests -------------------------------------------------------------------
if(SB_BUILD_TESTS)
    add_executable(sbrender tools/sbrender.cpp)
    target_include_directories(sbrender PRIVATE tools)
    target_link_libraries(sbrender PRIVATE sb_core)

    enable_testing()
    add_executable(sb_engine_tests tests/test_engine.cpp)
    target_link_libraries(sb_engine_tests PRIVATE sb_core)
    add_test(NAME engine COMMAND sb_engine_tests)
    add_executable(sb_motion_tests tests/test_motion.cpp)
    target_link_libraries(sb_motion_tests PRIVATE sb_core)
    add_test(NAME motion COMMAND sb_motion_tests)
endif()

# ---- VST3 plug-in ------------------------------------------------------------------------------
if(SB_BUILD_PLUGIN)
    add_subdirectory(plugin)
endif()
