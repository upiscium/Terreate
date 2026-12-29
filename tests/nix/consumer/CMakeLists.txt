# The consumer project of docs/getting-started.md, way A (see flake.nix next to this file).
cmake_minimum_required(VERSION 3.28)
project(app CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)   # no C++ modules; keeps compile_commands.json readable by clangd

find_package(Terreate 0.3 REQUIRED COMPONENTS Graphics)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE Terreate::Graphics)
