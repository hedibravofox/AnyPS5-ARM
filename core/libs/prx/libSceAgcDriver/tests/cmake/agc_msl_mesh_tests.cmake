add_test_executable(agc_msl_mesh_tests EXCLUDE_FROM_ALL tests/MslMesh.cpp)
target_link_libraries(agc_msl_mesh_tests PRIVATE shader_recompiler_agc_driver libc)
set_target_properties(agc_msl_mesh_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    agc_add_default_test(agc_msl_mesh_tests)
endif()
