add_test_executable(agc_gcn_image_format_tests EXCLUDE_FROM_ALL tests/GcnImageFormat.cpp)
target_link_libraries(agc_gcn_image_format_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_gcn_image_format_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_gcn_image_format_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_gcn_image_format COMMAND agc_gcn_image_format_tests)
endif()
