target_sources(libSceLibreSsl PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/Cmac.cpp)
target_link_libraries(libSceLibreSsl PRIVATE mbedcrypto)

if(BUILD_TESTING)
    add_test_executable(guest_libressl_cmac_tests ${LIBS_INCLUDE_DIR}/tests/GuestLibreSslCmac.cpp)
    target_include_directories(guest_libressl_cmac_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_libressl_cmac_tests PRIVATE libSceLibreSsl libc mbedcrypto)
    add_test(NAME guest_libressl_cmac COMMAND guest_libressl_cmac_tests)

    add_test_executable(guest_libressl_cmac_patched_tests NO_RUNTIME_DLL_STAGING
        ${LIBS_INCLUDE_DIR}/tests/GuestLibreSslCmac.cpp)
    target_include_directories(guest_libressl_cmac_patched_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_compile_definitions(guest_libressl_cmac_patched_tests PRIVATE ANYPS5_CMAC_DYNAMIC)
    target_link_libraries(guest_libressl_cmac_patched_tests PRIVATE mbedcrypto ${CMAKE_DL_LIBS})
    add_custom_target(guest_libressl_cmac_patch DEPENDS ${PATCHED_DIR}/libSceLibreSsl.prx ${PATCHED_DIR}/libc.prx)
    add_dependencies(guest_libressl_cmac_patched_tests guest_libressl_cmac_patch)
    add_test(NAME guest_libressl_cmac_patched COMMAND guest_libressl_cmac_patched_tests ${PATCHED_DIR})
    set_tests_properties(guest_libressl_cmac guest_libressl_cmac_patched PROPERTIES TIMEOUT 30)
endif()
