add_library(libSceFlexContent SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceFlexContent PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_flex_content_tests ${LIBS_INCLUDE_DIR}/tests/GuestFlexContent.cpp)
    target_include_directories(guest_flex_content_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_flex_content_tests PRIVATE libSceFlexContent libc)
    add_test(NAME guest_flex_content COMMAND guest_flex_content_tests)
endif()
