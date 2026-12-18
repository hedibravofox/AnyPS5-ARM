add_library(libSceVdecShevc SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVdecShevc PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vdec_shevc_tests ${LIBS_INCLUDE_DIR}/tests/GuestVdecShevc.cpp)
    target_include_directories(guest_vdec_shevc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vdec_shevc_tests PRIVATE libSceVdecShevc libc)
    add_test(NAME guest_vdec_shevc COMMAND guest_vdec_shevc_tests)
endif()
