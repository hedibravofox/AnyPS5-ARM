add_test_executable(agc_sample_bit_descriptor_tests EXCLUDE_FROM_ALL tests/SampleBitDescriptor.cpp)
target_link_libraries(agc_sample_bit_descriptor_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_sample_bit_descriptor_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_sample_bit_descriptor_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_sample_bit_descriptor COMMAND agc_sample_bit_descriptor_tests)
    set_tests_properties(agc_sample_bit_descriptor PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1")
endif()
