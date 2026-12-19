add_library(libSceShellUIUtil SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceShellUIUtil PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_shell_ui_util_tests ${LIBS_INCLUDE_DIR}/tests/GuestShellUIUtil.cpp)
    target_include_directories(guest_shell_ui_util_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_shell_ui_util_tests PRIVATE libSceShellUIUtil libc)
    add_test(NAME guest_shell_ui_util COMMAND guest_shell_ui_util_tests)
endif()
