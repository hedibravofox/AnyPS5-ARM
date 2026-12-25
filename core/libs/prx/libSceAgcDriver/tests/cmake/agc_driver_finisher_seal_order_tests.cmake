if(BUILD_TESTING)
    agc_add_draw_pipeline_test(agc_driver_finisher_seal_order)
    set_tests_properties(
        agc_driver_finisher_seal_order
        agc_driver_finisher_seal_order_draw_pipeline
        agc_driver_finisher_seal_order_plan_verify PROPERTIES TIMEOUT 60)
endif()
