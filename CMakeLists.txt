cmake_minimum_required(VERSION 3.16)

# Cross-compiled for the R36S (32-bit ARM, hard float) by tools/r36s/build.sh.
project(shadowfight2 C ASM)

set(SF_SDL2_PREFIX "" CACHE PATH "prefix holding the armhf SDL2 (include/SDL2, lib/libSDL2.so)")
set(SF_ZLIB_PREFIX "" CACHE PATH "prefix holding the armhf zlib (include/zlib.h, lib/libz.a)")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)   # gnu99: POSIX + GNU extensions
add_compile_options(
  -Wall -Wextra -Wno-unused-parameter
  -Wno-format-truncation -Wno-deprecated-declarations   # known-harmless noise: fixed-size path buffers, mallinfo
  -fno-strict-aliasing
  -marm -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -mtune=cortex-a35
  -O2 -g -fno-omit-frame-pointer
)
add_link_options(-static-libgcc)

include_directories(src)
if(SF_SDL2_PREFIX)
  include_directories(${SF_SDL2_PREFIX}/include ${SF_SDL2_PREFIX}/include/SDL2)
  link_directories(${SF_SDL2_PREFIX}/lib)
endif()
if(SF_ZLIB_PREFIX)
  include_directories(${SF_ZLIB_PREFIX}/include)
  link_directories(${SF_ZLIB_PREFIX}/lib)
endif()

file(GLOB_RECURSE SF_SOURCES
  ${CMAKE_SOURCE_DIR}/src/*.c
  ${CMAKE_SOURCE_DIR}/src/*.S
)

add_executable(shadowfight2.armhf ${SF_SOURCES})

# ui_assets.S .incbin's the PNGs and cursor.rgba; CMake's dependency scan does not see them.
file(GLOB SF_UI_ASSETS ${CMAKE_SOURCE_DIR}/src/assets/*.png ${CMAKE_SOURCE_DIR}/src/assets/*.rgba)
set_source_files_properties(${CMAKE_SOURCE_DIR}/src/s3e/ui_assets.S
  PROPERTIES OBJECT_DEPENDS "${SF_UI_ASSETS}")

# zlib is linked statically (the device may not ship a 32-bit one); SDL2 is
# a normal shared library, found on the device or in libs.armhf next to the
# binary.
target_link_libraries(shadowfight2.armhf SDL2 -Wl,-Bstatic z -Wl,-Bdynamic m pthread dl)
set_target_properties(shadowfight2.armhf PROPERTIES
  BUILD_RPATH "\$ORIGIN/libs.armhf" INSTALL_RPATH "\$ORIGIN/libs.armhf")
