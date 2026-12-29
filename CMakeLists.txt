cmake_minimum_required(VERSION 3.14)

if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.4" CACHE STRING "Minimum macOS version")
endif()

project(ImeAudio VERSION 2.0.7 LANGUAGES CXX C)

# macOS 平台层用 Objective-C++（.mm）实现；不启用 OBJCXX 时 CMake 不认识 .mm 扩展名，
if(APPLE)
    enable_language(OBJCXX)
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/app)

if(CMAKE_BUILD_TYPE STREQUAL Debug)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/app/lib/debug)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/app/lib/debug)
else()
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/app/lib/release)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/app/lib/release)
endif()

# Win32 unicode fix and msvc utf8 flag
if(WIN32)
    add_definitions(-DUNICODE)
    add_definitions(-D_UNICODE)

    if(MSVC)
        add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>")
        add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
        # 单个目标内多个源文件并行编译；不加时 MSVC 逐文件串行，多核闲置
        add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/MP>")
    endif()
endif()

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(WITH_DEBUG_OUTPUT "Enable debug output" OFF)

find_package(QT NAMES Qt6 COMPONENTS 
            Core 
            Widgets 
            Network 
            Concurrent REQUIRED)

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS 
            Core 
            Gui
            GuiPrivate
            CorePrivate
            Widgets 
            Network 
            Multimedia
            Concurrent
            Svg
            WebSockets
            LinguistTools REQUIRED)

set(QtModules 
      Qt${QT_VERSION_MAJOR}::Core 
      Qt${QT_VERSION_MAJOR}::Widgets 
      Qt${QT_VERSION_MAJOR}::Network 
      Qt${QT_VERSION_MAJOR}::Concurrent 
      Qt${QT_VERSION_MAJOR}::Multimedia
      Qt${QT_VERSION_MAJOR}::Svg
      # Chrome 扩展与程序之间的本机通道（输出到 Google 文档）
      Qt${QT_VERSION_MAJOR}::WebSockets
      # QZipReader：读 Google 表格导出的 XLSX。它是私有头，所在模块随 Qt 版本变过（6.11 在 Core，更早在 Gui），两个都链上
      Qt${QT_VERSION_MAJOR}::CorePrivate
      Qt${QT_VERSION_MAJOR}::GuiPrivate
)

# 3rdparty
add_subdirectory(third_party/kissfft)
add_subdirectory(third_party/QHotkey)

# Testing setup
enable_testing()

# src
include(Platform)
include(DeployQt)
include(Package)
include(LibArchive)
include(UioHook)
add_subdirectory(src)

# tests
add_subdirectory(tests)
if(APPLE)
    add_subdirectory(tests/acceptance)
endif()
