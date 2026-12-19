add_library(libSceVnaWebsocket SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVnaWebsocket PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vna_websocket_tests ${LIBS_INCLUDE_DIR}/tests/GuestVnaWebsocket.cpp)
    target_include_directories(guest_vna_websocket_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vna_websocket_tests PRIVATE libSceVnaWebsocket libc)
    add_test(NAME guest_vna_websocket COMMAND guest_vna_websocket_tests)
endif()
