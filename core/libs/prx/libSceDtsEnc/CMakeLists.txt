add_library(libSceDtsEnc SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceDtsEnc PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_dts_enc_tests ${LIBS_INCLUDE_DIR}/tests/GuestDtsEnc.cpp)
    target_include_directories(guest_dts_enc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_dts_enc_tests PRIVATE libSceDtsEnc libc)
    add_test(NAME guest_dts_enc COMMAND guest_dts_enc_tests)
endif()
