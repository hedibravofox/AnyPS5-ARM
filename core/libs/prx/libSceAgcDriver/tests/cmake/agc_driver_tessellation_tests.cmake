if(BUILD_TESTING)
    add_test(NAME agc_driver_tessellation_depth_range_remap COMMAND agc_driver_tessellation_tests --depth-remap)
    set_tests_properties(agc_driver_tessellation_depth_range_remap PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_tessellation_unwritten_pixel_inputs COMMAND agc_driver_tessellation_tests --unwritten-inputs)
    set_tests_properties(agc_driver_tessellation_unwritten_pixel_inputs PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_tessellation_depth16 COMMAND agc_driver_tessellation_tests --depth16)
    set_tests_properties(agc_driver_tessellation_depth16 PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
