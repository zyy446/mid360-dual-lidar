cmake_minimum_required(VERSION 3.16)
project(redis_subscriber LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(hiredis CONFIG REQUIRED)

add_executable(redis_subscriber main.cpp)

target_link_libraries(redis_subscriber PRIVATE
    nlohmann_json::nlohmann_json
    hiredis::hiredis
)

if(WIN32)
    target_link_libraries(redis_subscriber PRIVATE ws2_32)
endif()
