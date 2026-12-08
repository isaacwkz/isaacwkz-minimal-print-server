cmake_minimum_required(VERSION 3.15)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_OBJCOPY aarch64-linux-gnu-objcopy)

project(print-server VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(EXISTS "${CMAKE_SOURCE_DIR}/common")
    set(COMMON_DIR "${CMAKE_SOURCE_DIR}/common")
else()
    set(COMMON_DIR "${CMAKE_SOURCE_DIR}/../common")
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/third-party")
    set(THIRD_PARTY_DIR "${CMAKE_SOURCE_DIR}/third-party")
else()
    set(THIRD_PARTY_DIR "${COMMON_DIR}/third-party")
endif()

set(COMMON_SRC_DIRS
    ${COMMON_DIR}/src/*.cpp
)

set(THIRD_PARTY_INC_DIRS
    ${THIRD_PARTY_DIR}/cpp-httplib
    ${THIRD_PARTY_DIR}/stb
    ${THIRD_PARTY_DIR}/json/single_include
)

set(APP_SRC_FILE
    ${CMAKE_SOURCE_DIR}/src/*.c
    ${CMAKE_SOURCE_DIR}/src/*.cpp
)

set(APP_INC_DIRS
    ${CMAKE_SOURCE_DIR}/include
    ${COMMON_DIR}/include
)

find_path(CUPS_INC NAMES cups/cups.h REQUIRED)

# Collect all sources using glob
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    ${APP_SRC_FILE}
    ${COMMON_SRC_DIRS}
)

find_package(Cups REQUIRED)
find_package(Threads REQUIRED)

add_executable(${PROJECT_NAME} ${SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
        ${THIRD_PARTY_INC_DIRS}
        ${APP_INC_DIRS}
        ${CUPS_INC}
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    Cups::Cups
    Threads::Threads
)
