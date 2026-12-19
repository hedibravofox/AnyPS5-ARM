add_library(libSceLoginMgrServer SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceLoginMgrServer PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_login_mgr_server_tests ${LIBS_INCLUDE_DIR}/tests/GuestLoginMgrServer.cpp)
    target_include_directories(guest_login_mgr_server_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_login_mgr_server_tests PRIVATE libSceLoginMgrServer libc)
    add_test(NAME guest_login_mgr_server COMMAND guest_login_mgr_server_tests)
endif()
