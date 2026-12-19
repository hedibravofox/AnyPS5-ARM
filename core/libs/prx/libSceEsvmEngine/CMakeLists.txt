add_library(libSceEsvmEngine SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceEsvmEngine PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_esvm_engine_tests ${LIBS_INCLUDE_DIR}/tests/GuestEsvmEngine.cpp)
    target_include_directories(guest_esvm_engine_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_esvm_engine_tests PRIVATE libSceEsvmEngine libc)
    add_test(NAME guest_esvm_engine COMMAND guest_esvm_engine_tests)
endif()
