add_library(libSceAbstractTwitter SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAbstractTwitter PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_abstract_twitter_tests ${LIBS_INCLUDE_DIR}/tests/GuestAbstractTwitter.cpp)
    target_include_directories(guest_abstract_twitter_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_abstract_twitter_tests PRIVATE libSceAbstractTwitter libc)
    add_test(NAME guest_abstract_twitter COMMAND guest_abstract_twitter_tests)
endif()
