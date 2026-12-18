add_library(libSceSocialScreen SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceSocialScreen PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_social_screen_tests ${LIBS_INCLUDE_DIR}/tests/GuestSocialScreen.cpp)
    target_include_directories(guest_social_screen_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_social_screen_tests PRIVATE libSceSocialScreen)
    add_test(NAME guest_social_screen COMMAND guest_social_screen_tests)
endif()
