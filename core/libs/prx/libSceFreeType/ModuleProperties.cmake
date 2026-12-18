target_sources(libSceFreeType PRIVATE ${LIBS_INCLUDE_DIR}/prx/libSceFreeType/src/ModuleProperties.cpp)

if(BUILD_TESTING)
    add_test_executable(guest_freetype_module_properties_tests NO_RUNTIME_DLL_STAGING
        ${LIBS_INCLUDE_DIR}/tests/GuestFreeTypeModuleProperties.cpp)
    target_include_directories(guest_freetype_module_properties_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_freetype_module_properties_tests PRIVATE freetype ${CMAKE_DL_LIBS})
    add_dependencies(guest_freetype_module_properties_tests libs)
    add_test(NAME guest_freetype_module_properties COMMAND guest_freetype_module_properties_tests $<TARGET_FILE:libSceFreeType> unpatched)
    add_test(NAME guest_freetype_module_properties_nid COMMAND guest_freetype_module_properties_tests ${PATCHED_DIR}/libSceFreeType.prx patched)
    set_tests_properties(guest_freetype_module_properties guest_freetype_module_properties_nid PROPERTIES TIMEOUT 20)
endif()
