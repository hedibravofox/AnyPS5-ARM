if(BUILD_TESTING AND TARGET agc_driver_draw_verifier_hook_tests)
    add_test(NAME agc_driver_draw_verifier_hook_batch COMMAND agc_driver_draw_verifier_hook_tests)
    set_tests_properties(agc_driver_draw_verifier_hook_batch PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_SYNC_DRAWS=1" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
