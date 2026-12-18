add_test_executable(agc_driver_msaa_layout_tests EXCLUDE_FROM_ALL
        tests/MultisampleTextureLayout.cpp
        Graphics/src/MultisampleTextureLayout.cpp
)
target_include_directories(agc_driver_msaa_layout_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
        ${CMAKE_SOURCE_DIR}/core/shader/recompiler
        ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
)
target_link_libraries(agc_driver_msaa_layout_tests PRIVATE libc)
set_target_properties(agc_driver_msaa_layout_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_driver_msaa_layout_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_driver_msaa_layout COMMAND agc_driver_msaa_layout_tests)
    set_tests_properties(agc_driver_msaa_layout PROPERTIES TIMEOUT 20)
endif()
