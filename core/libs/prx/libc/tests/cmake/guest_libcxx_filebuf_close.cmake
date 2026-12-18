if(TARGET file_streams_tests)
    add_test(NAME guest_libcxx_filebuf_close COMMAND file_streams_tests libcxx_filebuf_close.tmp --libcxx-filebuf-close)
    set_tests_properties(guest_libcxx_filebuf_close PROPERTIES TIMEOUT 20)
endif()
