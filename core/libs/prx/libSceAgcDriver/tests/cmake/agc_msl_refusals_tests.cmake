add_test_executable(agc_msl_refusals_tests EXCLUDE_FROM_ALL tests/MslRefusals.cpp)
target_link_libraries(agc_msl_refusals_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_msl_refusals_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_msl_refusals_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_msl_refusals COMMAND agc_msl_refusals_tests)
    set_tests_properties(agc_msl_refusals PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1")
endif()
