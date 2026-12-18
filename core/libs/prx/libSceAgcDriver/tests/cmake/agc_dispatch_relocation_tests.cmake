if(BUILD_TESTING)
    add_test_executable(agc_dispatch_relocation_tests tests/DispatchRelocation.cpp)
    target_include_directories(agc_dispatch_relocation_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            $<TARGET_PROPERTY:shader_recompiler_agc_driver,INTERFACE_INCLUDE_DIRECTORIES>
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR})
    target_link_libraries(agc_dispatch_relocation_tests PRIVATE libSceAgcDriver libc)
    set_target_properties(agc_dispatch_relocation_tests PROPERTIES CXX_EXTENSIONS OFF)
    configure_windows_unwind(agc_dispatch_relocation_tests)
    foreach(mode moved changed unaligned back disabled)
        set(arguments ${mode})
        set(environment "ANYPS5_NO_SHADER_CACHE=1")
        if(mode STREQUAL "disabled")
            set(arguments moved)
            set(environment "ANYPS5_NO_SHADER_CACHE=1;APS5_NO_DISPATCH_RELOCATION=1")
        endif()
        add_test(NAME agc_dispatch_relocation_${mode} COMMAND agc_dispatch_relocation_tests ${arguments})
        set_tests_properties(agc_dispatch_relocation_${mode} PROPERTIES
                ENVIRONMENT "${environment}" TIMEOUT 30 WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        if(WIN32)
            set_tests_properties(agc_dispatch_relocation_${mode} PROPERTIES
                    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:libc>")
        endif()
    endforeach()
endif()
