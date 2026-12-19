add_library(libSceVideoCoreServerInterface SHARED EXCLUDE_FROM_ALL
        ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
)

target_include_directories(libSceVideoCoreServerInterface PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_video_core_server_interface_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideoCoreServerInterface.cpp)
    target_include_directories(guest_video_core_server_interface_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_video_core_server_interface_tests PRIVATE libSceVideoCoreServerInterface libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_video_core_server_interface COMMAND guest_video_core_server_interface_tests)
    add_test_executable(guest_video_core_unavailable_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideoCoreUnavailable.cpp)
    target_include_directories(guest_video_core_unavailable_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_video_core_unavailable_tests PRIVATE libSceVideoCoreServerInterface libc)
    add_test(NAME guest_video_core_unavailable COMMAND guest_video_core_unavailable_tests)
endif()
