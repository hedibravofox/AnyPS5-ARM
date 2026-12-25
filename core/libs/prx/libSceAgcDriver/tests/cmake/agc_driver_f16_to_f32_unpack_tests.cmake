if(BUILD_TESTING)
    add_test(NAME agc_driver_f16_to_f32_unpack_text COMMAND agc_driver_f16_to_f32_unpack_tests --verify-text)
    set_tests_properties(agc_driver_f16_to_f32_unpack_text PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
