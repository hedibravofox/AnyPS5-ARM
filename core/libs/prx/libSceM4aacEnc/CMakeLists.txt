add_library(libSceM4aacEnc SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceM4aacEnc PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_m4aac_enc_tests ${LIBS_INCLUDE_DIR}/tests/GuestM4aacEnc.cpp)
    target_include_directories(guest_m4aac_enc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_m4aac_enc_tests PRIVATE libSceM4aacEnc libc)
    add_test(NAME guest_m4aac_enc COMMAND guest_m4aac_enc_tests)
endif()
