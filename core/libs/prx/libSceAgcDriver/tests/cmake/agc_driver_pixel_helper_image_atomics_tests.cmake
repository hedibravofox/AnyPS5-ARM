if(BUILD_TESTING)
    add_test(NAME agc_driver_pixel_helper_image_atomics_narrow COMMAND agc_driver_pixel_helper_image_atomics_tests --narrow)
    set_tests_properties(agc_driver_pixel_helper_image_atomics_narrow PROPERTIES
        ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
