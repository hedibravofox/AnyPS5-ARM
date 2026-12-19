add_library(libSceSystemLogger2NativeQueueClient SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceSystemLogger2NativeQueueClient PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_system_logger2_nqc_tests ${LIBS_INCLUDE_DIR}/tests/GuestSystemLogger2NativeQueueClient.cpp)
    target_include_directories(guest_system_logger2_nqc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_system_logger2_nqc_tests PRIVATE libSceSystemLogger2NativeQueueClient libc)
    add_test(NAME guest_system_logger2_nqc COMMAND guest_system_logger2_nqc_tests)
endif()
