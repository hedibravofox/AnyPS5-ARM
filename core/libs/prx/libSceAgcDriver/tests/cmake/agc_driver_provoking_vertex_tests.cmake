target_sources(agc_driver_provoking_vertex_tests PRIVATE ${agcTestMslHeaders})
target_include_directories(agc_driver_provoking_vertex_tests PRIVATE ${agcTestShaderGeneratedRoot})

if(BUILD_TESTING)
    set_tests_properties(agc_driver_provoking_vertex PROPERTIES TIMEOUT 30)
endif()
