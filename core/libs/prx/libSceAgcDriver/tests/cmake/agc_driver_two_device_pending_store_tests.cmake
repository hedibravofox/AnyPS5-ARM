if(BUILD_TESTING)
    set_property(TEST agc_driver_two_device_pending_store APPEND PROPERTY ENVIRONMENT "APS5_DEFER_UNWATCHED_WRITEBACK=1")
    add_test(NAME agc_driver_two_device_pending_store_label COMMAND agc_driver_two_device_pending_store_tests --label)
    set_tests_properties(agc_driver_two_device_pending_store_label PROPERTIES
        ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_STORE_AT_LABEL=1;APS5_DEFER_UNWATCHED_WRITEBACK=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
