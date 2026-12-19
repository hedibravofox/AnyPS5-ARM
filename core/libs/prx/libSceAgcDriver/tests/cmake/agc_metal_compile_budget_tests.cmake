if(APPLE)
    add_test_executable(agc_metal_compile_budget_tests EXCLUDE_FROM_ALL
            tests/MetalCompileBudget.mm
    )

    target_include_directories(agc_metal_compile_budget_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_compile_budget_tests PRIVATE
            "-framework Foundation"
    )

    set_source_files_properties(tests/MetalCompileBudget.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    set_target_properties(agc_metal_compile_budget_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_compile_budget_tests)
    endif()
endif()
