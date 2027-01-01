cmake_minimum_required(VERSION 3.16)
project(server CXX)

# The server for the records from the ZCU208. For Windows, with MinGW (included in CLion).

set(CMAKE_CXX_STANDARD 20)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(server server.cpp ../analyze/record.cpp)
target_include_directories(server PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../analyze")
target_link_options(server PRIVATE -static)
target_link_libraries(server PRIVATE ws2_32 iphlpapi)
