add_library(libSceCompanionHttpd SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceCompanionHttpd PRIVATE ${LIBS_INCLUDE_DIR})


if(BUILD_TESTING)
    add_test_executable(guest_companion_httpd_tests ${LIBS_INCLUDE_DIR}/tests/GuestCompanionHttpd.cpp)
    target_include_directories(guest_companion_httpd_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_companion_httpd_tests PRIVATE libSceCompanionHttpd libc)
    add_test(NAME guest_companion_httpd COMMAND guest_companion_httpd_tests)
endif()
