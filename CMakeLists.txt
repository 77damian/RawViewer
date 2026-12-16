cmake_minimum_required(VERSION 3.20)
project(RawViewer LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Ustawienie MTd dla zgodności ze statycznym SFML
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Opcje LibRaw
add_definitions(-DLIBRAW_NODLL)

# Pliki źródłowe LibRaw
file(GLOB_RECURSE LIBRAW_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/LibRaw/src/*.cpp"
)

# Wykluczenie plików placeholder (_ph.cpp) - duplikują symbole
list(FILTER LIBRAW_SOURCES EXCLUDE REGEX ".*_ph\\.cpp$")

add_library(libraw_static STATIC ${LIBRAW_SOURCES})
target_include_directories(libraw_static PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/LibRaw"
)

# ImGui + ImGui-SFML + ImGuiFileDialog
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/imgui")
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui-SFML.cpp
    ${IMGUI_DIR}/ImGuiFileDialog.cpp
)

add_library(imgui_static STATIC ${IMGUI_SOURCES})
target_include_directories(imgui_static PUBLIC
    ${IMGUI_DIR}
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/SFML-3.1.0/include"
)
target_compile_definitions(imgui_static PUBLIC
    SFML_STATIC
    IMGUI_USER_CONFIG="imconfig-SFML.h"
    USE_STD_FILESYSTEM
)

# Główna aplikacja
add_executable(RawViewer
    src/main.cpp
)

target_include_directories(RawViewer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/SFML-3.1.0/include"
    ${IMGUI_DIR}
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/LibRaw"
)

target_compile_definitions(RawViewer PRIVATE
    SFML_STATIC
    IMGUI_USER_CONFIG="imconfig-SFML.h"
    LIBRAW_NODLL
)

# Ścieżka do bibliotek SFML
set(SFML_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/SFML-3.1.0/build/lib/Debug")
target_link_directories(RawViewer PRIVATE ${SFML_LIB_DIR})

# Linkowanie bibliotek
target_link_libraries(RawViewer PRIVATE
    imgui_static
    libraw_static
    debug sfml-graphics-s-d.lib
    debug sfml-window-s-d.lib
    debug sfml-system-s-d.lib
    debug freetyped.lib
    opengl32
    gdi32
    winmm
    ws2_32
)
