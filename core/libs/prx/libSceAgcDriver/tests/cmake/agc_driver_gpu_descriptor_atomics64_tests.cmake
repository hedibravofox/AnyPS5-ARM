if(BUILD_TESTING)
    set_tests_properties(agc_driver_gpu_descriptor_atomics64 PROPERTIES TIMEOUT 30)
    add_test(NAME agc_driver_gpu_descriptor_atomics64_locked COMMAND agc_driver_gpu_descriptor_atomics64_tests --locked)
    set_tests_properties(agc_driver_gpu_descriptor_atomics64_locked PROPERTIES
        ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1" SKIP_RETURN_CODE 77 TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
