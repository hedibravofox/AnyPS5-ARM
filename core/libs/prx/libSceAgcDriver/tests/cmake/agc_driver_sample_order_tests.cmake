foreach(agcSampleOrderTestVariant IN ITEMS "ReadDepth;SampleOrderRead.comp;-DPLAIN=1" "ReadColor;SampleOrderRead.comp;-DCOLOR=1")
    list(GET agcSampleOrderTestVariant 0 agcSampleOrderTestName)
    list(GET agcSampleOrderTestVariant 1 agcSampleOrderTestFile)
    list(GET agcSampleOrderTestVariant 2 agcSampleOrderTestDefine)
    string(TOUPPER "${agcSampleOrderTestName}" agcSampleOrderTestSymbol)
    set(agcSampleOrderTestSource ${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/${agcSampleOrderTestFile})
    set(agcSampleOrderTestSpv ${agcTestShaderGeneratedRoot}/SampleOrderTest${agcSampleOrderTestName}.spv)
    set(agcSampleOrderTestHeader ${agcTestShaderGeneratedRoot}/SampleOrderTest${agcSampleOrderTestName}_spv.h)
    add_custom_command(
        OUTPUT "${agcSampleOrderTestHeader}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${agcTestShaderGeneratedRoot}"
        COMMAND "$<TARGET_FILE:glslang-standalone>" -V --target-env vulkan1.1 ${agcSampleOrderTestDefine} -o "${agcSampleOrderTestSpv}" "${agcSampleOrderTestSource}"
        COMMAND ${CMAKE_COMMAND} -DINPUT=${agcSampleOrderTestSpv} -DOUTPUT=${agcSampleOrderTestHeader}
        -DSYMBOL=SAMPLE_ORDER_TEST_${agcSampleOrderTestSymbol}_SPV -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_spirv.cmake"
        DEPENDS "${agcSampleOrderTestSource}" glslang-standalone
        VERBATIM
    )
    target_sources(agc_driver_sample_order_tests PRIVATE ${agcSampleOrderTestHeader})
endforeach()
target_include_directories(agc_driver_sample_order_tests PRIVATE ${agcTestShaderGeneratedRoot})

if(BUILD_TESTING)
    set_tests_properties(agc_driver_sample_order PROPERTIES TIMEOUT 30)
    add_test(NAME agc_driver_sample_order_recipe_depth_locations COMMAND agc_driver_sample_order_tests --recipe-depth-locations)
    add_test(NAME agc_driver_sample_order_render_pass_depth_locations COMMAND agc_driver_sample_order_tests --render-pass-depth-locations)
    set_tests_properties(agc_driver_sample_order_recipe_depth_locations agc_driver_sample_order_render_pass_depth_locations PROPERTIES TIMEOUT 30 ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(agc_driver_sample_order_render_pass_depth_locations PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_NO_PIPELINE_CACHE=1;APS5_NO_DRAW_RECIPE=1")
endif()
