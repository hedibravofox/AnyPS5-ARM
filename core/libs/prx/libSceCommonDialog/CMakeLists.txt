add_library(libSceCommonDialog SHARED EXCLUDE_FROM_ALL Export.cpp InventoryExports.cpp AdditionalExports.cpp)
target_include_directories(libSceCommonDialog PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_common_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestCommonDialog.cpp)
    target_include_directories(guest_common_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_common_dialog_tests PRIVATE libSceCommonDialog libc)
    add_test(NAME guest_common_dialog COMMAND guest_common_dialog_tests)
endif()
