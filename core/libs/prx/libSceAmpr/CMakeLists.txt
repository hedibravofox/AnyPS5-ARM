add_library(libSceAmpr SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAmpr PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceAmpr PRIVATE libkernel libc)

if(BUILD_TESTING)
    add_test_executable(guest_ampr_tests ${LIBS_INCLUDE_DIR}/tests/GuestAmpr.cpp)
    target_include_directories(guest_ampr_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ampr_tests PRIVATE libSceAmpr libkernel libc)
    add_test_executable(guest_ampr_div_and_buffer_size_tests ${LIBS_INCLUDE_DIR}/tests/GuestAmprDivAndBufferSize.cpp)
    target_include_directories(guest_ampr_div_and_buffer_size_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ampr_div_and_buffer_size_tests PRIVATE libSceAmpr libkernel libc)
    add_test(NAME guest_ampr_div_and_buffer_size COMMAND guest_ampr_div_and_buffer_size_tests)
    set_tests_properties(guest_ampr_div_and_buffer_size PROPERTIES TIMEOUT 20)

    add_test(NAME guest_ampr_markers COMMAND guest_ampr_tests)

    add_test_executable(guest_amm_placement_tests ${LIBS_INCLUDE_DIR}/tests/GuestAmmPlacement.cpp)
    target_include_directories(guest_amm_placement_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_amm_placement_tests PRIVATE libSceAmpr libkernel libc)
    add_test(NAME guest_amm_placement COMMAND guest_amm_placement_tests)
    set_tests_properties(guest_amm_placement PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)

    add_test_executable(guest_ampr_threads_tests ${LIBS_INCLUDE_DIR}/tests/GuestAmprThreads.cpp)
    target_include_directories(guest_ampr_threads_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ampr_threads_tests PRIVATE libSceAmpr libkernel libc)
    add_test(NAME guest_ampr_threads COMMAND guest_ampr_threads_tests)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        enable_language(ASM)
        add_test_executable(guest_ampr_cpp_error_tests
            ${LIBS_INCLUDE_DIR}/tests/GuestAmprCppError.cpp
            ${LIBS_INCLUDE_DIR}/tests/GuestAmprCppError.S)
        target_include_directories(guest_ampr_cpp_error_tests PRIVATE ${LIBS_INCLUDE_DIR})
        target_link_libraries(guest_ampr_cpp_error_tests PRIVATE libSceAmpr libkernel libc)
        add_test(NAME guest_ampr_cpp_error COMMAND guest_ampr_cpp_error_tests)
        set_tests_properties(guest_ampr_cpp_error PROPERTIES TIMEOUT 10)
    endif()
endif()
