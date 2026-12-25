if(BUILD_TESTING)
    add_test(NAME agc_driver_volume_mip_targets COMMAND agc_driver_layered_volume_draw_tests --mips)
    add_test(NAME agc_driver_layered_volume_mesh COMMAND agc_driver_layered_volume_draw_tests --mesh-execution)
    add_test(NAME agc_driver_layered_merge COMMAND agc_driver_layered_volume_draw_tests --merged-layers)
    add_test(NAME agc_driver_layered_volume_vertex COMMAND agc_driver_layered_volume_draw_tests --vertex-only)
    set_tests_properties(agc_driver_volume_mip_targets agc_driver_layered_volume_mesh agc_driver_layered_merge agc_driver_layered_volume_vertex PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME agc_driver_volume_direct_readback COMMAND agc_driver_layered_volume_draw_tests)
    set_tests_properties(agc_driver_volume_direct_readback PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_TEST_DIRECT_READBACK=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()
