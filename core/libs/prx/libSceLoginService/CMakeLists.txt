add_library(libSceLoginService SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceLoginService PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_login_service_tests ${LIBS_INCLUDE_DIR}/tests/GuestLoginService.cpp)
    target_include_directories(guest_login_service_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_login_service_tests PRIVATE libSceLoginService libc)
    add_test(NAME guest_login_service COMMAND guest_login_service_tests)
endif()
