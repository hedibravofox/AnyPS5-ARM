add_library(libSceRudp SHARED EXCLUDE_FROM_ALL
        ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libkernel/Time/TimedWait.cpp
)
target_include_directories(libSceRudp PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceRudp PRIVATE libSceNet)

if(BUILD_TESTING)
    add_test_executable(guest_rudp_empty_poll_tests ${LIBS_INCLUDE_DIR}/tests/GuestRudpEmptyPoll.cpp)
    target_include_directories(guest_rudp_empty_poll_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_rudp_empty_poll_tests PRIVATE libSceRudp libkernel libc)
    add_test(NAME guest_rudp_empty_poll COMMAND guest_rudp_empty_poll_tests)
    set_tests_properties(guest_rudp_empty_poll PROPERTIES TIMEOUT 10)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_rudp_unconnected_tests ${LIBS_INCLUDE_DIR}/tests/GuestRudpUnconnected.cpp)
    target_include_directories(guest_rudp_unconnected_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_rudp_unconnected_tests PRIVATE libSceRudp libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_rudp_unconnected COMMAND guest_rudp_unconnected_tests)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_rudp_listen_tests ${LIBS_INCLUDE_DIR}/tests/GuestRudpListen.cpp)
    target_include_directories(guest_rudp_listen_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_rudp_listen_tests PRIVATE libSceRudp libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_rudp_listen COMMAND guest_rudp_listen_tests)
    set_tests_properties(guest_rudp_listen PROPERTIES TIMEOUT 20)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_rudp_local_info_tests ${LIBS_INCLUDE_DIR}/tests/GuestRudpLocalInfo.cpp)
    target_include_directories(guest_rudp_local_info_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_rudp_local_info_tests PRIVATE libSceRudp libSceNet libc)
    add_test(NAME guest_rudp_local_info COMMAND guest_rudp_local_info_tests)
    set_tests_properties(guest_rudp_local_info PROPERTIES TIMEOUT 20)
endif()
