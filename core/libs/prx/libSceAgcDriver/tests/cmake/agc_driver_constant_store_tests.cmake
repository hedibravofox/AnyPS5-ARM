if(BUILD_TESTING)
    agc_add_default_test(agc_driver_constant_store_tests)
    set_tests_properties(agc_driver_constant_store PROPERTIES TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" RUN_SERIAL TRUE)
endif()
