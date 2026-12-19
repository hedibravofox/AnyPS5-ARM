add_library(libSceDiscId SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceDiscId PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_disc_id_tests ${LIBS_INCLUDE_DIR}/tests/GuestDiscId.cpp)
    target_include_directories(guest_disc_id_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_disc_id_tests PRIVATE libSceDiscId libc)
    add_test(NAME guest_disc_id COMMAND guest_disc_id_tests)
endif()
