add_library(libSceBluetoothHid SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceBluetoothHid PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_bluetooth_hid_tests ${LIBS_INCLUDE_DIR}/tests/GuestBluetoothHid.cpp)
    target_include_directories(guest_bluetooth_hid_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_bluetooth_hid_tests PRIVATE libSceBluetoothHid libc)
    add_test(NAME guest_bluetooth_hid COMMAND guest_bluetooth_hid_tests)
endif()
