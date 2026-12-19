add_library(libScePfs SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libScePfs PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_pfs_tests ${LIBS_INCLUDE_DIR}/tests/GuestPfs.cpp)
    target_include_directories(guest_pfs_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_pfs_tests PRIVATE libScePfs libc)
    add_test(NAME guest_pfs COMMAND guest_pfs_tests)
endif()
