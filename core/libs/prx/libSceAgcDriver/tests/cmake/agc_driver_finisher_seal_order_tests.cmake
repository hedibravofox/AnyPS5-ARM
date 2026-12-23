if(BUILD_TESTING)
    agc_add_draw_pipeline_test(agc_driver_finisher_seal_order)
    agc_test_without_pipeline_libraries(
        agc_driver_finisher_seal_order
        agc_driver_finisher_seal_order_draw_pipeline
        agc_driver_finisher_seal_order_plan_verify)
endif()
