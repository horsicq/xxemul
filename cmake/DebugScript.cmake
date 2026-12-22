include_guard(GLOBAL)

function(cx_add_debugscript library_root)
    if(TARGET xxdebugscript::xxdebugscript)
        return()
    endif()

    set(XXDEBUGSCRIPT_BUILD_TOOLS OFF)
    set(XXDEBUGSCRIPT_BUILD_TESTS OFF)
    set(XXDEBUGSCRIPT_BUILD_PRIVATE_TESTS OFF)
    set(XXDEBUGSCRIPT_INSTALL OFF)
    set(XXDEBUGSCRIPT_WITH_XXDEBUG OFF)
    set(XXDEBUGSCRIPT_WITH_XXEMUL ON)
    add_subdirectory("${library_root}/xxdebugscript"
        "${CMAKE_CURRENT_BINARY_DIR}/deps/xxdebugscript" EXCLUDE_FROM_ALL)
endfunction()
