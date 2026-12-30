# Reusable managed-runtime tests for the library and its standalone frontend.
function(xxemul_dotnet_fixture_matrix _fixture _assemblies)
    set(_outputs "")
    file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/${_fixture}.cs" _source)
    foreach(_platform IN ITEMS x86 x64 anycpu)
        foreach(_optimization IN ITEMS + -)
            set(_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/${_fixture}-${_platform}${_optimization}.exe")
            list(APPEND _outputs "${_assembly}")
            file(TO_NATIVE_PATH "${_assembly}" _output)
            if(_compiler_name MATCHES "^mcs(\\.exe)?$")
                set(_options -nologo -target:exe "-optimize${_optimization}" -debug-
                    "-platform:${_platform}" "-out:${_output}")
            else()
                set(_options /nologo /target:exe "/optimize${_optimization}" /debug-
                    "/platform:${_platform}" "/out:${_output}")
            endif()
            add_custom_command(OUTPUT "${_assembly}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
                COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_options} ${ARGN} "${_source}"
                DEPENDS "${_managed_root}/tests/dotnet/${_fixture}.cs" VERBATIM)
        endforeach()
    endforeach()
    set(${_assemblies} "${_outputs}" PARENT_SCOPE)
endfunction()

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
    if(WIN32 AND Python3_Interpreter_FOUND AND EXISTS "${_managed_root}/../review/everyday/run.py")
        find_program(XXEMUL_DOTNET_ROSLYN NAMES csc.exe
            HINTS "${CMAKE_VS_INSTALLATION_PATH}/MSBuild/Current/Bin/Roslyn"
                  "$ENV{ProgramFiles}/Microsoft Visual Studio/2022/Community/MSBuild/Current/Bin/Roslyn"
            NO_DEFAULT_PATH DOC "Roslyn C# compiler for CLR comparisons of the everyday programs")
        if(XXEMUL_DOTNET_ROSLYN)
            get_filename_component(_everyday_roslyn "${XXEMUL_DOTNET_ROSLYN}" DIRECTORY)
            add_executable(xxemul_dotnet_everyday_program_tests "${_managed_root}/tests/test_dotnet_everyday_programs.c")
            target_link_libraries(xxemul_dotnet_everyday_program_tests PRIVATE xxemul::xxemul)
            add_test(NAME xxemul_dotnet_everyday_programs
                COMMAND "${Python3_EXECUTABLE}" -B "${_managed_root}/../review/everyday/run.py"
                    $<TARGET_FILE:xxemul_dotnet_everyday_program_tests>
                    --roslyn "${_everyday_roslyn}" --build-dir "${CMAKE_CURRENT_BINARY_DIR}/everyday-programs"
                    --variant x86-opt --variant x64-debug --check-small-heap
                    --regression "${_managed_root}/tests/dotnet/FrameReuseCases.cs"
                    --regression "${_managed_root}/tests/dotnet/LinqIteratorCases.cs"
                    --regression "${_managed_root}/tests/dotnet/OrderedCollectionCases.cs"
                    --regression "${_managed_root}/tests/dotnet/ScalarLibraryCases.cs"
                    --regression "${_managed_root}/tests/dotnet/LibraryRuntimeCases.cs")
            set_tests_properties(xxemul_dotnet_everyday_programs PROPERTIES TIMEOUT 60 PROCESSORS 2)
            if(EXISTS "${_managed_root}/../review/round3/run.py")
                add_test(NAME xxemul_dotnet_framework_round3
                    COMMAND "${Python3_EXECUTABLE}" -B "${_managed_root}/../review/round3/run.py"
                        $<TARGET_FILE:xxemul_dotnet_everyday_program_tests>
                        "${_managed_root}/tests/dotnet/FrameworkExceptionMessages.cs"
                        "${_managed_root}/tests/dotnet/FrameworkFormattingCases.cs"
                        "${_managed_root}/tests/dotnet/FrameworkServicesCases.cs"
                        --framework "$ENV{WINDIR}/Microsoft.NET/Framework/v4.0.30319/csc.exe"
                        --roslyn "${XXEMUL_DOTNET_ROSLYN}"
                        --build-dir "${CMAKE_CURRENT_BINARY_DIR}/framework-round3"
                        --report "${CMAKE_CURRENT_BINARY_DIR}/framework-round3/results.json" --all-heaps)
                set_tests_properties(xxemul_dotnet_framework_round3 PROPERTIES TIMEOUT 120)
            endif()
        endif()
    endif()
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

        set(_generic_assemblies "")
        file(TO_NATIVE_PATH "${_managed_root}/tests/dotnet/GenericCases.cs" _generic_source)
        foreach(_platform IN ITEMS x86 x64 anycpu)
            foreach(_optimization IN ITEMS + -)
                set(_generic_assembly "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/GenericCases-${_platform}${_optimization}.exe")
                list(APPEND _generic_assemblies "${_generic_assembly}")
                file(TO_NATIVE_PATH "${_generic_assembly}" _generic_native)
                if(_compiler_name MATCHES "^mcs(\\.exe)?$")
                    set(_generic_options -nologo -target:exe "-optimize${_optimization}" -debug-
                        "-platform:${_platform}" "-out:${_generic_native}")
                else()
                    set(_generic_options /nologo /target:exe "/optimize${_optimization}" /debug-
                        "/platform:${_platform}" "/out:${_generic_native}")
                endif()
                add_custom_command(OUTPUT "${_generic_assembly}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures"
                    COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_generic_options} "${_generic_source}"
                    DEPENDS "${_managed_root}/tests/dotnet/GenericCases.cs" VERBATIM)
            endforeach()
        endforeach()
        add_custom_target(xxemul_dotnet_generic_fixture DEPENDS ${_generic_assemblies})
        add_executable(xxemul_dotnet_generic_tests "${_managed_root}/tests/test_dotnet_generic.c")
        target_link_libraries(xxemul_dotnet_generic_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_generic_tests xxemul_dotnet_generic_fixture)
        add_test(NAME xxemul_dotnet_generic COMMAND xxemul_dotnet_generic_tests ${_generic_assemblies})

        xxemul_dotnet_fixture_matrix(EverydayCases _everyday_assemblies)
        xxemul_dotnet_fixture_matrix(UtilityCases _utility_assemblies)
        add_custom_target(xxemul_dotnet_everyday_fixtures DEPENDS ${_everyday_assemblies} ${_utility_assemblies})
        add_executable(xxemul_dotnet_everyday_tests "${_managed_root}/tests/test_dotnet_everyday.c")
        target_include_directories(xxemul_dotnet_everyday_tests PRIVATE "${_managed_root}/src")
        target_link_libraries(xxemul_dotnet_everyday_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        if(BUILD_SHARED_LIBS)
            target_compile_definitions(xxemul_dotnet_everyday_tests PRIVATE XXEMUL_TEST_NO_INPUT_CALLBACK)
        endif()
        add_dependencies(xxemul_dotnet_everyday_tests xxemul_dotnet_everyday_fixtures)
        add_test(NAME xxemul_dotnet_everyday COMMAND xxemul_dotnet_everyday_tests everyday ${_everyday_assemblies})
        add_test(NAME xxemul_dotnet_utilities COMMAND xxemul_dotnet_everyday_tests utility ${_utility_assemblies})

        set(_tuple_probe "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/ValueTupleProbe.cs")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures")
        file(WRITE "${_tuple_probe}" "class ValueTupleProbe { public System.ValueTuple<int, int> Pair; }\n")
        file(TO_NATIVE_PATH "${_tuple_probe}" _tuple_probe_source)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/ValueTupleProbe.dll" _tuple_probe_dll)
        if(_compiler_name MATCHES "^mcs(\\.exe)?$")
            set(_tuple_probe_options -nologo -target:library "-out:${_tuple_probe_dll}")
            set(_tuple_define "-define:XXEMUL_VALUE_TUPLE")
        else()
            set(_tuple_probe_options /nologo /target:library "/out:${_tuple_probe_dll}")
            set(_tuple_define "/define:XXEMUL_VALUE_TUPLE")
        endif()
        execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_tuple_probe_options} "${_tuple_probe_source}"
            RESULT_VARIABLE _tuple_probe_status OUTPUT_QUIET ERROR_QUIET TIMEOUT 30)
        set(_tuple_mode value-tuples)
        if(NOT _tuple_probe_status STREQUAL "0")
            set(_tuple_define "")
            set(_tuple_mode tuples)
        endif()
        xxemul_dotnet_fixture_matrix(LinqCases _linq_assemblies ${_tuple_define})
        add_custom_target(xxemul_dotnet_linq_fixtures DEPENDS ${_linq_assemblies})
        add_executable(xxemul_dotnet_linq_tests "${_managed_root}/tests/test_dotnet_linq.c")
        target_link_libraries(xxemul_dotnet_linq_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_linq_tests xxemul_dotnet_linq_fixtures)
        add_test(NAME xxemul_dotnet_linq COMMAND xxemul_dotnet_linq_tests ${_tuple_mode} ${_linq_assemblies})

        set(_language_probe "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/ModernLanguageProbe.cs")
        file(WRITE "${_language_probe}" "class ModernLanguageProbe { public static int Run() { static int Local() { return 1; } return Local(); } }\n")
        file(TO_NATIVE_PATH "${_language_probe}" _language_probe_source)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/ModernLanguageProbe.dll" _language_probe_dll)
        if(_compiler_name MATCHES "^mcs(\\.exe)?$")
            set(_language_probe_options -nologo -target:library "-out:${_language_probe_dll}")
            set(_language_define "-define:XXEMUL_MODERN_CSHARP")
        else()
            set(_language_probe_options /nologo /target:library "/out:${_language_probe_dll}")
            set(_language_define "/define:XXEMUL_MODERN_CSHARP")
        endif()
        execute_process(COMMAND ${CMAKE_COMMAND} -E env --unset=LIB "${XXEMUL_DOTNET_CSC}" ${_language_probe_options} "${_language_probe_source}"
            RESULT_VARIABLE _language_probe_status OUTPUT_QUIET ERROR_QUIET TIMEOUT 30)
        set(_language_mode modern)
        if(NOT _language_probe_status STREQUAL "0")
            set(_language_define "")
            set(_language_mode legacy)
        endif()
        xxemul_dotnet_fixture_matrix(LoweringCases _lowering_assemblies ${_language_define})
        add_custom_target(xxemul_dotnet_lowering_fixtures DEPENDS ${_lowering_assemblies})
        add_executable(xxemul_dotnet_lowering_tests "${_managed_root}/tests/test_dotnet_lowering.c")
        target_link_libraries(xxemul_dotnet_lowering_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_lowering_tests xxemul_dotnet_lowering_fixtures)
        add_test(NAME xxemul_dotnet_lowering COMMAND xxemul_dotnet_lowering_tests ${_language_mode} ${_lowering_assemblies})

        xxemul_dotnet_fixture_matrix(DecimalCases _decimal_assemblies)
        add_custom_target(xxemul_dotnet_decimal_fixtures DEPENDS ${_decimal_assemblies})
        add_executable(xxemul_dotnet_decimal_tests "${_managed_root}/tests/test_dotnet_decimal.c")
        target_link_libraries(xxemul_dotnet_decimal_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_decimal_tests xxemul_dotnet_decimal_fixtures)
        add_test(NAME xxemul_dotnet_decimal COMMAND xxemul_dotnet_decimal_tests ${_decimal_assemblies})

        xxemul_dotnet_fixture_matrix(CollectorCases _collector_assemblies)
        add_custom_target(xxemul_dotnet_collector_fixtures DEPENDS ${_collector_assemblies})
        add_executable(xxemul_dotnet_collector_tests "${_managed_root}/tests/test_dotnet_collector.c")
        target_link_libraries(xxemul_dotnet_collector_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_collector_tests xxemul_dotnet_collector_fixtures)
        add_test(NAME xxemul_dotnet_collector COMMAND xxemul_dotnet_collector_tests ${_collector_assemblies})

        # Self-checking fixtures: guest code that changes native state from inside a native service.
        add_executable(xxemul_dotnet_native_safety_tests "${_managed_root}/tests/test_dotnet_native_safety.c")
        target_link_libraries(xxemul_dotnet_native_safety_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        foreach(_safety_fixture IN ITEMS NativeSafetyCases InterfaceStoreCases CallbackCollectCases
                EverydayParityCases Framework45Cases ManyCollectionsCases)
            xxemul_dotnet_fixture_matrix(${_safety_fixture} _safety_assemblies)
            add_custom_target(xxemul_dotnet_${_safety_fixture}_fixtures DEPENDS ${_safety_assemblies})
            add_dependencies(xxemul_dotnet_native_safety_tests xxemul_dotnet_${_safety_fixture}_fixtures)
            set(_safety_options "")
            if(_safety_fixture STREQUAL "CallbackCollectCases")
                # Its callbacks make many times this much garbage.
                set(_safety_options --heap=6000000)
            endif()
            add_test(NAME xxemul_dotnet_${_safety_fixture} COMMAND xxemul_dotnet_native_safety_tests ${_safety_options} ${_safety_assemblies})
            set_tests_properties(xxemul_dotnet_${_safety_fixture} PROPERTIES TIMEOUT 120)
        endforeach()
        # A walk over all live collections on every call makes this one take minutes.
        set_tests_properties(xxemul_dotnet_ManyCollectionsCases PROPERTIES TIMEOUT 60)
        add_test(NAME xxemul_dotnet_linq_nesting_stop COMMAND xxemul_dotnet_native_safety_tests --stop
            "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/NativeSafetyCases-anycpu+.exe")
        # Collect after every allocation, also inside the callbacks of native services.
        add_test(NAME xxemul_dotnet_collect_stress COMMAND xxemul_dotnet_native_safety_tests --stress
            "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/NativeSafetyCases-anycpu+.exe"
            "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/EverydayParityCases-anycpu+.exe" --arg=150
            "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/CallbackCollectCases-anycpu+.exe")
        set_tests_properties(xxemul_dotnet_collect_stress PROPERTIES TIMEOUT 300)

        xxemul_dotnet_fixture_matrix(CollectionLoad _collection_load_assemblies)
        set(_collection_load "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/CollectionLoad-anycpu+.exe")
        add_custom_target(xxemul_dotnet_collection_load_fixture DEPENDS "${_collection_load}")
        add_executable(xxemul_dotnet_collection_load_tests "${_managed_root}/tests/test_dotnet_collection_load.c")
        target_link_libraries(xxemul_dotnet_collection_load_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_collection_load_tests xxemul_dotnet_collection_load_fixture)
        add_test(NAME xxemul_dotnet_collection_load COMMAND xxemul_dotnet_collection_load_tests "${_collection_load}")
        set_tests_properties(xxemul_dotnet_collection_load PROPERTIES TIMEOUT 120)

        xxemul_dotnet_fixture_matrix(GenericMetadataCases _generic_metadata_assemblies)
        set(_generic_metadata "${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures/GenericMetadataCases-anycpu+.exe")
        add_custom_target(xxemul_dotnet_generic_metadata_fixture DEPENDS "${_generic_metadata}")
        add_executable(xxemul_dotnet_generic_metadata_tests "${_managed_root}/tests/test_dotnet_generic_metadata.c")
        target_link_libraries(xxemul_dotnet_generic_metadata_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_generic_metadata_tests xxemul_dotnet_generic_metadata_fixture)
        add_test(NAME xxemul_dotnet_generic_metadata COMMAND xxemul_dotnet_generic_metadata_tests "${_generic_metadata}")
        set_tests_properties(xxemul_dotnet_generic_metadata PROPERTIES TIMEOUT 60)

        xxemul_dotnet_fixture_matrix(LibraryGapCases _library_gap_assemblies)
        add_custom_target(xxemul_dotnet_library_gap_fixtures DEPENDS ${_library_gap_assemblies})
        add_executable(xxemul_dotnet_library_gap_tests "${_managed_root}/tests/test_dotnet_library_gaps.c")
        target_link_libraries(xxemul_dotnet_library_gap_tests PRIVATE xxemul::xxemul xxfclib::xxfclib)
        add_dependencies(xxemul_dotnet_library_gap_tests xxemul_dotnet_library_gap_fixtures)
        add_test(NAME xxemul_dotnet_library_gaps COMMAND xxemul_dotnet_library_gap_tests ${_library_gap_assemblies})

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
