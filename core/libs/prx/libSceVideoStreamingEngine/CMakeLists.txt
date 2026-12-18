add_library(libSceVideoStreamingEngine SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVideoStreamingEngine PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_video_streaming_engine_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideoStreamingEngine.cpp)
    target_include_directories(guest_video_streaming_engine_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_video_streaming_engine_tests PRIVATE libSceVideoStreamingEngine libc)
    add_test(NAME guest_video_streaming_engine COMMAND guest_video_streaming_engine_tests)
endif()
