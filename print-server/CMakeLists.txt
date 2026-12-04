cmake_minimum_required(VERSION 3.15)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_OBJCOPY aarch64-linux-gnu-objcopy)

project(print-server VERSION 1.0.0 LANGUAGES C CXX)

# set(THIRD_PARTY_SRC_DIRS
#     ${CMAKE_SOURCE_DIR}/third-party/
# )

set(THIRD_PARTY_INC_DIRS
    ${CMAKE_SOURCE_DIR}/cpp-httplib
)

set(APP_SRC_FILE
    ${CMAKE_SOURCE_DIR}/src/*.c
    ${CMAKE_SOURCE_DIR}/src/*.cpp
)

set(APP_INC_DIRS
    ${CMAKE_SOURCE_DIR}/include
)


# Collect all sources using glob
file(GLOB_RECURSE SOURCES 
    # ${THIRD_PARTY_SRC_DIRS} 
    ${APP_SRC_FILE}
)

add_executable(${PROJECT_NAME} ${SOURCES})

target_include_directories(${PROJECT_NAME}
    PRIVATE
        ${THIRD_PARTY_INC_DIRS}
        ${APP_INC_DIRS}
)
