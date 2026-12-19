add_library(libSceMusicCoreInterface SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceMusicCoreInterface PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_music_core_interface_tests ${LIBS_INCLUDE_DIR}/tests/GuestMusicCoreInterface.cpp)
    target_include_directories(guest_music_core_interface_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_music_core_interface_tests PRIVATE libSceMusicCoreInterface libc)
    add_test(NAME guest_music_core_interface COMMAND guest_music_core_interface_tests)
endif()
