add_library(libSceCdlgPlayerReview SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceCdlgPlayerReview PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceCdlgPlayerReview PRIVATE libSceUserService)


if(BUILD_TESTING)
    add_test_executable(guest_player_review_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestPlayerReviewDialog.cpp)
    target_include_directories(guest_player_review_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_player_review_dialog_tests PRIVATE libSceCdlgPlayerReview libSceUserService)
    add_test(NAME guest_player_review_dialog COMMAND guest_player_review_dialog_tests)
endif()
