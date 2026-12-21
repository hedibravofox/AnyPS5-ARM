cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(HostArgumentsTests LANGUAGES CXX)
    enable_testing()
    set(ANYPS5_TEST_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
endif()

add_executable(host_arguments_tests ../HostArguments.cpp)
target_include_directories(host_arguments_tests PRIVATE ../..)
target_compile_features(host_arguments_tests PRIVATE cxx_std_20)
set_target_properties(host_arguments_tests PROPERTIES
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "$<1:${ANYPS5_TEST_OUTPUT_DIRECTORY}>")

add_test(NAME host_arguments COMMAND host_arguments_tests)
set_tests_properties(host_arguments PROPERTIES TIMEOUT 30)
