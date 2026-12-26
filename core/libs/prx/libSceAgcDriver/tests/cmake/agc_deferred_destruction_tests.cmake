add_test_executable(agc_deferred_destruction_tests EXCLUDE_FROM_ALL tests/DeferredDestruction.cpp)
target_include_directories(agc_deferred_destruction_tests PRIVATE ${LIBS_INCLUDE_DIR} ${CMAKE_SOURCE_DIR}/core/shader/recompiler ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR})
target_link_libraries(agc_deferred_destruction_tests PRIVATE libSceAgcDriver libc)
set_target_properties(agc_deferred_destruction_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_deferred_destruction_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_deferred_destruction COMMAND agc_deferred_destruction_tests)
    add_test(NAME agc_deferred_memory_accounting COMMAND agc_deferred_destruction_tests --memory-accounting)
    set_tests_properties(agc_deferred_memory_accounting PROPERTIES ENVIRONMENT "APS5_TRACE_MEMORY_BUDGET=1" TIMEOUT 30)
    add_test(NAME agc_metal_memory_report COMMAND agc_deferred_destruction_tests --metal-memory-report)
    set_tests_properties(agc_metal_memory_report PROPERTIES ENVIRONMENT "APS5_TRACE_MEMORY_BUDGET=1"
        PASS_REGULAR_EXPRESSION "heap=0 budget=100663296 usage=41943040 allocated=29360128 active=29360128 retained=0 unattributed_usage=12582912 tracked_above_usage=0 complete=1.*category=\"report buffer\" active=12582912 retained=0.*category=\"report image\" active=16777216 retained=0.*caches sampled_live=5 storage_cached=6 limit_each=7.*sampled-cache entries=21 host_copies=22 spare_copies=23 page_digests=24.*metal-layer argument_buffers=11 command_scratch=12 pipelines=13 libraries=14 library_sources=19.*process footprint=15 compressed=16 heap_in_use=17 heap_reserved=18.*late-free buffers=1 images=2 views=3 samplers=4 memory=3 bytes=12582912 untracked=1 oldest_ms="
        FAIL_REGULAR_EXPRESSION "FAIL:" TIMEOUT 30)
endif()
