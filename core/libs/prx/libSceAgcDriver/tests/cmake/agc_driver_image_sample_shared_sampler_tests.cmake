if(BUILD_TESTING AND APPLE)
    add_test(NAME agc_driver_image_sample_shared_sampler_spirv COMMAND agc_driver_image_sample_shared_sampler_tests)
    set_tests_properties(agc_driver_image_sample_shared_sampler_spirv PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_SHADER_BACKEND=spirv" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
