add_test_executable(agc_split_table_call_tests EXCLUDE_FROM_ALL tests/SplitTableCall.cpp)
target_link_libraries(agc_split_table_call_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_split_table_call_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_split_table_call_tests)
    set_tests_properties(agc_split_table_call PROPERTIES TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()
