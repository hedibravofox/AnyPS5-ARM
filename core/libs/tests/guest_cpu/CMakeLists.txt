cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(GuestCpuTests LANGUAGES CXX)
    enable_testing()
    set(ANYPS5_TEST_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
endif()

add_executable(guest_cpu_state_tests ../GuestCpuState.cpp)
target_include_directories(guest_cpu_state_tests PRIVATE ../..)
target_compile_features(guest_cpu_state_tests PRIVATE cxx_std_20)
target_compile_options(guest_cpu_state_tests PRIVATE -ffp-contract=off)
set_target_properties(guest_cpu_state_tests PROPERTIES
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "$<1:${ANYPS5_TEST_OUTPUT_DIRECTORY}>")

add_test(NAME guest_cpu_state COMMAND guest_cpu_state_tests)
set_tests_properties(guest_cpu_state PROPERTIES TIMEOUT 30)
