add_library(libSceNpPartner001 SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceNpPartner001 PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_np_partner_tests ${LIBS_INCLUDE_DIR}/tests/GuestNpPartner.cpp)
    target_include_directories(guest_np_partner_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_np_partner_tests PRIVATE libSceNpPartner001 libc)
    add_test(NAME guest_np_partner COMMAND guest_np_partner_tests)
endif()
