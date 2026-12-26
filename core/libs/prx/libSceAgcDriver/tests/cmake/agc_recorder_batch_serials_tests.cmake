add_test_executable(agc_recorder_batch_serials_tests EXCLUDE_FROM_ALL tests/RecorderBatchSerials.cpp)
target_include_directories(agc_recorder_batch_serials_tests PRIVATE ${LIBS_INCLUDE_DIR} ${CMAKE_SOURCE_DIR}/core/shader/recompiler ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR})
target_link_libraries(agc_recorder_batch_serials_tests PRIVATE libSceAgcDriver libc)
set_target_properties(agc_recorder_batch_serials_tests PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    set_target_properties(agc_recorder_batch_serials_tests PROPERTIES EXCLUDE_FROM_ALL OFF)
    add_test(NAME agc_recorder_batch_serials COMMAND agc_recorder_batch_serials_tests)
endif()
