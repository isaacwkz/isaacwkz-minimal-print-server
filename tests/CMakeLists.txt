cmake_minimum_required(VERSION 3.16)

project(print-server-utests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(EXISTS "${CMAKE_SOURCE_DIR}/common")
    set(ROOT_DIR "${CMAKE_SOURCE_DIR}")
else()
    set(ROOT_DIR "${CMAKE_SOURCE_DIR}/..")
endif()

set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
add_subdirectory(
    "${ROOT_DIR}/common/third-party/Catch2"
    "${CMAKE_BINARY_DIR}/Catch2"
    EXCLUDE_FROM_ALL
)

find_path(CUPS_INC NAMES cups/cups.h REQUIRED)
find_package(Cups REQUIRED)
find_package(Threads REQUIRED)

add_executable(print-scheduler-tests
    "${CMAKE_SOURCE_DIR}/test-print-scheduler.cpp"
    "${ROOT_DIR}/print-server/src/print-scheduler.cpp"
    "${ROOT_DIR}/print-server/src/logger.cpp"
    "${ROOT_DIR}/common/src/printer-driver.cpp"
)

target_include_directories(print-scheduler-tests PRIVATE
    "${ROOT_DIR}/print-server/include"
    "${ROOT_DIR}/common/include"
    "${CUPS_INC}"
)

target_compile_options(print-scheduler-tests PRIVATE -Wall -Wextra)

target_link_libraries(print-scheduler-tests PRIVATE
    Catch2::Catch2WithMain
    Cups::Cups
    Threads::Threads
)

add_executable(http-server-tests
    "${CMAKE_SOURCE_DIR}/test-http-server.cpp"
    "${ROOT_DIR}/print-server/src/http-server.cpp"
    "${ROOT_DIR}/print-server/src/image-handler.cpp"
    "${ROOT_DIR}/print-server/src/logger.cpp"
    "${ROOT_DIR}/common/src/printer-driver.cpp"
)

target_include_directories(http-server-tests PRIVATE
    "${ROOT_DIR}/print-server/include"
    "${ROOT_DIR}/common/include"
    "${CUPS_INC}"
)

target_include_directories(http-server-tests SYSTEM PRIVATE
    "${ROOT_DIR}/common/third-party/cpp-httplib"
    "${ROOT_DIR}/common/third-party/stb"
    "${ROOT_DIR}/common/third-party/json/single_include"
)

target_compile_options(http-server-tests PRIVATE -Wall -Wextra)

target_link_libraries(http-server-tests PRIVATE
    Catch2::Catch2WithMain
    Cups::Cups
    Threads::Threads
)

enable_testing()
add_test(NAME print-scheduler-tests COMMAND print-scheduler-tests)
add_test(NAME http-server-tests COMMAND http-server-tests)
