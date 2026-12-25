include_guard(GLOBAL)

# Adds the sibling xxvis library (the GUI's screenshots) from `libraries`,
# reusing the xxfclib target that xxemul already brought in.
function(cx_add_xxvis libraries)
    if(NOT TARGET xxvis::xxvis)
        set(BUILD_SHARED_LIBS OFF)
        set(XXVIS_BUILD_TESTS OFF)
        add_subdirectory("${libraries}/xxvis" "${CMAKE_CURRENT_BINARY_DIR}/deps/xxvis" EXCLUDE_FROM_ALL)
    endif()
endfunction()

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
