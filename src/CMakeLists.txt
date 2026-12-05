cmake_minimum_required(VERSION 3.26 FATAL_ERROR)
project(ect VERSION 2.1.1 LANGUAGES CXX C)
cmake_policy(SET CMP0048 NEW)
cmake_policy(SET CMP0074 NEW) # allow use of ZLIB_ROOT
cmake_policy(SET CMP0135 NEW) # timestamp does not matter for local external project
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 17)
add_compile_definitions(_FILE_OFFSET_BITS=64) # always use 64 bits off_t
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib-ng/zlib-ng.h.in")
  message (FATAL_ERROR "third_party/zlib-ng not initialized")
endif()
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpng/png.h")
  message (FATAL_ERROR "third_party/libpng not initialized")
endif()
if(NOT CMAKE_CXX_FLAGS MATCHES "-O3" OR NOT CMAKE_C_FLAGS MATCHES "-O3")
  message(WARNING "missing -O3 inside CXX_FLAGS or CMAKE_C_FLAGS, will be slow")
endif()

option(ECT_MULTITHREADING "Enable multithreaded processing support" ON) # set to off is unsupported now
option(ECT_LIBWEBP_SUPPORT "The libwebp support" ON)
option(ECT_LIBJXL_SUPPORT "The libjxl (and jpegli) support" ON)

add_executable(ect
  main.cpp
  support.cpp
  ect_png.cpp
  # headers
  support.h
  ect_png.h
)
add_executable(ect::ect ALIAS ect)
target_include_directories(ect PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Allow Win32 ANSI APIs like CreateFileA to use UTF-8 path
if(WIN32)
  enable_language(RC)
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/utf8.manifest" CONTENT [=[<?xml version="1.0" encoding="UTF-8" standalone="yes"?><assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"><assemblyIdentity type="win32" name="ect" version="1.0.0.0" processorArchitecture="*" /><application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings><activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage><longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware></windowsSettings></application></assembly>]=])
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/utf8_manifest.rc" CONTENT "1 24 \"${CMAKE_CURRENT_BINARY_DIR}/utf8.manifest\"\n")
  target_sources(ect PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/utf8_manifest.rc")
endif()

if(MINGW)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-mno-ms-bitfields>)
  add_compile_options($<$<COMPILE_LANGUAGE:C>:-mno-ms-bitfields>)
endif()

if(NOT MSVC)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wno-sign-compare -Wno-unused -Wno-unused-parameter")
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wno-sign-compare -Wno-unused -Wno-unused-parameter")
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|x64)")
  add_definitions(-DHWY_BASELINE_TARGETS=HWY_AVX2)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=x86-64-v3 -maes -mpclmul") # the mpclmul is not inside x86-64-v3
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -march=x86-64-v3 -maes -mpclmul")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)")
  add_definitions(-DHWY_BASELINE_TARGETS=HWY_NEON)
  set(PNG_ARM_NEON "on") # really useful or not?
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=armv8.1-a") # for mac-arm64, may need mcpu=apple-m1
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -march=armv8.1-a")
endif()

set(ZLIB_ALIASES ON)
set(ZLIB_COMPAT ON)
set(BUILD_TESTING OFF)
set(WITH_ALL_FALLBACKS OFF)
set(WITH_AVX512 OFF)
set(WITH_AVX512VNNI OFF)
set(WITH_VPCLMULQDQ OFF)
set(WITH_RUNTIME_CPU_DETECTION OFF)
add_subdirectory("third_party/zlib-ng")
add_library(ZLIB::ZLIB ALIAS zlib-ng)
set(ZLIB_LIBRARY zlib-ng)
set(ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/third_party/zlib-ng" CACHE PATH "" FORCE)

set(PNG_SHARED OFF)
set(PNG_TESTS OFF)
set(SKIP_INSTALL_ALL ON)
add_subdirectory("third_party/libpng")
add_library(PNG::PNG ALIAS png_static)
set(PNG_LIBRARY PNG::PNG)
set(PNG_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpng" "${CMAKE_CURRENT_BINARY_DIR}/third_party/libpng")
set(PNG_INCLUDE_DIR ${PNG_INCLUDE_DIRS})
set(PNG_PNG_INCLUDE_DIR ${PNG_INCLUDE_DIRS})

add_library(giflib STATIC
  third_party/giflib/dgif_lib.c
  third_party/giflib/egif_lib.c
  third_party/giflib/gif_err.c
  third_party/giflib/gif_err.c
  third_party/giflib/gifalloc.c
  third_party/giflib/openbsd-reallocarray.c
)
target_include_directories(giflib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/giflib")
add_library(GIF::GIF ALIAS giflib)
set(GIF_LIBRARY GIF::GIF)
set(GIF_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/giflib")

add_subdirectory(zopfli EXCLUDE_FROM_ALL)

target_link_libraries(ect
  ZLIB::ZLIB
  PNG::PNG
  GIF::GIF
  zopfli::zopfli
)

if(ECT_LIBWEBP_SUPPORT)
  set(WEBP_USE_THREAD OFF CACHE BOOL "" FORCE)
  set(WEBP_UNICODE OFF CACHE BOOL "" FORCE)
  set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
  set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
  set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
  set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
  set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
  add_subdirectory(third_party/libwebp)
  foreach(tool webpinfo cwebp dwebp)
    set_property(TARGET ${tool} PROPERTY EXCLUDE_FROM_ALL TRUE)
  endforeach()
  add_library(ect_libwebp_tools OBJECT
    third_party/libwebp/examples/webpinfo.c
    third_party/libwebp/examples/cwebp.c
    third_party/libwebp/examples/dwebp.c
    third_party/libwebp/examples/gif2webp.c
    third_party/libwebp/examples/img2webp.c
    third_party/libwebp/examples/webpmux.c
  )
  target_link_libraries(ect_libwebp_tools PRIVATE exampleutil imageioutil imagedec imageenc webpdemux libwebpmux webp)
  target_link_libraries(ect ect_libwebp_tools)
  target_compile_definitions(ect PRIVATE ECT_LIBWEBP_SUPPORT=1)
endif()

if(ECT_LIBJXL_SUPPORT)
  set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_BENCHMARK OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_DOXYGEN OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_MANPAGES OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_JNI OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_SJPEG OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_OPENEXR OFF CACHE BOOL "" FORCE)
  set(JPEGXL_ENABLE_TCMALLOC OFF CACHE BOOL "" FORCE)
  add_definitions(-DHWY_COMPILE_ONLY_STATIC)
  add_subdirectory(third_party/libjxl EXCLUDE_FROM_ALL)
  add_library(ect_libjxl_tools OBJECT
    third_party/libjxl/tools/jxlinfo.cc
    third_party/libjxl/tools/cjxl_main.cc
    third_party/libjxl/tools/djxl_main.cc
    third_party/libjxl/tools/cjpegli.cc
    third_party/libjxl/tools/djpegli.cc
  )
  target_link_libraries(ect_libjxl_tools PRIVATE jpegli-static jxl_extras-internal jxl_threads jxl_tool)
  target_include_directories(jpegli-static PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(ect ect_libjxl_tools JPEG::JPEG)
  target_compile_definitions(ect PRIVATE ECT_LIBJXL_SUPPORT=1)
endif()

if(NOT ECT_MULTITHREADING)
  target_compile_definitions(ect PRIVATE NOMULTI=1)
endif()

target_sources(ect PRIVATE zipalign/ZipAlignMain.cpp zipalign/ZipAlign.cpp zipalign/ZipEntry.cpp zipalign/ZipFile.cpp)
