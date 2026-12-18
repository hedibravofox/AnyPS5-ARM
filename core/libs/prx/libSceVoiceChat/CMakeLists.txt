add_library(libSceVoiceChat SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVoiceChat PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_voice_chat_tests ${LIBS_INCLUDE_DIR}/tests/GuestVoiceChat.cpp)
    target_include_directories(guest_voice_chat_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_voice_chat_tests PRIVATE libSceVoiceChat libc)
    add_test(NAME guest_voice_chat COMMAND guest_voice_chat_tests)
endif()
