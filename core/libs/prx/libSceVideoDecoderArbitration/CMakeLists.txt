add_library(libSceVideoDecoderArbitration SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVideoDecoderArbitration PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_video_decoder_arbitration_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideoDecoderArbitration.cpp)
    target_include_directories(guest_video_decoder_arbitration_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_video_decoder_arbitration_tests PRIVATE libSceVideoDecoderArbitration libc)
    add_test(NAME guest_video_decoder_arbitration COMMAND guest_video_decoder_arbitration_tests)
endif()
