include_guard(GLOBAL)
include(GNUInstallDirs)
include("${CMAKE_CURRENT_LIST_DIR}/DelayLoad.cmake")

# cx_universal_frontends(<name> <console> <tui> <gui>) builds the universal
# emulator: one binary per requested frontend (console/TUI/GUI) that links every
# guest backend and dispatches to one at run time by the detected image format
# (PE/NE/MZ/.com, ELF, LX, Mach-O, Amiga hunk, Atari ST; CP/M via --format cpm).
#
# Each backend is compiled as its own object library with a unique
# GUEST_SYMBOL_PREFIX, so their otherwise-identical guest_* symbols do not
# collide; guest_dispatch.c owns the real guest_* entry points and routes each
# call (run, keys, video/input, DOS text/audio) to the backend chosen for the
# loaded image. All three frontends share one entry, retro_main.c, exactly like
# a single-platform CX*Emulator; the difference is only the linked guest_dispatch
# + backend set instead of one backend.
#
# Call AFTER the xxemul/xxfclib/cdisasm/xxdebugscript targets exist (and
# xxemul::cpm when XXEMUL_ENABLE_CPM was ON before xxemul was added); the GUI
# additionally needs an xxwidgets::xxwidgets target. xxemul must have been
# configured with every guest platform compiled in (default XXEMUL_PLATFORMS=all).

function(_cx_universal_backend shared tgt prefix src)
    add_library(${tgt} OBJECT "${src}" "${shared}/backends/reg_${prefix}.c")
    target_include_directories(${tgt} PRIVATE "${shared}" "${shared}/backends")
    target_link_libraries(${tgt} PRIVATE xxemul::xxemul xxfclib::xxfclib)
    target_compile_features(${tgt} PRIVATE c_std_11)
    target_compile_definitions(${tgt} PRIVATE
        GUEST_SYMBOL_PREFIX=${prefix} CX_RETRO_UNIVERSAL=1 ${ARGN})
endfunction()

