add_library(libSceAbstractLocal SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAbstractLocal PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_abstract_local_tests ${LIBS_INCLUDE_DIR}/tests/GuestAbstractLocal.cpp)
    target_include_directories(guest_abstract_local_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_abstract_local_tests PRIVATE libSceAbstractLocal libc)
    add_test(NAME guest_abstract_local COMMAND guest_abstract_local_tests)
endif()
