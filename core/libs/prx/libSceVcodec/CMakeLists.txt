add_library(libSceVcodec SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVcodec PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vcodec_tests ${LIBS_INCLUDE_DIR}/tests/GuestVcodec.cpp)
    target_include_directories(guest_vcodec_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vcodec_tests PRIVATE libSceVcodec libc)
    add_test(NAME guest_vcodec COMMAND guest_vcodec_tests)
endif()
