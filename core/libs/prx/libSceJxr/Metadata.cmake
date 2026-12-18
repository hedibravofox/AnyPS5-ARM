add_library(jxr_metadata_native STATIC
    src/MetadataGlue.c
    src/NativeMetadata.c)
configure_jxr_native(jxr_metadata_native)
target_link_libraries(jxr_metadata_native PRIVATE jxr)
target_sources(libSceJxr PRIVATE src/Metadata.cpp)
target_link_libraries(libSceJxr PRIVATE jxr_metadata_native)

if(BUILD_TESTING)
    add_test_executable(guest_jxr_metadata_tests tests/Metadata.cpp)
    target_include_directories(guest_jxr_metadata_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_jxr_metadata_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(jxr_metadata_patched DEPENDS ${PATCHED_DIR}/libSceJxr.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_jxr_metadata_tests jxr_metadata_patched)
    add_test(NAME guest_jxr_metadata COMMAND guest_jxr_metadata_tests
        $<TARGET_FILE:libc> $<TARGET_FILE:libSceJxr> FreeDescMetadata_nid_postfix)
    add_test(NAME guest_jxr_metadata_patched COMMAND guest_jxr_metadata_tests
        ${LIBC_PATCHED} ${PATCHED_DIR}/libSceJxr.prx "XmDuKlVaRuo")
    set_tests_properties(guest_jxr_metadata guest_jxr_metadata_patched PROPERTIES TIMEOUT 20)
endif()
