if(APPLE)
    add_test_executable(agc_metal_library_store_tests EXCLUDE_FROM_ALL
            tests/MetalLibraryStore.mm
    )

    set_source_files_properties(tests/MetalLibraryStore.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

    target_include_directories(agc_metal_library_store_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_library_store_tests PRIVATE
            libSceAgcDriver
            libc
            "-framework Metal"
            "-framework Foundation"
    )

    set_target_properties(agc_metal_library_store_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_library_store_tests)
    endif()
endif()
