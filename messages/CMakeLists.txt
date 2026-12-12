cmake_minimum_required(VERSION 3.16)
project(HazardMessages CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Header-only message contracts (include/hznet). The server and client builds use the headers directly;
# this project only builds the round-trip test.
add_library(hznet_messages INTERFACE)
target_include_directories(hznet_messages INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")

add_executable(hznet_roundtrip tests/roundtrip.cpp)
target_link_libraries(hznet_roundtrip PRIVATE hznet_messages)
if(NOT MSVC)
  target_compile_options(hznet_roundtrip PRIVATE -Wall -Wextra)
endif()
