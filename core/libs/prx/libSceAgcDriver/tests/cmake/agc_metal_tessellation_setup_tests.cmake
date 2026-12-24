add_test_executable(agc_metal_tessellation_setup_tests EXCLUDE_FROM_ALL
        tests/MetalTessellationSetup.mm
)

target_include_directories(agc_metal_tessellation_setup_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
)

target_link_libraries(agc_metal_tessellation_setup_tests PRIVATE
        libSceAgcDriver
        SDL2-static
        libc
        "-framework Metal"
        "-framework Foundation"
)

set_source_files_properties(tests/MetalTessellationSetup.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
set_target_properties(agc_metal_tessellation_setup_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_metal_tessellation_setup_tests)
endif()
