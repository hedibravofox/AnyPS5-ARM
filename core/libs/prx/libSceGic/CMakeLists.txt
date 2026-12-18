add_library(libSceGic SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceGic PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_gic_tests ${LIBS_INCLUDE_DIR}/tests/GuestGic.cpp)
    target_include_directories(guest_gic_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_gic_tests PRIVATE libSceGic libc)
    add_test(NAME guest_gic COMMAND guest_gic_tests)
endif()
