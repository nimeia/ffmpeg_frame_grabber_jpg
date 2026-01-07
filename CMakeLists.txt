cmake_minimum_required(VERSION 3.16)
project(ffmpeg_frame_grabber LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(FFG_ENABLE_SANITIZERS "Enable ASAN/UBSAN (debug builds only)" OFF)

if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2)
  if(FFG_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

# ---- FFmpeg dependency resolution ----
#
# Linux/macOS typically use pkg-config.
# On Windows, a smoother workflow is vcpkg, which exports FFmpeg targets via
#   find_package(unofficial-ffmpeg CONFIG REQUIRED)
# (Install: vcpkg install ffmpeg)

set(FFG_FFMPEG_PROVIDER "")

if(WIN32)
  find_package(unofficial-ffmpeg CONFIG QUIET)
  if(TARGET unofficial::ffmpeg::avformat AND TARGET unofficial::ffmpeg::avcodec)
    set(FFG_FFMPEG_PROVIDER "vcpkg")
  endif()
endif()

if(FFG_FFMPEG_PROVIDER STREQUAL "")
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(AVFORMAT REQUIRED IMPORTED_TARGET libavformat)
  pkg_check_modules(AVCODEC  REQUIRED IMPORTED_TARGET libavcodec)
  pkg_check_modules(AVUTIL   REQUIRED IMPORTED_TARGET libavutil)
  pkg_check_modules(SWSCALE  REQUIRED IMPORTED_TARGET libswscale)
  set(FFG_FFMPEG_PROVIDER "pkg-config")
endif()

add_executable(file2udp src/file2udp.cpp src/ffg_common.cpp)
add_executable(grab_frames src/grab_frames.cpp src/ffg_common.cpp)

foreach(t file2udp grab_frames)
  target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  if(FFG_FFMPEG_PROVIDER STREQUAL "vcpkg")
    target_link_libraries(${t} PRIVATE
      unofficial::ffmpeg::avformat
      unofficial::ffmpeg::avcodec
      unofficial::ffmpeg::avutil
      unofficial::ffmpeg::swscale
    )
  else()
    target_link_libraries(${t} PRIVATE PkgConfig::AVFORMAT PkgConfig::AVCODEC PkgConfig::AVUTIL PkgConfig::SWSCALE)
  endif()
  if(NOT MSVC)
    target_link_libraries(${t} PRIVATE m)
  endif()
endforeach()

