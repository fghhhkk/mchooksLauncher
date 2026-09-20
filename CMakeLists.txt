cmake_minimum_required(VERSION 3.15)
project(MCHooks LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(MCHooks WIN32
    src/Main.cpp
    src/App.cpp
    src/Injector.cpp
    src/ManualMapper.cpp
    src/Resource.rc
)

target_compile_definitions(MCHooks PRIVATE UNICODE _UNICODE)
target_compile_options(MCHooks PRIVATE /W4 /O2 /permissive-)

target_link_libraries(MCHooks PRIVATE
    gdiplus shell32 advapi32 dwmapi user32 gdi32 shlwapi
)

set_target_properties(MCHooks PROPERTIES
    OUTPUT_NAME "MCHooks"
    WIN32_EXECUTABLE TRUE
)