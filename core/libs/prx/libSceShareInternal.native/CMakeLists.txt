add_library(libSceShareInternal.native SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceShareInternal.native PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_share_internal_native_tests ${LIBS_INCLUDE_DIR}/tests/GuestShareInternalNative.cpp)
    target_include_directories(guest_share_internal_native_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_share_internal_native_tests PRIVATE libSceShareInternal.native libc)
    add_test(NAME guest_share_internal_native COMMAND guest_share_internal_native_tests)
endif()
