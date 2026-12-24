if(BUILD_TESTING)
    set_tests_properties(agc_driver_tessellation PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=0")
    add_test(NAME agc_driver_tessellation_depth_range_remap COMMAND agc_driver_tessellation_tests --depth-remap)
    set_tests_properties(agc_driver_tessellation_depth_range_remap PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=0" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_tessellation_unwritten_pixel_inputs COMMAND agc_driver_tessellation_tests --unwritten-inputs)
    set_tests_properties(agc_driver_tessellation_unwritten_pixel_inputs PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=0" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_tessellation_depth16 COMMAND agc_driver_tessellation_tests --depth16)
    set_tests_properties(agc_driver_tessellation_depth16 PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=0" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_tessellation_reference COMMAND agc_driver_tessellation_tests --reference)
    set_tests_properties(agc_driver_tessellation_reference PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=0" SKIP_RETURN_CODE 77 TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    foreach(tessellationTextMode IN ITEMS one-patch direct depth-remap unwritten-inputs depth16 reference)
        string(REPLACE "-" "_" tessellationTextTest "agc_driver_tessellation_text_${tessellationTextMode}")
        add_test(NAME ${tessellationTextTest} COMMAND agc_driver_tessellation_tests --${tessellationTextMode})
        set_tests_properties(${tessellationTextTest} PROPERTIES
                ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=1;APS5_METAL_LOOP_GUARD=65536" SKIP_RETURN_CODE 77 TIMEOUT 30 RUN_SERIAL TRUE WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endforeach()
endif()
