if(BUILD_TESTING)
    add_test(NAME agc_submit_progress COMMAND agc_driver_submit_progress_tests)
    set_tests_properties(agc_submit_progress PROPERTIES
            ENVIRONMENT "APS5_SUBMIT_PROGRESS=1" TIMEOUT 30 SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_submit_progress_no_timeline COMMAND agc_driver_submit_progress_tests --fallback-only)
    set_tests_properties(agc_submit_progress_no_timeline PROPERTIES
            ENVIRONMENT "APS5_SUBMIT_PROGRESS=1;APS5_NO_TIMELINE=1"
            TIMEOUT 30 SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