# Builds every backend object library once and returns, in the parent scope,
# ${name}_U_OBJECTS (generator expressions) and ${name}_U_DEFINES (CX_UNIVERSAL_HAS_*),
# plus ${name}_U_CPM (ON/OFF).
function(_cx_universal_build_backends name shared)
    _cx_universal_backend("${shared}" ${name}_u_dos     dos     "${shared}/backends/dos_guest.c" CX_RETRO_DOS=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_win32   win32   "${shared}/native_guest.c" CX_NATIVE_WINDOWS=1 CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_linux   linux   "${shared}/native_guest.c" CX_NATIVE_LINUX=1   CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_freebsd freebsd "${shared}/native_guest.c" CX_NATIVE_FREEBSD=1 CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_netbsd  netbsd  "${shared}/native_guest.c" CX_NATIVE_NETBSD=1  CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_openbsd openbsd "${shared}/native_guest.c" CX_NATIVE_OPENBSD=1 CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_os2     os2     "${shared}/native_guest.c" CX_NATIVE_OS2=1     CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_macos   macos   "${shared}/native_guest.c" CX_NATIVE_MACOS=1   CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_amiga   amiga   "${shared}/native_guest.c" CX_NATIVE_AMIGAOS=1 CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_atari   atari   "${shared}/native_guest.c" CX_NATIVE_ATARIST=1 CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    _cx_universal_backend("${shared}" ${name}_u_win16   win16   "${shared}/native_guest.c" CX_NATIVE_WIN16=1   CX_RETRO_NATIVE=1 CX_RETRO_GUEST_CPU=1)
    target_sources(${name}_u_win16 PRIVATE "${shared}/backends/win16_display.c")

    set(_objs
        $<TARGET_OBJECTS:${name}_u_dos>     $<TARGET_OBJECTS:${name}_u_win32>
        $<TARGET_OBJECTS:${name}_u_win16>   $<TARGET_OBJECTS:${name}_u_linux>
        $<TARGET_OBJECTS:${name}_u_freebsd> $<TARGET_OBJECTS:${name}_u_os2>
        $<TARGET_OBJECTS:${name}_u_macos>   $<TARGET_OBJECTS:${name}_u_amiga>
        $<TARGET_OBJECTS:${name}_u_atari>   $<TARGET_OBJECTS:${name}_u_netbsd>
        $<TARGET_OBJECTS:${name}_u_openbsd>)
    set(_defs
        CX_UNIVERSAL_HAS_DOS=1 CX_UNIVERSAL_HAS_WIN32=1 CX_UNIVERSAL_HAS_WIN16=1
        CX_UNIVERSAL_HAS_LINUX=1 CX_UNIVERSAL_HAS_FREEBSD=1 CX_UNIVERSAL_HAS_OS2=1
        CX_UNIVERSAL_HAS_MACOS=1 CX_UNIVERSAL_HAS_AMIGA=1 CX_UNIVERSAL_HAS_ATARI=1
        CX_UNIVERSAL_HAS_NETBSD=1 CX_UNIVERSAL_HAS_OPENBSD=1)
    set(_cpm OFF)
    if(TARGET xxemul::cpm)
        _cx_universal_backend("${shared}" ${name}_u_cpm cpm "${shared}/backends/cpm_guest.c" CX_RETRO_CPM=1)
        list(APPEND _objs $<TARGET_OBJECTS:${name}_u_cpm>)
        list(APPEND _defs CX_UNIVERSAL_HAS_CPM=1)
        set(_cpm ON)
    endif()
    set(${name}_U_OBJECTS "${_objs}" PARENT_SCOPE)
    set(${name}_U_DEFINES "${_defs}" PARENT_SCOPE)
    set(${name}_U_CPM "${_cpm}" PARENT_SCOPE)
endfunction()

# Shared link + per-frontend common wiring.
function(_cx_universal_finish target shared cpm frontend_upper)
    target_include_directories(${target} PRIVATE "${shared}")
    target_compile_features(${target} PRIVATE c_std_11)
    target_sources(${target} PRIVATE "${shared}/retro_script.c" "${shared}/retro_disasm.c")
    target_link_libraries(${target} PRIVATE
        xxemul::xxemul xxfclib::xxfclib cdisasm::cdisasm
        xxdebugscript::xxdebugscript
        $<TARGET_NAME_IF_EXISTS:xxbyte::xxbyte>
        $<TARGET_NAME_IF_EXISTS:xxemul::cpm>)
    if(WIN32)
        target_link_libraries(${target} PRIVATE shell32)
        cx_delay_system_libraries(${target})
    elseif(UNIX)
        target_compile_definitions(${target} PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
    if(cpm)
        set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" BUNDLE DESTINATION .)
endfunction()

function(cx_universal_frontends name build_console build_tui build_gui)
    get_filename_component(shared "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/sharedemulator" ABSOLUTE)
    if(NOT TARGET xxemul::xxemul)
        message(FATAL_ERROR "cx_universal_frontends requires the xxemul target to exist first")
    endif()
    if(NOT TARGET xxdebugscript::xxdebugscript)
        message(FATAL_ERROR "cx_universal_frontends requires xxdebugscript (call cx_add_debugscript first)")
    endif()

    _cx_universal_build_backends(${name} "${shared}")
    set(_objs "${${name}_U_OBJECTS}")
    set(_defs "${${name}_U_DEFINES}")
    set(_cpm "${${name}_U_CPM}")
    set(_common ${_defs} CX_RETRO_UNIVERSAL=1 CX_RETRO_GUEST_CPU=1
        CX_RETRO_NAME="${name}" CX_RETRO_VERSION="${PROJECT_VERSION}")

    if(build_console)
        add_executable(${name} "${shared}/retro_main.c" "${shared}/retro_terminal.c"
            "${shared}/guest_dispatch.c" "${shared}/com_kind.c" ${_objs})
        target_compile_definitions(${name} PRIVATE ${_common} CX_RETRO_CONSOLE=1)
        _cx_universal_finish(${name} "${shared}" "${_cpm}" CONSOLE)
    endif()

    if(build_tui)
        add_executable(${name}TUI "${shared}/retro_main.c" "${shared}/retro_terminal.c"
            "${shared}/retro_screen.c" "${shared}/guest_dispatch.c" "${shared}/com_kind.c" ${_objs})
        target_compile_definitions(${name}TUI PRIVATE ${_common} CX_RETRO_TUI=1)
        _cx_universal_finish(${name}TUI "${shared}" "${_cpm}" TUI)
    endif()

    if(build_gui)
        if(NOT TARGET xxwidgets::xxwidgets)
            message(FATAL_ERROR "cx_universal_frontends GUI requires an xxwidgets::xxwidgets target")
        endif()
        if(NOT TARGET xxvis::xxvis)
            message(FATAL_ERROR "cx_universal_frontends GUI requires xxvis (call cx_add_xxvis first)")
        endif()
        add_executable(${name}GUI WIN32 MACOSX_BUNDLE "${shared}/retro_main.c"
            "${shared}/retro_gui.c" "${shared}/retro_screen.c" "${shared}/display_input.c"
            "${shared}/guest_dispatch.c" "${shared}/com_kind.c" ${_objs})
        target_compile_definitions(${name}GUI PRIVATE ${_common} CX_RETRO_GUI=1)
        target_link_libraries(${name}GUI PRIVATE xxwidgets::settings xxwidgets::xxwidgets xxvis::xxvis)
        target_sources(${name}GUI PRIVATE "${shared}/retro_audio.c")
        if(WIN32)
            target_link_libraries(${name}GUI PRIVATE ole32 avrt)
        endif()
        _cx_universal_finish(${name}GUI "${shared}" "${_cpm}" GUI)
    endif()
endfunction()
