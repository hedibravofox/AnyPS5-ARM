if(BUILD_TESTING AND TARGET agc_driver_rect_list_edges_tests)
    add_test(NAME agc_driver_rect_list_edges_invalid COMMAND agc_driver_rect_list_edges_tests --invalid)
    set_tests_properties(agc_driver_rect_list_edges_invalid PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" PASS_REGULAR_EXPRESSION "rect-list requires finite nondegenerate axis-aligned positions with equal positive W")
endif()
