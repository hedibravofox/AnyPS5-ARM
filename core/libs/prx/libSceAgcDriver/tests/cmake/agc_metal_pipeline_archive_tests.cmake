if(APPLE)
    add_test_executable(agc_metal_pipeline_archive_tests EXCLUDE_FROM_ALL
            tests/MetalPipelineArchive.mm
    )

    set_source_files_properties(tests/MetalPipelineArchive.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

    target_include_directories(agc_metal_pipeline_archive_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_pipeline_archive_tests PRIVATE
            libSceAgcDriver
            libc
            "-framework Metal"
            "-framework Foundation"
    )

    set(agcArchiveTestPlist ${CMAKE_CURRENT_BINARY_DIR}/agc_metal_pipeline_archive_tests.plist)
    file(WRITE ${agcArchiveTestPlist} "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>org.anyps5.pipelinearchivetest</string></dict></plist>\n")
    target_link_options(agc_metal_pipeline_archive_tests PRIVATE "LINKER:-sectcreate,__TEXT,__info_plist,${agcArchiveTestPlist}")
    set_target_properties(agc_metal_pipeline_archive_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_pipeline_archive_tests)
    endif()
endif()
