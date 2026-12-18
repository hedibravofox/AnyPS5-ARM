add_library(libSceVdecwrap SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVdecwrap PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vdecwrap_argument_checks_tests ${LIBS_INCLUDE_DIR}/tests/GuestVdecwrapArgumentChecks.cpp)
    target_include_directories(guest_vdecwrap_argument_checks_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vdecwrap_argument_checks_tests PRIVATE libSceVdecwrap libc)
    add_test(NAME guest_vdecwrap_argument_checks COMMAND guest_vdecwrap_argument_checks_tests)
endif()
