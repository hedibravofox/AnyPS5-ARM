if(BUILD_TESTING)
    foreach(textAloneTest IN ITEMS bitfield_mask flat_loads global_loads global_vcc_base packed_vertex_fetch provoking_vertex list_restart mesh depth_export_clamp stencil_ref_export sample_mask_multisample pixel_implicit_derivatives vop3_carry_out vop3_mad_i64)
        add_test(NAME agc_text_alone_${textAloneTest} COMMAND ${CMAKE_COMMAND} -E env --unset=APS5_VERIFY_MSL --unset=APS5_VERIFY_MSL_BINDINGS --unset=APS5_VERIFY_EXECUTION_VALUES
                $<TARGET_FILE:agc_driver_${textAloneTest}_tests>)
        set_tests_properties(agc_text_alone_${textAloneTest} PROPERTIES
                ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;ANYPS5_TEXT_ALONE=1"
                FAIL_REGULAR_EXPRESSION "SPIR-V modules written [1-9]"
                SKIP_RETURN_CODE 77 TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endforeach()
endif()
