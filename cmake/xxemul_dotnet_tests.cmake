# Reusable managed-runtime tests for the library and its standalone frontend.
function(xxemul_add_dotnet_tests)
    if(TARGET xxemul_dotnet_loader_service_tests)
        return()
    endif()
    get_target_property(_native_windows_bridge xxemul::xxemul XXEMUL_HAS_WINDOWS_BRIDGE)
    get_filename_component(_managed_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_executable(xxemul_dotnet_loader_service_tests "${_managed_root}/tests/test_dotnet_loader_services.c")
    target_include_directories(xxemul_dotnet_loader_service_tests PRIVATE "${_managed_root}/src")
    target_link_libraries(xxemul_dotnet_loader_service_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
    add_test(NAME xxemul_dotnet_loader_services COMMAND xxemul_dotnet_loader_service_tests)
    add_executable(xxemul_dotnet_pointer_tests "${_managed_root}/tests/test_dotnet_pointer_tables.c")
    target_link_libraries(xxemul_dotnet_pointer_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
    add_test(NAME xxemul_dotnet_pointer_tables COMMAND xxemul_dotnet_pointer_tests)
    add_executable(xxemul_dotnet_execution_tests "${_managed_root}/tests/test_dotnet_execution.c")
    target_include_directories(xxemul_dotnet_execution_tests PRIVATE "${_managed_root}/src")
    target_link_libraries(xxemul_dotnet_execution_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dotnet_execution COMMAND xxemul_dotnet_execution_tests)

    find_program(XXEMUL_DOTNET_ILASM NAMES ilasm ilasm.exe
        HINTS "$ENV{WINDIR}/Microsoft.NET/Framework/v4.0.30319"
        DOC "Optional IL assembler for the managed stepping regression fixture")
    if(XXEMUL_DOTNET_ILASM)
        set(_stepping_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/StepCases.exe")
        file(TO_NATIVE_PATH "${_stepping_assembly}" _stepping_native)
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/StepCases.il" _stepping_source)
        add_custom_command(OUTPUT "${_stepping_assembly}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
            COMMAND "${XXEMUL_DOTNET_ILASM}" /exe "/output:${_stepping_native}" "${_stepping_source}"
            DEPENDS "${_managed_root}/tests/dotnet/StepCases.il" VERBATIM)
        add_custom_target(xxemul_dotnet_stepping_fixture DEPENDS "${_stepping_assembly}")
        add_executable(xxemul_dotnet_stepping_tests "${_managed_root}/tests/test_dotnet_stepping.c")
        target_link_libraries(xxemul_dotnet_stepping_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_stepping_tests xxemul_dotnet_stepping_fixture)
        add_test(NAME xxemul_dotnet_stepping COMMAND xxemul_dotnet_stepping_tests "${_stepping_assembly}")
        set_tests_properties(xxemul_dotnet_stepping PROPERTIES TIMEOUT 30)
    endif()

    add_executable(xxemul_dotnet_sequences_tests "${_managed_root}/tests/test_dotnet_sequences.c")
    target_include_directories(xxemul_dotnet_sequences_tests PRIVATE "${_managed_root}/src")
    target_link_libraries(xxemul_dotnet_sequences_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dotnet_sequences COMMAND xxemul_dotnet_sequences_tests)
    add_executable(xxemul_dotnet_review_tests "${_managed_root}/tests/test_dotnet_review.c")
    target_include_directories(xxemul_dotnet_review_tests PRIVATE "${_managed_root}/src")
    target_link_libraries(xxemul_dotnet_review_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dotnet_review COMMAND xxemul_dotnet_review_tests)
    add_executable(xxemul_dotnet_bindings_tests "${_managed_root}/tests/test_dotnet_bindings.c")
    target_include_directories(xxemul_dotnet_bindings_tests PRIVATE "${_managed_root}/src")
    target_link_libraries(xxemul_dotnet_bindings_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dotnet_bindings COMMAND xxemul_dotnet_bindings_tests)
    add_executable(xxemul_dotnet_pinvoke_metadata_tests "${_managed_root}/tests/test_dotnet_pinvoke_metadata.c")
    target_link_libraries(xxemul_dotnet_pinvoke_metadata_tests PRIVATE xxemul::xxemul)
    add_test(NAME xxemul_dotnet_pinvoke_metadata COMMAND xxemul_dotnet_pinvoke_metadata_tests)
    add_executable(xxemul_dotnet_pinvoke_host_tests "${_managed_root}/tests/test_dotnet_pinvoke_host.c")
    target_link_libraries(xxemul_dotnet_pinvoke_host_tests PRIVATE xxemul::xxemul)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME xxemul_dotnet_pinvoke_host
            COMMAND "${Python3_EXECUTABLE}" -B "${_managed_root}/tests/run_dotnet_pinvoke_host_tests.py"
                --unit $<TARGET_FILE:xxemul_dotnet_pinvoke_host_tests>
                --generator "${_managed_root}/tests/owned_pe_pinvoke_fixture.py"
                --work "${CMAKE_CURRENT_BINARY_DIR}/pinvoke-host")
        set_tests_properties(xxemul_dotnet_pinvoke_host PROPERTIES TIMEOUT 120)
        # The direct bridge entry is private, so a Windows shared-library build
        # exercises it through the public managed integration instead.
        if(_native_windows_bridge AND NOT (WIN32 AND BUILD_SHARED_LIBS))
            add_executable(xxemul_windows_native_bridge_tests "${_managed_root}/tests/test_windows_native_bridge.c")
            target_include_directories(xxemul_windows_native_bridge_tests PRIVATE "${_managed_root}/src")
            target_link_libraries(xxemul_windows_native_bridge_tests PRIVATE xxemul::xxemul xxfclib::xxfclib cdisasm::cdisasm)
            add_test(NAME xxemul_windows_native_bridge
                COMMAND "${Python3_EXECUTABLE}" -B "${_managed_root}/tests/run_windows_native_bridge.py"
                    --exe $<TARGET_FILE:xxemul_windows_native_bridge_tests>)
            set_tests_properties(xxemul_windows_native_bridge PROPERTIES TIMEOUT 120)
        endif()
    endif()

    if(EXISTS "${XXEMUL_XXFCLIB_SOURCE_DIR}/tests/test_dotnet_resources.c")
        add_executable(xxemul_dotnet_resource_tests "${XXEMUL_XXFCLIB_SOURCE_DIR}/tests/test_dotnet_resources.c")
        target_link_libraries(xxemul_dotnet_resource_tests PRIVATE xxfclib::xxfclib)
        add_test(NAME xxemul_dotnet_resource_reader COMMAND xxemul_dotnet_resource_tests)
    endif()

    find_program(XXEMUL_DOTNET_CSC NAMES csc csc.exe mcs mcs.exe
        DOC "Optional C# compiler for owned managed runtime regression fixtures")
    if(XXEMUL_DOTNET_CSC)
        get_filename_component(_compiler_name "${XXEMUL_DOTNET_CSC}" NAME)
        set(_eh_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/ExceptionCases.dll")
        file(TO_NATIVE_PATH "${_eh_assembly}" _eh_native)
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/ExceptionCases.cs" _eh_source)
        if(_compiler_name MATCHES "^mcs(\\.exe)?$")
            set(_compiler_options -nologo -target:library -optimize+ -debug- "-out:${_eh_native}")
        else()
            set(_compiler_options /nologo /target:library /optimize+ /debug- "/out:${_eh_native}")
        endif()
        add_custom_command(OUTPUT "${_eh_assembly}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
            COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_compiler_options} "${_eh_source}"
            DEPENDS "${_managed_root}/tests/dotnet/ExceptionCases.cs" VERBATIM)
        add_custom_target(xxemul_dotnet_eh_fixture DEPENDS "${_eh_assembly}")
        add_executable(xxemul_dotnet_eh_tests "${_managed_root}/tests/test_dotnet_eh.c")
        target_include_directories(xxemul_dotnet_eh_tests PRIVATE "${_managed_root}/src")
        target_link_libraries(xxemul_dotnet_eh_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_eh_tests xxemul_dotnet_eh_fixture)
        add_test(NAME xxemul_dotnet_exception_runtime COMMAND xxemul_dotnet_eh_tests "${_eh_assembly}")

        set(_bcl_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/BclCases.exe")
        file(TO_NATIVE_PATH "${_bcl_assembly}" _bcl_native)
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/BclCases.cs" _bcl_source)
        if(_compiler_name MATCHES "^mcs(\\.exe)?$")
            set(_bcl_options -nologo -target:exe -optimize+ -debug- "-out:${_bcl_native}")
        else()
            set(_bcl_options /nologo /target:exe /optimize+ /debug- "/out:${_bcl_native}")
        endif()
        add_custom_command(OUTPUT "${_bcl_assembly}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
            COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_bcl_options} "${_bcl_source}"
            DEPENDS "${_managed_root}/tests/dotnet/BclCases.cs" VERBATIM)
        add_custom_target(xxemul_dotnet_bcl_fixture DEPENDS "${_bcl_assembly}")
        add_executable(xxemul_dotnet_bcl_tests "${_managed_root}/tests/test_dotnet_bcl.c")
        target_link_libraries(xxemul_dotnet_bcl_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_bcl_tests xxemul_dotnet_bcl_fixture)
        add_test(NAME xxemul_dotnet_bcl_services COMMAND xxemul_dotnet_bcl_tests "${_bcl_assembly}")

        set(_formatting_assemblies "")
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/FormattingCases.cs" _formatting_source)
        foreach(_platform IN ITEMS x86 x64 anycpu)
            foreach(_optimization IN ITEMS + -)
                set(_formatting_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/FormattingCases-${_platform}${_optimization}.exe")
                list(APPEND _formatting_assemblies "${_formatting_assembly}")
                file(TO_NATIVE_PATH "${_formatting_assembly}" _formatting_native)
                if(_compiler_name MATCHES "^mcs(\\.exe)?$")
                    set(_formatting_options -nologo -target:exe "-optimize${_optimization}" -debug-
                        "-platform:${_platform}" "-out:${_formatting_native}")
                else()
                    set(_formatting_options /nologo /target:exe "/optimize${_optimization}" /debug-
                        "/platform:${_platform}" "/out:${_formatting_native}")
                endif()
                add_custom_command(OUTPUT "${_formatting_assembly}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
                    COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_formatting_options} "${_formatting_source}"
                    DEPENDS "${_managed_root}/tests/dotnet/FormattingCases.cs" VERBATIM)
            endforeach()
        endforeach()
        add_custom_target(xxemul_dotnet_formatting_fixture DEPENDS ${_formatting_assemblies})
        add_executable(xxemul_dotnet_formatting_tests "${_managed_root}/tests/test_dotnet_formatting.c")
        target_link_libraries(xxemul_dotnet_formatting_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_formatting_tests xxemul_dotnet_formatting_fixture)
        add_test(NAME xxemul_dotnet_formatting COMMAND xxemul_dotnet_formatting_tests ${_formatting_assemblies})

        set(_round_three_assemblies "")
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/RoundThree.cs" _round_three_source)
        foreach(_platform IN ITEMS x86 x64)
            set(_round_three_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/RoundThree-${_platform}.exe")
            list(APPEND _round_three_assemblies "${_round_three_assembly}")
            file(TO_NATIVE_PATH "${_round_three_assembly}" _round_three_native)
            if(_compiler_name MATCHES "^mcs(\\.exe)?$")
                set(_round_three_options -nologo -target:exe -optimize+ -debug- "-platform:${_platform}" "-out:${_round_three_native}")
            else()
                set(_round_three_options /nologo /target:exe /optimize+ /debug- "/platform:${_platform}" "/out:${_round_three_native}")
            endif()
            add_custom_command(OUTPUT "${_round_three_assembly}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
                COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_round_three_options} "${_round_three_source}"
                DEPENDS "${_managed_root}/tests/dotnet/RoundThree.cs" VERBATIM)
        endforeach()
        add_custom_target(xxemul_dotnet_round_three_fixtures DEPENDS ${_round_three_assemblies})
        add_executable(xxemul_dotnet_round_three_tests "${_managed_root}/tests/test_dotnet_round_three.c")
        target_link_libraries(xxemul_dotnet_round_three_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_round_three_tests xxemul_dotnet_round_three_fixtures)
        set(_round_three_scratch "")
        if(_native_windows_bridge)
            target_compile_definitions(xxemul_dotnet_round_three_tests PRIVATE XXEMUL_TEST_WINDOWS_BRIDGE)
            set(_round_three_scratch "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/RoundThree-invalid.exe")
        endif()
        add_test(NAME xxemul_dotnet_round_three COMMAND xxemul_dotnet_round_three_tests ${_round_three_assemblies} ${_round_three_scratch})
        set_tests_properties(xxemul_dotnet_round_three PROPERTIES TIMEOUT 120)

        if(_native_windows_bridge)
            add_executable(xxemul_dotnet_windows_bridge_tests "${_managed_root}/tests/test_dotnet_windows_bridge.c")
            target_link_libraries(xxemul_dotnet_windows_bridge_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
            foreach(_platform IN ITEMS x86 x64)
                set(_bridge_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/BridgeCases-${_platform}.exe")
                file(TO_NATIVE_PATH "${_bridge_assembly}" _bridge_native)
                file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/BridgeCases.cs" _bridge_source)
                if(_compiler_name MATCHES "^mcs(\\.exe)?$")
                    set(_bridge_options -nologo -target:exe -optimize+ -debug- "-platform:${_platform}" "-out:${_bridge_native}")
                else()
                    set(_bridge_options /nologo /target:exe /optimize+ /debug- "/platform:${_platform}" "/out:${_bridge_native}")
                endif()
                add_custom_command(OUTPUT "${_bridge_assembly}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
                    COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_bridge_options} "${_bridge_source}"
                    DEPENDS "${_managed_root}/tests/dotnet/BridgeCases.cs" VERBATIM)
                add_custom_target(xxemul_dotnet_bridge_fixture_${_platform} DEPENDS "${_bridge_assembly}")
                add_dependencies(xxemul_dotnet_windows_bridge_tests xxemul_dotnet_bridge_fixture_${_platform})
                add_test(NAME xxemul_dotnet_windows_bridge_${_platform} COMMAND xxemul_dotnet_windows_bridge_tests "${_bridge_assembly}")
            endforeach()
        endif()
    endif()
endfunction()
