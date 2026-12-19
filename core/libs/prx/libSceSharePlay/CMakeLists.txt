add_library(libSceSharePlay SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceSharePlay PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_share_play_tests ${LIBS_INCLUDE_DIR}/tests/GuestSharePlay.cpp)
    target_include_directories(guest_share_play_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_share_play_tests PRIVATE libSceSharePlay libc)
    add_test(NAME guest_share_play COMMAND guest_share_play_tests)
endif()
