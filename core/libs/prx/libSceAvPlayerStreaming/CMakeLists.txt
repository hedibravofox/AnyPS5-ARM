add_library(libSceAvPlayerStreaming SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAvPlayerStreaming PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_av_player_streaming_tests ${LIBS_INCLUDE_DIR}/tests/GuestAvPlayerStreaming.cpp)
    target_include_directories(guest_av_player_streaming_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_av_player_streaming_tests PRIVATE libSceAvPlayerStreaming libc)
    add_test(NAME guest_av_player_streaming COMMAND guest_av_player_streaming_tests)
endif()
