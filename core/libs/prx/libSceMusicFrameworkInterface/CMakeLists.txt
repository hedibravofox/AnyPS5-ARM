add_library(libSceMusicFrameworkInterface SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceMusicFrameworkInterface PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_music_framework_interface_tests ${LIBS_INCLUDE_DIR}/tests/GuestMusicFrameworkInterface.cpp)
    target_include_directories(guest_music_framework_interface_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_music_framework_interface_tests PRIVATE libSceMusicFrameworkInterface libc)
    add_test(NAME guest_music_framework_interface COMMAND guest_music_framework_interface_tests)
endif()
