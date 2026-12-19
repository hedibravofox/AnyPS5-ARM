target_sources(libSceFreeType PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/prx/libSceFreeType/src/PostScriptPrivate.cpp)

if(BUILD_TESTING)
    add_test_executable(guest_freetype_postscript_private_tests NO_RUNTIME_DLL_STAGING
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestFreeTypePostScriptPrivate.cpp
    )
    target_include_directories(guest_freetype_postscript_private_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_freetype_postscript_private_tests PRIVATE freetype ${CMAKE_DL_LIBS})
    add_dependencies(guest_freetype_postscript_private_tests libs)
    add_test(NAME guest_freetype_postscript_private COMMAND guest_freetype_postscript_private_tests $<TARGET_FILE:libSceFreeType> unpatched)
    add_test(NAME guest_freetype_postscript_private_nid COMMAND guest_freetype_postscript_private_tests ${PATCHED_DIR}/libSceFreeType.prx patched)
    set_tests_properties(guest_freetype_postscript_private guest_freetype_postscript_private_nid PROPERTIES TIMEOUT 20)
endif()
