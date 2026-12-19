add_library(libSceVideoCoreInterface SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVideoCoreInterface PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_video_core_interface_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideoCoreInterface.cpp)
    target_include_directories(guest_video_core_interface_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_video_core_interface_tests PRIVATE libSceVideoCoreInterface libc)
    add_test(NAME guest_video_core_interface COMMAND guest_video_core_interface_tests)
endif()
