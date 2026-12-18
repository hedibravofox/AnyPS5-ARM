add_library(libSceTtsEngine SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceTtsEngine PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_tts_engine_tests ${LIBS_INCLUDE_DIR}/tests/GuestTtsEngine.cpp)
    target_include_directories(guest_tts_engine_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_tts_engine_tests PRIVATE libSceTtsEngine libc)
    add_test(NAME guest_tts_engine COMMAND guest_tts_engine_tests)
endif()
