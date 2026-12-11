cmake_minimum_required(VERSION 3.20)
project(A3FR_Client VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "A3FR_Client targets Windows x64 only.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(A3FR_BUILD_TESTS "Build standalone smoke test executable" ON)

add_library(A3FR_Client SHARED
    src/dllmain.cpp
    src/rv_extension.cpp
    src/callback.cpp
    src/worker.cpp
    src/sandbox.cpp
    src/base64.cpp
    src/http_client.cpp
    src/media_cache.cpp
    src/image_codec.cpp
    src/photo_upload.cpp
    src/radio_player.cpp
    src/cinema_cache.cpp
    src/rewatch_store.cpp
    src/router.cpp
    resources/version.rc
)

# Arma 3 x64 loads <ExtensionName>_x64.dll automatically
set_target_properties(A3FR_Client PROPERTIES
    OUTPUT_NAME "A3FR_Client_x64"
    PREFIX ""
)

target_include_directories(A3FR_Client PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(A3FR_Client PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    A3FR_EXPORTS
)

if(MSVC)
    # Static CRT (/MT) avoids redistributable dependencies for Arma 3 players
    set_property(TARGET A3FR_Client PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(A3FR_Client PRIVATE /W4 /permissive- /utf-8 /guard:cf)
    target_link_options(A3FR_Client PRIVATE /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)
endif()

# Minimal standard Windows libraries only (BattlEye-friendly import table)
target_link_libraries(A3FR_Client PRIVATE
    winhttp
    windowscodecs
    mfplat
    mfuuid
    shell32
    ole32
    oleaut32
)

if(A3FR_BUILD_TESTS)
    add_executable(a3fr_smoke_test tests/test_smoke.cpp)
    target_compile_definitions(a3fr_smoke_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        set_property(TARGET a3fr_smoke_test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(a3fr_smoke_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_dependencies(a3fr_smoke_test A3FR_Client)
endif()
