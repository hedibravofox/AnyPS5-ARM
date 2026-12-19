add_library(libSceIdu SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceIdu PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_idu_tests ${LIBS_INCLUDE_DIR}/tests/GuestIdu.cpp)
    target_include_directories(guest_idu_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_idu_tests PRIVATE libSceIdu libc)
    add_test(NAME guest_idu COMMAND guest_idu_tests)
endif()
