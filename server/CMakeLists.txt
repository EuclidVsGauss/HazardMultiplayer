cmake_minimum_required(VERSION 3.16)
project(HazardServer CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../common/HazardEngine.cmake")
hz_add_engine(hazard_mp_engine)

add_executable(hazard_server
  src/main.cpp
  src/Server.cpp
  src/Net.cpp
  src/Profiles.cpp)
target_include_directories(hazard_server PRIVATE src)
target_link_libraries(hazard_server PRIVATE hazard_mp_engine)

# Determinism self-test: runs the same scene twice in one process and compares the hashes tick by tick.
add_executable(hazard_sim_selftest "${CMAKE_CURRENT_LIST_DIR}/../common/tests/sim_selftest.cpp")
target_link_libraries(hazard_sim_selftest PRIVATE hazard_mp_engine)
