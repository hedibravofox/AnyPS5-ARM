add_library(libSceVnaInternal SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVnaInternal PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vna_internal_tests ${LIBS_INCLUDE_DIR}/tests/GuestVnaInternal.cpp)
    target_include_directories(guest_vna_internal_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vna_internal_tests PRIVATE libSceVnaInternal libc)
    add_test(NAME guest_vna_internal COMMAND guest_vna_internal_tests)
endif()
