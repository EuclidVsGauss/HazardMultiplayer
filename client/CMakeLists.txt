cmake_minimum_required(VERSION 3.16)
project(HazardClient CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../common/HazardEngine.cmake")
hz_add_engine(hazard_mp_engine)

add_executable(hazard_client
  src/main.cpp
  src/Client.cpp
  src/NetClient.cpp
  src/Chat.cpp
  src/PartySelect.cpp)
target_include_directories(hazard_client PRIVATE src)
target_link_libraries(hazard_client PRIVATE hazard_mp_engine)
