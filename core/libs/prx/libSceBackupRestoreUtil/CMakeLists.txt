add_library(libSceBackupRestoreUtil SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceBackupRestoreUtil PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_backup_restore_util_tests ${LIBS_INCLUDE_DIR}/tests/GuestBackupRestoreUtil.cpp)
    target_include_directories(guest_backup_restore_util_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_backup_restore_util_tests PRIVATE libSceBackupRestoreUtil libc)
    add_test(NAME guest_backup_restore_util COMMAND guest_backup_restore_util_tests)
endif()
