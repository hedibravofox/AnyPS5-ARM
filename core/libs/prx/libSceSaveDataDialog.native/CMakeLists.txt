include(${CMAKE_CURRENT_SOURCE_DIR}/SaveDataDialogLibrary.cmake)
add_sce_savedata_dialog_library(libSceSaveDataDialog.native)

if(BUILD_TESTING)
    add_test_executable(guest_savedata_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestSaveDataDialog.cpp)
    target_include_directories(guest_savedata_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_savedata_dialog_tests PRIVATE libSceSaveDataDialog.native libc)
    add_test(NAME guest_savedata_dialog COMMAND guest_savedata_dialog_tests)
endif()
