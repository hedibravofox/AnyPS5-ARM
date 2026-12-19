add_library(libSceCustomMusicAudioOut SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceCustomMusicAudioOut PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_custom_music_audio_out_tests ${LIBS_INCLUDE_DIR}/tests/GuestCustomMusicAudioOut.cpp)
    target_include_directories(guest_custom_music_audio_out_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_custom_music_audio_out_tests PRIVATE libSceCustomMusicAudioOut libc)
    add_test(NAME guest_custom_music_audio_out COMMAND guest_custom_music_audio_out_tests)

    add_test_executable(guest_custom_music_volume_rounding_tests ${LIBS_INCLUDE_DIR}/tests/GuestCustomMusicVolumeRounding.cpp)
    target_include_directories(guest_custom_music_volume_rounding_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_custom_music_volume_rounding_tests PRIVATE libSceCustomMusicAudioOut libc)
    add_test(NAME guest_custom_music_volume_rounding COMMAND guest_custom_music_volume_rounding_tests)
endif()
