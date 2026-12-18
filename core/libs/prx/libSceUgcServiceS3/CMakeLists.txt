add_library(libSceUgcServiceS3 SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceUgcServiceS3 PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_ugc_service_s3_tests ${LIBS_INCLUDE_DIR}/tests/GuestUgcServiceS3.cpp)
    target_include_directories(guest_ugc_service_s3_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ugc_service_s3_tests PRIVATE libSceUgcServiceS3 libc)
    add_test(NAME guest_ugc_service_s3 COMMAND guest_ugc_service_s3_tests)
endif()
