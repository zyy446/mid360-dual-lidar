cmake_minimum_required(VERSION 3.16)
project(livox_pcl_demo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(LIVOX_SDK2_ROOT "${PROJECT_ROOT}/Livox-SDK2-master/Livox-SDK2-master")

find_package(PCL CONFIG REQUIRED COMPONENTS
    common
    io
    filters
    search
    kdtree
    segmentation
    visualization
)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(hiredis CONFIG REQUIRED)

add_executable(livox_pcl_demo main.cpp logger.cpp)

target_link_libraries(livox_pcl_demo PRIVATE
    ${PCL_LIBRARIES}
    hiredis::hiredis
    nlohmann_json::nlohmann_json
    ws2_32
)

target_include_directories(livox_pcl_demo PRIVATE
    "${LIVOX_SDK2_ROOT}/include"
)

find_library(LIVOX_SDK2_LIB
    NAMES livox_lidar_sdk_shared livox_lidar_sdk_static
    PATHS
      "${LIVOX_SDK2_ROOT}/build/sdk_core/Release"
      "${LIVOX_SDK2_ROOT}/build/Release"
      "${LIVOX_SDK2_ROOT}/build/sdk_core"
      "${LIVOX_SDK2_ROOT}/build"
    NO_DEFAULT_PATH
)

if(NOT LIVOX_SDK2_LIB)
    message(FATAL_ERROR "�Ҳ��� livox_lidar_sdk_shared.lib / livox_lidar_sdk_static.lib")
endif()

message(STATUS "Using Livox SDK2 lib: ${LIVOX_SDK2_LIB}")
target_link_libraries(livox_pcl_demo PRIVATE ${LIVOX_SDK2_LIB})

if(MSVC)
    target_compile_definitions(livox_pcl_demo PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(livox_pcl_demo PRIVATE /utf-8)
endif()
