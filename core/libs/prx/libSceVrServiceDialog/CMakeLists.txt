add_library(libSceVrServiceDialog SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVrServiceDialog PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vr_service_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestVrServiceDialog.cpp)
    target_include_directories(guest_vr_service_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vr_service_dialog_tests PRIVATE libSceVrServiceDialog)
    add_test(NAME guest_vr_service_dialog COMMAND guest_vr_service_dialog_tests)
endif()
