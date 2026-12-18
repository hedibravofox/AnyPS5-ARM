add_library(libSceUpdateService SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceUpdateService PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_update_service_tests ${LIBS_INCLUDE_DIR}/tests/GuestUpdateService.cpp)
    target_include_directories(guest_update_service_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_update_service_tests PRIVATE libSceUpdateService libc)
    add_test(NAME guest_update_service COMMAND guest_update_service_tests)
endif()
