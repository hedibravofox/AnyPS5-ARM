add_library(libSceUrlConfigResolver SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceUrlConfigResolver PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_url_config_resolver_tests ${LIBS_INCLUDE_DIR}/tests/GuestUrlConfigResolver.cpp)
    target_include_directories(guest_url_config_resolver_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_url_config_resolver_tests PRIVATE libSceUrlConfigResolver libc)
    add_test(NAME guest_url_config_resolver COMMAND guest_url_config_resolver_tests)
endif()
