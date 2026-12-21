# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# Copyright (c) 2026 RandyLua (GitHub: @RandyLuaW)

cmake_minimum_required(VERSION 3.21)
project(BipedRootUAFFix VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static CRT (/MT), matching standard SKSE plugins and zero runtime DLL dependencies.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

find_package(CommonLibSSE CONFIG REQUIRED)

add_library(${PROJECT_NAME} SHARED
    src/main.cpp
)

if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /W4 /WX-)
    target_link_options(${PROJECT_NAME} PRIVATE /PDBALTPATH:%_PDB%)
endif ()

target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSSE::CommonLibSSE)

set_target_properties(${PROJECT_NAME} PROPERTIES
    PREFIX ""
    OUTPUT_NAME "BipedRootUAFFix"
)
