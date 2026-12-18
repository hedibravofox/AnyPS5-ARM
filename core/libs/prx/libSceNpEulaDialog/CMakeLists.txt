add_library(libSceNpEulaDialog SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceNpEulaDialog PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_np_eula_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestNpEulaDialog.cpp)
    target_include_directories(guest_np_eula_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_np_eula_dialog_tests PRIVATE libSceNpEulaDialog)
    add_test(NAME guest_np_eula_dialog COMMAND guest_np_eula_dialog_tests)
endif()
