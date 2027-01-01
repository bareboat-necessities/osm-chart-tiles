# Copyright (c) 2026 Mikhail Grushinskiy
cmake_minimum_required(VERSION 3.20)
project(consumer LANGUAGES CXX)
find_package(osea 7 CONFIG REQUIRED)
add_executable(client ../../examples/inspect.cpp)
target_link_libraries(client PRIVATE osea::osea)
