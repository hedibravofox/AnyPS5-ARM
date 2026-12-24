if(BUILD_TESTING)
    set_tests_properties(agc_driver_tessellation PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1")
    foreach(tessellationTextMode IN ITEMS one-patch direct depth-remap unwritten-inputs depth16 reference)
        string(REPLACE "-" "_" tessellationTextTest "agc_driver_tessellation_text_${tessellationTextMode}")
        add_test(NAME ${tessellationTextTest} COMMAND agc_driver_tessellation_tests --${tessellationTextMode})
        set_tests_properties(${tessellationTextTest} PROPERTIES
                ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_MSL_TESSELLATION=1;APS5_METAL_LOOP_GUARD=65536" SKIP_RETURN_CODE 77 TIMEOUT 30 RUN_SERIAL TRUE WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endforeach()
endif()
