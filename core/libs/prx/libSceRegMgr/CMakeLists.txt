add_library(libSceRegMgr SHARED EXCLUDE_FROM_ALL Export.cpp InventoryExports.cpp)
target_include_directories(libSceRegMgr PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_regmgr_tests ${LIBS_INCLUDE_DIR}/tests/GuestRegMgr.cpp)
    target_include_directories(guest_regmgr_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_regmgr_tests PRIVATE libSceRegMgr libc)
    add_test(NAME guest_regmgr COMMAND guest_regmgr_tests)
endif()
