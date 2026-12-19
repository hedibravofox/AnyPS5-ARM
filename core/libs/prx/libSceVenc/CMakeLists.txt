add_library(libSceVenc SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVenc PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_venc_tests ${LIBS_INCLUDE_DIR}/tests/GuestVenc.cpp)
    target_include_directories(guest_venc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_venc_tests PRIVATE libSceVenc libkernel libc)
    add_test(NAME guest_venc COMMAND guest_venc_tests)
endif()
