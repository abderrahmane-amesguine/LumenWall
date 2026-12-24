cmake_minimum_required(VERSION 3.24)
project(LumenWall VERSION 0.4.0 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "LumenWall currently targets Windows 10/11 only.")
endif()

add_executable(LumenWall WIN32
    src/main.cpp
    src/WallpaperHost.cpp
    src/WallpaperHost.h
    src/D3DRenderer.cpp
    src/D3DRenderer.h
    src/ImageLoader.cpp
    src/ImageLoader.h
    src/WorkerW.cpp
    src/WorkerW.h
    src/VideoPlayer.cpp
    src/VideoPlayer.h
    src/Library.cpp
    src/Library.h
    src/Playlist.cpp
    src/Playlist.h
    src/Updater.cpp
    src/Updater.h
    src/MediaFile.h
    src/LumenWall.rc
    src/resource.h
)

target_compile_features(LumenWall PRIVATE cxx_std_20)
target_compile_definitions(LumenWall PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    LUMENWALL_VERSION_STR="${PROJECT_VERSION}"
    LUMENWALL_VERSION_WSTR=L"${PROJECT_VERSION}"
    LUMENWALL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    LUMENWALL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    LUMENWALL_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

if(MSVC)
    target_compile_options(LumenWall PRIVATE /W4 /permissive- /EHsc /utf-8 /Zc:__cplusplus)
    target_link_options(LumenWall PRIVATE /SUBSYSTEM:WINDOWS)
endif()

target_link_libraries(LumenWall PRIVATE
    d3d11
    dxgi
    d3dcompiler
    windowscodecs
    ole32
    shell32
    comdlg32
    user32
    gdi32
    msimg32
    uuid
    mfplat
    mfreadwrite
    mfuuid
    mf
    dwmapi
    advapi32
    winmm
    winhttp
    bcrypt
)
