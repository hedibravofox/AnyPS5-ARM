if(APPLE)
    add_test_executable(agc_metal_loop_guard_tests EXCLUDE_FROM_ALL
            tests/MetalLoopGuard.cpp
            Execution/src/MetalLoopGuard.cpp
    )

    target_include_directories(agc_metal_loop_guard_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
    )

    set_target_properties(agc_metal_loop_guard_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_loop_guard_tests)
    endif()
endif()
