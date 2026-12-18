add_library(libSceDiscMap SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceDiscMap PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_disc_map_tests ${LIBS_INCLUDE_DIR}/tests/GuestDiscMap.cpp)
    target_include_directories(guest_disc_map_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_disc_map_tests PRIVATE libSceDiscMap libc)
    add_test(NAME guest_disc_map COMMAND guest_disc_map_tests)
endif()
