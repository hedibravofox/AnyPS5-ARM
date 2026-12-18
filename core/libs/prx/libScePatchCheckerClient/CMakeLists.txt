add_library(libScePatchCheckerClient SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libScePatchCheckerClient PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_patch_checker_client_tests ${LIBS_INCLUDE_DIR}/tests/GuestPatchCheckerClient.cpp)
    target_include_directories(guest_patch_checker_client_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_patch_checker_client_tests PRIVATE libScePatchCheckerClient libc)
    add_test(NAME guest_patch_checker_client COMMAND guest_patch_checker_client_tests)
endif()
