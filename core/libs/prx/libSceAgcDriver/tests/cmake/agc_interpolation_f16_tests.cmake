add_test_executable(agc_interpolation_f16_tests EXCLUDE_FROM_ALL tests/InterpolationF16.cpp)
target_link_libraries(agc_interpolation_f16_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_interpolation_f16_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_interpolation_f16_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_interpolation_f16 COMMAND agc_interpolation_f16_tests)
    set_tests_properties(agc_interpolation_f16 PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 60)
endif()
