if(APPLE)
    add_test_executable(agc_metal_msl_module_tests EXCLUDE_FROM_ALL
            tests/MetalMslModule.cpp
    )

    target_include_directories(agc_metal_msl_module_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_msl_module_tests PRIVATE
            libSceAgcDriver
            libc
    )

    set_target_properties(agc_metal_msl_module_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_msl_module_tests)
        add_test(NAME agc_metal_msl_missing_slot COMMAND agc_metal_msl_module_tests --missing-slot-stops)
        set_tests_properties(agc_metal_msl_missing_slot PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    endif()
endif()
