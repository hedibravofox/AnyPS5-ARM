add_library(libSceSulphaDrv SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceSulphaDrv PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_sulpha_config_tests ${LIBS_INCLUDE_DIR}/tests/GuestSulphaConfig.cpp)
    target_include_directories(guest_sulpha_config_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_sulpha_config_tests PRIVATE libSceSulphaDrv libc)
    add_test(NAME guest_sulpha_config COMMAND guest_sulpha_config_tests)

    add_test_executable(guest_sulpha_driver_tests ${LIBS_INCLUDE_DIR}/tests/GuestSulphaDriver.cpp)
    target_include_directories(guest_sulpha_driver_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_sulpha_driver_tests PRIVATE libSceSulphaDrv libc)
    add_test(NAME guest_sulpha_driver COMMAND guest_sulpha_driver_tests)
endif()
