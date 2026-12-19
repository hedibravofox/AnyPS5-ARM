add_library(libSceHidControl SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceHidControl PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_hid_control_tests ${LIBS_INCLUDE_DIR}/tests/GuestHidControl.cpp)
    target_include_directories(guest_hid_control_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_hid_control_tests PRIVATE libSceHidControl libc)
    add_test(NAME guest_hid_control COMMAND guest_hid_control_tests)
endif()
