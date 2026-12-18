add_library(libSceNpSpeechToText SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceNpSpeechToText PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_np_speech_to_text_tests ${LIBS_INCLUDE_DIR}/tests/GuestNpSpeechToText.cpp)
    target_include_directories(guest_np_speech_to_text_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_np_speech_to_text_tests PRIVATE libSceNpSpeechToText libc)
    add_test(NAME guest_np_speech_to_text COMMAND guest_np_speech_to_text_tests)
endif()
