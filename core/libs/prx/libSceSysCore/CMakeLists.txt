add_library(libSceSysCore SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceSysCore PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_sys_core_tests ${LIBS_INCLUDE_DIR}/tests/GuestSysCore.cpp)
    target_include_directories(guest_sys_core_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_sys_core_tests PRIVATE libSceSysCore libc)
    add_test(NAME guest_sys_core COMMAND guest_sys_core_tests)
endif()
