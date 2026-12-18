add_library(libScePlayReady2 SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libScePlayReady2 PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_play_ready2_tests ${LIBS_INCLUDE_DIR}/tests/GuestPlayReady2.cpp)
    target_include_directories(guest_play_ready2_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_play_ready2_tests PRIVATE libScePlayReady2 libc)
    add_test(NAME guest_play_ready2 COMMAND guest_play_ready2_tests)
endif()
