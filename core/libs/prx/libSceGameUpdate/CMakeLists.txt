add_library(libSceGameUpdate SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceGameUpdate PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_game_patch_tests ${LIBS_INCLUDE_DIR}/tests/GuestGameUpdate.cpp)
    target_include_directories(guest_game_patch_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_game_patch_tests PRIVATE libSceGameUpdate libc)
    add_test(NAME guest_gameupdate COMMAND guest_game_patch_tests)
endif()
