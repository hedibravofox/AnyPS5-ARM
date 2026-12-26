add_test_executable(agc_metal_submit_queue_tests EXCLUDE_FROM_ALL
        tests/MetalSubmitQueue.mm
)

target_include_directories(agc_metal_submit_queue_tests PRIVATE
        ${LIBS_INCLUDE_DIR}
        ${CMAKE_SOURCE_DIR}/core/shader/recompiler
        ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
)

target_link_libraries(agc_metal_submit_queue_tests PRIVATE
        libSceAgcDriver
        libc
        "-framework Metal"
        "-framework Foundation"
)

set_source_files_properties(tests/MetalSubmitQueue.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc;-Wno-protocol;-Wno-objc-protocol-property-synthesis")
set_target_properties(agc_metal_submit_queue_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_metal_submit_queue_tests)
    set_tests_properties(agc_metal_submit_queue PROPERTIES TIMEOUT 60)
endif()
