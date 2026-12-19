add_test_executable(agc_write_tracking_tests EXCLUDE_FROM_ALL
        tests/WriteTracking.cpp
        Execution/src/GuestMemory.cpp
        Execution/src/PerformanceTraceThread.cpp
)
target_include_directories(agc_write_tracking_tests PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(agc_write_tracking_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_write_tracking_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_write_tracking_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_write_tracking COMMAND agc_write_tracking_tests)
    set_tests_properties(agc_write_tracking PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME agc_write_tracking_generation_wrap COMMAND agc_write_tracking_tests --generation-wrap)
    set_tests_properties(agc_write_tracking_generation_wrap PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 20)
    add_test(NAME agc_write_tracking_mark_order COMMAND agc_write_tracking_tests --mark-order)
    set_tests_properties(agc_write_tracking_mark_order PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 20)
    add_test(NAME agc_write_tracking_untrapped_imports COMMAND agc_write_tracking_tests --untrapped-imports)
    set_tests_properties(agc_write_tracking_untrapped_imports PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME agc_write_tracking_import_over_read_traps COMMAND agc_write_tracking_tests --import-over-read-traps)
        set_tests_properties(agc_write_tracking_import_over_read_traps PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME agc_write_tracking_import_keeps_read_traps COMMAND agc_write_tracking_tests --import-keeps-read-traps)
        set_tests_properties(agc_write_tracking_import_keeps_read_traps PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
    endif()
endif()
