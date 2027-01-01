cmake_minimum_required(VERSION 3.20)
project(OEL-Recomp-Launcher LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_executable(OEL-Recomp-Launcher WIN32
    src/main.cpp
    src/aci_menu.cpp
    src/resources.rc
    src/app.manifest
)

target_include_directories(OEL-Recomp-Launcher PRIVATE src)

target_compile_definitions(OEL-Recomp-Launcher PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

target_compile_options(OEL-Recomp-Launcher PRIVATE
    -O2
    -Wall
    -Wno-missing-field-initializers
)

target_link_libraries(OEL-Recomp-Launcher PRIVATE
    gdiplus
    comctl32
    comdlg32
    shell32
    shlwapi
    dwmapi
    ole32
    uuid
    iphlpapi
    ws2_32
    secur32
    crypt32
    winhttp
    bcrypt
    advapi32
    user32
    gdi32
)
