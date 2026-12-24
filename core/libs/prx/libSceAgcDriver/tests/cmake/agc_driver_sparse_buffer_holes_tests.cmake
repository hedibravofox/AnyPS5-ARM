target_sources(agc_driver_sparse_buffer_holes_tests PRIVATE ${agcTestMslHeaders})
target_include_directories(agc_driver_sparse_buffer_holes_tests PRIVATE ${agcTestShaderGeneratedRoot})

if(BUILD_TESTING)
    set_tests_properties(agc_driver_sparse_buffer_holes PROPERTIES TIMEOUT 30)
endif()
