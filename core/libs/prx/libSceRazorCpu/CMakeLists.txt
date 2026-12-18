add_library(libSceRazorCpu SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceRazorCpu PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_razor_cpu_tests ${LIBS_INCLUDE_DIR}/tests/GuestRazorCpu.cpp)
    target_include_directories(guest_razor_cpu_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_razor_cpu_tests PRIVATE libSceRazorCpu)
    add_test(NAME guest_razor_cpu COMMAND guest_razor_cpu_tests)
endif()
