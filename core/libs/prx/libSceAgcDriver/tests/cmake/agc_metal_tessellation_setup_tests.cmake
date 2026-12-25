add_test_executable(agc_metal_tessellation_setup_tests EXCLUDE_FROM_ALL
        tests/MetalTessellationSetup.cpp
)

target_include_directories(agc_metal_tessellation_setup_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
)

target_link_libraries(agc_metal_tessellation_setup_tests PRIVATE libc)

set_target_properties(agc_metal_tessellation_setup_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_metal_tessellation_setup_tests)
endif()
