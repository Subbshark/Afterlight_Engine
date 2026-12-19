cmake_minimum_required(VERSION 3.20)
project(MotionWarpingTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(AE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
add_subdirectory("${AE_ROOT}/ThirdParty/googletest" googletest EXCLUDE_FROM_ALL)
add_executable(MotionWarpingTests
    motion_warp_solver_tests.cpp
    vault_takeoff_gate_tests.cpp
    motion_warp_node_tests.cpp
    ../Runtime/Internal/motion_warp_solver.cpp
    ../Runtime/Internal/root_route_solver.cpp
    ../Runtime/Internal/character_route_solver.cpp
    ../Library/Internal/motion_warp_node.cpp
    ../Library/Internal/adaptive_traversal_node.cpp)
target_include_directories(MotionWarpingTests PRIVATE ../Runtime/Expose ../Library/Internal "${AE_ROOT}/Engine/PluginSDK/Expose")
target_link_libraries(MotionWarpingTests PRIVATE GTest::gtest_main)
enable_testing()
add_test(NAME MotionWarpingTests COMMAND MotionWarpingTests)
