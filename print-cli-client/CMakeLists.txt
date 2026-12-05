cmake_minimum_required(VERSION 3.15)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_OBJCOPY aarch64-linux-gnu-objcopy)

project(print-cli-client VERSION 1.0.0 LANGUAGES C CXX)

set(COMMON_SRC_DIRS
    ${CMAKE_SOURCE_DIR}/common/src/print-handler.cpp
)

set(APP_SRC_FILE
    ${CMAKE_SOURCE_DIR}/*.c
    ${CMAKE_SOURCE_DIR}/*.cpp
)

set(APP_INC_DIRS
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/common/include
)

find_path(CUPS_INC NAMES cups/cups.h REQUIRED)

# Collect all sources using glob
file(GLOB SOURCES 
    ${APP_SRC_FILE}
)

file(GLOB COMMON_SOURCES
    ${COMMON_SRC_DIRS}
)

find_package(Cups REQUIRED)

add_executable(${PROJECT_NAME} ${SOURCES} ${COMMON_SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
        ${APP_INC_DIRS}
        ${CUPS_INC}
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    Cups::Cups
)

