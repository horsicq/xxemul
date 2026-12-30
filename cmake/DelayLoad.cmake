# System libraries that only few guests need are loaded at their first use:
# loading them took a good part of the time a short program runs.
function(cx_delay_system_libraries target)
    if(MSVC)
        target_link_libraries(${target} PRIVATE delayimp)
        foreach(library shell32 ole32 oleaut32 advapi32 bcrypt)
            target_link_options(${target} PRIVATE "/DELAYLOAD:${library}.dll")
        endforeach()
        # A frontend does not import all of them.
        target_link_options(${target} PRIVATE /IGNORE:4199)
    endif()
endfunction()
