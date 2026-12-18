add_library(libSceGameLiveStreaming SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceGameLiveStreaming PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_game_live_streaming_before_init_tests ${LIBS_INCLUDE_DIR}/tests/GuestGameLiveStreamingBeforeInit.cpp)
    target_include_directories(guest_game_live_streaming_before_init_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_game_live_streaming_before_init_tests PRIVATE libSceGameLiveStreaming libc)
    add_test(NAME guest_game_live_streaming_before_init COMMAND guest_game_live_streaming_before_init_tests)
endif()
