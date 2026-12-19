add_library(libSceImeBackend SHARED EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../libSceImeDialog/src/PadKeyboard.cpp)
target_include_directories(libSceImeBackend PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_ime_backend_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeBackend.cpp)
    target_include_directories(guest_ime_backend_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ime_backend_tests PRIVATE libSceImeBackend libc)
    add_test(NAME guest_ime_backend COMMAND guest_ime_backend_tests)

    add_test_executable(guest_ime_backend_state_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeBackendState.cpp)
    target_include_directories(guest_ime_backend_state_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ime_backend_state_tests PRIVATE libSceImeBackend libc)
    add_test(NAME guest_ime_backend_state COMMAND guest_ime_backend_state_tests)
endif()
