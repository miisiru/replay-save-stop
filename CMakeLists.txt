cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

# FFmpeg (libavformat) is used to cut saved replays without re-encoding.
find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h REQUIRED)
find_library(AVFORMAT_LIBRARY avformat REQUIRED)
find_library(AVCODEC_LIBRARY avcodec REQUIRED)
find_library(AVUTIL_LIBRARY avutil REQUIRED)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE "${FFMPEG_INCLUDE_DIR}")
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE "${AVFORMAT_LIBRARY}" "${AVCODEC_LIBRARY}" "${AVUTIL_LIBRARY}")

if(WIN32)
  # Delay-load FFmpeg so the plugin still loads when OBS ships a different
  # FFmpeg version; trimming is then disabled (see replay_ffmpeg_available).
  file(STRINGS "${FFMPEG_INCLUDE_DIR}/libavformat/version_major.h" _avformat REGEX "define LIBAVFORMAT_VERSION_MAJOR")
  file(STRINGS "${FFMPEG_INCLUDE_DIR}/libavcodec/version_major.h" _avcodec REGEX "define LIBAVCODEC_VERSION_MAJOR")
  file(STRINGS "${FFMPEG_INCLUDE_DIR}/libavutil/version.h" _avutil REGEX "define LIBAVUTIL_VERSION_MAJOR")
  string(REGEX MATCH "[0-9]+" _avformat "${_avformat}")
  string(REGEX MATCH "[0-9]+" _avcodec "${_avcodec}")
  string(REGEX MATCH "[0-9]+" _avutil "${_avutil}")
  target_link_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE /DELAYLOAD:avformat-${_avformat}.dll /DELAYLOAD:avcodec-${_avcodec}.dll /DELAYLOAD:avutil-${_avutil}.dll
  )
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE delayimp)
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE src/plugin-main.cpp src/overlay.cpp src/replay-trim.cpp src/settings.cpp src/toast.cpp
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
