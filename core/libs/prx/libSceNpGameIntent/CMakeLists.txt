add_library(libSceNpGameIntent SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceNpGameIntent PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_np_session_service_not_initialized_tests ${LIBS_INCLUDE_DIR}/tests/GuestNpSessionServiceNotInitialized.cpp)
    target_include_directories(guest_np_session_service_not_initialized_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_np_session_service_not_initialized_tests PRIVATE libSceNpGameIntent libc)
    add_test(NAME guest_np_session_service_not_initialized COMMAND guest_np_session_service_not_initialized_tests)
endif()
