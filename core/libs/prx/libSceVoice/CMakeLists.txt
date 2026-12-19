add_library(libSceVoice SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVoice PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_voice_tests ${LIBS_INCLUDE_DIR}/tests/GuestVoice.cpp)
    target_include_directories(guest_voice_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_voice_tests PRIVATE libSceVoice libc)
    add_test(NAME guest_voice COMMAND guest_voice_tests)

    add_test_executable(guest_voice_extras_tests ${LIBS_INCLUDE_DIR}/tests/GuestVoiceExtras.cpp)
    target_include_directories(guest_voice_extras_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_voice_extras_tests PRIVATE libSceVoice libc)
    add_test(NAME guest_voice_extras COMMAND guest_voice_extras_tests)
endif()
