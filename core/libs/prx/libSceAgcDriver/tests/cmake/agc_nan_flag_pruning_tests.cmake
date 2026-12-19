add_test_executable(agc_nan_flag_pruning_tests EXCLUDE_FROM_ALL tests/NanFlagPruning.cpp)
target_link_libraries(agc_nan_flag_pruning_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_nan_flag_pruning_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_nan_flag_pruning_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_nan_flag_pruning COMMAND agc_nan_flag_pruning_tests)
endif()
