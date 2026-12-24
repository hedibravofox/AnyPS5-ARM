add_test_executable(agc_barrier_flow_tests EXCLUDE_FROM_ALL tests/BarrierFlowTests.cpp)
target_link_libraries(agc_barrier_flow_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_barrier_flow_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_barrier_flow_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_barrier_flow COMMAND agc_barrier_flow_tests)
    set_tests_properties(agc_barrier_flow PROPERTIES ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1")
endif()
