add_library(libSceNpTextToSpeech SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceNpTextToSpeech PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_np_text_to_speech_tests ${LIBS_INCLUDE_DIR}/tests/GuestNpTextToSpeech.cpp)
    target_include_directories(guest_np_text_to_speech_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_np_text_to_speech_tests PRIVATE libSceNpTextToSpeech libc)
    add_test(NAME guest_np_text_to_speech COMMAND guest_np_text_to_speech_tests)
endif()
