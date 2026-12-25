if(BUILD_TESTING AND TARGET agc_driver_msl_reference_record_tests)
    add_test(NAME agc_msl_reference_file COMMAND agc_driver_msl_reference_record_tests --file)
endif()
