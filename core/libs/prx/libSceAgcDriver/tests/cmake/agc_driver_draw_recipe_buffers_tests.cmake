target_sources(agc_driver_draw_recipe_buffers_tests PRIVATE ${agcTestMslHeaders})
target_include_directories(agc_driver_draw_recipe_buffers_tests PRIVATE ${agcTestShaderGeneratedRoot})

if(BUILD_TESTING)
    add_test(NAME agc_driver_draw_recipe_data COMMAND agc_driver_draw_recipe_buffers_tests --data)
    set_tests_properties(agc_driver_draw_recipe_buffers agc_driver_draw_recipe_data PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 30 ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
