add_library(libSceShare SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceShare PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_share_tests ${LIBS_INCLUDE_DIR}/tests/GuestShare.cpp)
    target_include_directories(guest_share_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_share_tests PRIVATE libSceShare)
    add_test(NAME guest_share COMMAND guest_share_tests)
endif()
