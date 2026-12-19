add_library(libSceMbus SHARED EXCLUDE_FROM_ALL Export.cpp PendingExports.cpp)
target_include_directories(libSceMbus PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_mbus_tests ${LIBS_INCLUDE_DIR}/tests/GuestMbus.cpp)
    target_include_directories(guest_mbus_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_mbus_tests PRIVATE libSceMbus libc)
    add_test(NAME guest_mbus COMMAND guest_mbus_tests)
endif()
