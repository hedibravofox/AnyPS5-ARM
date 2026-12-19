add_library(libSceRnpsAppMgr SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceRnpsAppMgr PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_rnps_app_mgr_tests ${LIBS_INCLUDE_DIR}/tests/GuestRnpsAppMgr.cpp)
    target_include_directories(guest_rnps_app_mgr_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_rnps_app_mgr_tests PRIVATE libSceRnpsAppMgr libc)
    add_test(NAME guest_rnps_app_mgr COMMAND guest_rnps_app_mgr_tests)
endif()
