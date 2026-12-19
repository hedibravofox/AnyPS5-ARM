add_library(libSceRemotePlayClientIpc SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceRemotePlayClientIpc PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_remote_play_client_ipc_tests ${LIBS_INCLUDE_DIR}/tests/GuestRemotePlayClientIpc.cpp)
    target_include_directories(guest_remote_play_client_ipc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_remote_play_client_ipc_tests PRIVATE libSceRemotePlayClientIpc libc)
    add_test(NAME guest_remote_play_client_ipc COMMAND guest_remote_play_client_ipc_tests)
endif()
