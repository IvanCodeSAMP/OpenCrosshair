cmake_minimum_required(VERSION 3.20)
project(OpenCrosshair LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "Для сборки нужны MSVC и Windows SDK с заголовками C++/WinRT.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(OpenCrosshairCore STATIC
    src/crosshair.cpp
    src/hotkeys.cpp
    src/profiles.cpp
)
target_include_directories(OpenCrosshairCore PUBLIC src)
target_compile_features(OpenCrosshairCore PUBLIC cxx_std_20)
target_compile_definitions(OpenCrosshairCore PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(OpenCrosshairCore PUBLIC $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/utf-8>)
target_link_libraries(OpenCrosshairCore PUBLIC gdiplus gdi32 shcore user32 windowsapp)

add_executable(OpenCrosshair WIN32 src/main.cpp src/app.cpp OpenCrosshair.rc)
target_link_options(OpenCrosshair PRIVATE /MANIFEST:NO)
target_link_libraries(OpenCrosshair PRIVATE OpenCrosshairCore comctl32 comdlg32 shell32)
set_target_properties(OpenCrosshair PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/dist"
)

include(CTest)
if(BUILD_TESTING)
    add_executable(OpenCrosshairTests tests/smoke.cpp)
    target_link_libraries(OpenCrosshairTests PRIVATE OpenCrosshairCore)
    add_test(NAME OpenCrosshair.Core COMMAND OpenCrosshairTests)
    add_test(NAME OpenCrosshair.Monitors COMMAND OpenCrosshair --list-monitors)
    set_tests_properties(OpenCrosshair.Monitors PROPERTIES
        PASS_REGULAR_EXPRESSION "[0-9]+x[0-9]+ at [-0-9]+,[-0-9]+"
        TIMEOUT 10
    )
endif()
