if(BUILD_TESTING)
    add_test_executable(agc_descriptor_cache_failure_tests
        tests/DescriptorCacheFailure.cpp
        $<FILTER:$<TARGET_OBJECTS:libSceAgcDriver>,INCLUDE,/Graphics/src/DescriptorValidation\\.cpp\\.>
        $<FILTER:$<TARGET_OBJECTS:libSceAgcDriver>,INCLUDE,/Graphics/src/ShaderResources\\.cpp\\.>)
    target_include_directories(agc_descriptor_cache_failure_tests PRIVATE
        $<TARGET_PROPERTY:libSceAgcDriver,INCLUDE_DIRECTORIES>)
    target_link_libraries(agc_descriptor_cache_failure_tests PRIVATE libSceAgcDriver shader_recompiler_agc_driver libc libkernel)
    add_test(NAME agc_descriptor_cache_failure COMMAND agc_descriptor_cache_failure_tests)
    set_tests_properties(agc_descriptor_cache_failure PROPERTIES TIMEOUT 20)
endif()
