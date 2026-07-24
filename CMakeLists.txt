cmake_minimum_required(VERSION 3.24)
project(gal_year VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/utf-8)
endif()

option(GAL_YEAR_BUILD_TESTS "Build gal-year tests" ON)
option(GAL_YEAR_ENABLE_MYSQL "Enable MySQL Connector/C++ integration" ON)
option(GAL_YEAR_FETCH_DEPS "Fetch third-party dependencies" ON)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

if(GAL_YEAR_FETCH_DEPS)
  set(OPENXLSX_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
  set(OPENXLSX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(openxlsx
    GIT_REPOSITORY https://github.com/troldal/OpenXLSX.git
    GIT_TAG v0.3.2
    GIT_SHALLOW TRUE
    GIT_SUBMODULES ""
    PATCH_COMMAND ${CMAKE_COMMAND} -DOPENXLSX_SOURCE_DIR=<SOURCE_DIR>
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchOpenXLSX.cmake)

  set(LXW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LXW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(USE_SYSTEM_MINIZIP OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(libxlsxwriter
    GIT_REPOSITORY https://github.com/jmcnamara/libxlsxwriter.git
    GIT_TAG v1.2.4
    GIT_SHALLOW TRUE
    GIT_SUBMODULES "")

  set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
  FetchContent_Declare(zlib
    GIT_REPOSITORY https://github.com/madler/zlib.git
    GIT_TAG v1.3.1
    GIT_SHALLOW TRUE
    GIT_SUBMODULES "")

  set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.12.0
    GIT_SHALLOW TRUE
    GIT_SUBMODULES "")

  set(UTF8PROC_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(utf8proc
    GIT_REPOSITORY https://github.com/JuliaStrings/utf8proc.git
    GIT_TAG v2.10.0
    GIT_SHALLOW TRUE
    GIT_SUBMODULES "")

  if(MSVC)
    set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
    set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(HTTP_ONLY ON CACHE BOOL "" FORCE)
    set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
    set(CURL_USE_OPENSSL OFF CACHE BOOL "" FORCE)
    set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
    set(CURL_DISABLE_LDAPS ON CACHE BOOL "" FORCE)
    set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
    set(CURL_USE_LIBSSH OFF CACHE BOOL "" FORCE)
    set(USE_NGHTTP2 OFF CACHE BOOL "" FORCE)
    set(USE_LIBIDN2 OFF CACHE BOOL "" FORCE)
    set(CURL_ZLIB OFF CACHE BOOL "" FORCE)
    set(CURL_BROTLI OFF CACHE BOOL "" FORCE)
    set(CURL_ZSTD OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(curl
      GIT_REPOSITORY https://github.com/curl/curl.git
      GIT_TAG curl-8_21_0
      GIT_SHALLOW TRUE
      GIT_SUBMODULES "")
  endif()

  FetchContent_MakeAvailable(openxlsx zlib)
  if(TARGET zlibstatic AND NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
    set(ZLIB_LIBRARY zlibstatic CACHE STRING "" FORCE)
    set(ZLIB_INCLUDE_DIR "${zlib_SOURCE_DIR}" CACHE PATH "" FORCE)
  endif()
  FetchContent_MakeAvailable(libxlsxwriter nlohmann_json utf8proc)
  if(MSVC)
    FetchContent_MakeAvailable(curl)
  endif()
endif()

if(NOT MSVC)
  find_package(CURL REQUIRED)
endif()

set(GAL_YEAR_MYSQL_TARGET "")
if(GAL_YEAR_ENABLE_MYSQL)
  set(MYSQL_CONCPP_ROOT "C:/Program Files/MySQL/mysql-connector-c++-9.7.0-winx64"
      CACHE PATH "MySQL Connector/C++ installation")
  find_package(mysql-concpp CONFIG COMPONENTS jdbc QUIET
    PATHS "${MYSQL_CONCPP_ROOT}" NO_DEFAULT_PATH)
  if(TARGET mysql::concpp-jdbc)
    set(GAL_YEAR_MYSQL_TARGET mysql::concpp-jdbc)
  else()
    message(WARNING "MySQL Connector/C++ JDBC not found; building database stubs")
    set(GAL_YEAR_ENABLE_MYSQL OFF)
  endif()
endif()

if(TARGET OpenXLSX::OpenXLSX)
  set(GAL_YEAR_OPENXLSX_TARGET OpenXLSX::OpenXLSX)
elseif(TARGET OpenXLSX)
  set(GAL_YEAR_OPENXLSX_TARGET OpenXLSX)
else()
  message(FATAL_ERROR "OpenXLSX target was not created")
endif()

if(TARGET xlsxwriter)
  set(GAL_YEAR_XLSXWRITER_TARGET xlsxwriter)
elseif(TARGET xlsxwriter::xlsxwriter)
  set(GAL_YEAR_XLSXWRITER_TARGET xlsxwriter::xlsxwriter)
else()
  message(FATAL_ERROR "libxlsxwriter target was not created")
endif()

if(TARGET utf8proc)
  set(GAL_YEAR_UTF8PROC_TARGET utf8proc)
elseif(TARGET utf8proc::utf8proc)
  set(GAL_YEAR_UTF8PROC_TARGET utf8proc::utf8proc)
else()
  message(FATAL_ERROR "utf8proc target was not created")
endif()

add_library(gal_year_core STATIC
  src/config.cpp
  src/database.cpp
  src/http.cpp
  src/matcher.cpp
  src/sync.cpp
  src/text.cpp
  src/xlsx.cpp)
target_include_directories(gal_year_core PUBLIC include)
target_compile_definitions(gal_year_core PUBLIC
  GAL_YEAR_VERSION="${PROJECT_VERSION}"
  GAL_YEAR_MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/migrations"
  $<$<BOOL:${GAL_YEAR_ENABLE_MYSQL}>:GAL_YEAR_HAS_MYSQL=1>)
target_link_libraries(gal_year_core PUBLIC
  ${GAL_YEAR_OPENXLSX_TARGET}
  ${GAL_YEAR_XLSXWRITER_TARGET}
  ${GAL_YEAR_UTF8PROC_TARGET}
  nlohmann_json::nlohmann_json
  CURL::libcurl)
if(GAL_YEAR_ENABLE_MYSQL)
  target_link_libraries(gal_year_core PUBLIC ${GAL_YEAR_MYSQL_TARGET})
  if(DEFINED mysql-concpp_PLUGIN_DIR)
    file(TO_CMAKE_PATH "${mysql-concpp_PLUGIN_DIR}" GAL_YEAR_MYSQL_PLUGIN_DIR)
    target_compile_definitions(gal_year_core PUBLIC
      GAL_YEAR_DEFAULT_MYSQL_PLUGIN_DIR="${GAL_YEAR_MYSQL_PLUGIN_DIR}")
  endif()
endif()

if(MSVC)
  target_compile_options(gal_year_core PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(gal_year_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(gal-year src/main.cpp)
target_link_libraries(gal-year PRIVATE gal_year_core)
if(WIN32)
  add_custom_command(TARGET gal-year POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_RUNTIME_DLLS:gal-year>
      $<TARGET_FILE_DIR:gal-year>
    COMMAND_EXPAND_LISTS)
endif()

if(MSVC AND GAL_YEAR_ENABLE_MYSQL AND MYSQL_CONCPP_RUNTIME_LIBRARY_DIR)
  add_custom_command(TARGET gal-year POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${MYSQL_CONCPP_RUNTIME_LIBRARY_DIR}/mysqlcppconn-10-vs14.dll"
      "$<TARGET_FILE_DIR:gal-year>")
endif()

if(GAL_YEAR_BUILD_TESTS)
  set(BUILD_TESTING ON CACHE BOOL "" FORCE)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.15.0
    GIT_SHALLOW TRUE
    GIT_SUBMODULES "")
  FetchContent_MakeAvailable(Catch2)
  enable_testing()
  add_executable(gal_year_tests tests/test_core.cpp)
  target_link_libraries(gal_year_tests PRIVATE gal_year_core Catch2::Catch2WithMain)
  if(WIN32)
    add_custom_command(TARGET gal_year_tests POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:gal_year_tests>
        $<TARGET_FILE_DIR:gal_year_tests>
      COMMAND_EXPAND_LISTS)
  endif()
  if(WIN32)
    add_executable(gal_year_fake_curl tests/fake_curl.cpp)
    target_compile_definitions(gal_year_tests PRIVATE
      GAL_YEAR_FAKE_CURL_PATH="$<TARGET_FILE:gal_year_fake_curl>")
    add_dependencies(gal_year_tests gal_year_fake_curl)
  endif()
  include(CTest)
  include(Catch)
  catch_discover_tests(gal_year_tests)
endif()
