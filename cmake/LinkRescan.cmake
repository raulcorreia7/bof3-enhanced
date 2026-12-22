# Wrap static libraries with mutual dependencies in a linker rescan group when supported.

function(format_rescan_group out_var)
    if(NOT ARGN)
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()
    if(
        CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
        OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
            AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
    )
        list(JOIN ARGN "," _rescan_libs)
        set(${out_var} "$<LINK_GROUP:RESCAN,${_rescan_libs}>" PARENT_SCOPE)
    else()
        set(${out_var} "${ARGN}" PARENT_SCOPE)
    endif()
endfunction()
