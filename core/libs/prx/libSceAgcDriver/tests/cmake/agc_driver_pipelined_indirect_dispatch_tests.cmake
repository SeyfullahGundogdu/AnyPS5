if(BUILD_TESTING)
    add_test(NAME agc_driver_pipelined_indirect_dispatch_off COMMAND agc_driver_pipelined_indirect_dispatch_tests)
    set_tests_properties(agc_driver_pipelined_indirect_dispatch_off PROPERTIES
            ENVIRONMENT "ANYPS5_NO_SHADER_CACHE=1;APS5_NO_PIPELINE_INDIRECT_DISPATCH=1" TIMEOUT 60 SKIP_RETURN_CODE 77)
    if(WIN32)
        set_tests_properties(agc_driver_pipelined_indirect_dispatch_off PROPERTIES ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
    endif()
endif()
