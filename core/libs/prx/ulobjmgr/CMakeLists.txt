add_library(ulobjmgr SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(ulobjmgr PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_ulobjmgr_tests ${LIBS_INCLUDE_DIR}/tests/GuestUlobjmgr.cpp)
    target_include_directories(guest_ulobjmgr_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ulobjmgr_tests PRIVATE ulobjmgr)
    add_test(NAME guest_ulobjmgr COMMAND guest_ulobjmgr_tests)
endif()
