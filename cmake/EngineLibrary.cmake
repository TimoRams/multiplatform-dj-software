# Keep upstream build options local. Engine exports use the public C++ API.
function(brockdj_engine_library)
    include(FetchContent)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_EXAMPLES OFF)
    set(BUILD_DOC OFF)
    set(CMAKE_DISABLE_FIND_PACKAGE_Boost TRUE)
    set(CMAKE_AUTOMOC OFF)
    if(WIN32)
        set(SYSTEM_SQLITE OFF)
    endif()
    FetchContent_Declare(djinterop
        GIT_REPOSITORY https://github.com/xsco/libdjinterop.git
        GIT_TAG d61727c5a3369f79d11b70afba6c925ddeb7f54c
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(djinterop)
    if(NOT MSVC)
        target_compile_options(DjInterop PRIVATE -Wno-error)
    endif()
endfunction()
brockdj_engine_library()
