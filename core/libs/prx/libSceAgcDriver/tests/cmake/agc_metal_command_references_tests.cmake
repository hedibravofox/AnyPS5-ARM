if(APPLE)
    add_test_executable(agc_metal_command_references_tests EXCLUDE_FROM_ALL
            tests/MetalCommandReferences.mm
    )

    set_source_files_properties(tests/MetalCommandReferences.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

    target_include_directories(agc_metal_command_references_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_command_references_tests PRIVATE
            libSceAgcDriver
            libc
            "-framework Metal"
            "-framework Foundation"
    )

    set_target_properties(agc_metal_command_references_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_command_references_tests)
    endif()
endif()
