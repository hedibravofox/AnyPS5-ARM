add_library(libSceDataTransfer SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceDataTransfer PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_data_transfer_not_initialized_tests ${LIBS_INCLUDE_DIR}/tests/GuestDataTransferNotInitialized.cpp)
    target_include_directories(guest_data_transfer_not_initialized_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_data_transfer_not_initialized_tests PRIVATE libSceDataTransfer libc)
    add_test(NAME guest_data_transfer_not_initialized COMMAND guest_data_transfer_not_initialized_tests)
endif()
