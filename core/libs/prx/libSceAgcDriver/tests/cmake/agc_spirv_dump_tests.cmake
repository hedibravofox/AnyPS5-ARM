add_test_executable(agc_spirv_dump_tests EXCLUDE_FROM_ALL tests/SpirvDump.cpp)
target_link_libraries(agc_spirv_dump_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_spirv_dump_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_spirv_dump_tests)
    set_tests_properties(agc_spirv_dump PROPERTIES TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" RUN_SERIAL TRUE)
endif()
