function(lcc_apply_compiler_options target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /std:c++20
            /W4
            /utf-8
            /permissive-
            /EHsc
        )
        if(LCC_WARNINGS_AS_ERRORS)
            target_compile_options(${target_name} PRIVATE /WX)
        endif()
        target_compile_definitions(${target_name} PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            UNICODE
            _UNICODE
        )
    endif()
endfunction()
