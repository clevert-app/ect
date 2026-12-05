#!/bin/sh
set -e # -ex
trap exit INT
type git tar cmake ninja > /dev/null

if [ "$1" = fetch ]; then
  # > zlib-ng
  rm -rf third_party/zlib-ng
  mkdir -p third_party/zlib-ng
  t=third_party/fetch.zlib-ng_2-3-3.tar.gz
  [ -e $t ] || curl -o $t -L https://github.com/zlib-ng/zlib-ng/archive/refs/tags/2.3.3.tar.gz
  tar -xf $t --strip-components 1 -C third_party/zlib-ng
  # > libpng
  rm -rf third_party/libpng
  mkdir -p third_party/libpng
  t=third_party/fetch.libpng_1_6_59.tar.gz
  [ -e $t ] || curl -o $t -L https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.59.tar.gz
  tar -xf $t --strip-components 1 -C third_party/libpng
  # > giflib
  rm -rf third_party/giflib
  mkdir -p third_party/giflib
  t=third_party/fetch.giflib_5_2_2.tar.gz
  [ -e $t ] || curl -o $t -L https://deb.debian.org/debian/pool/main/g/giflib/giflib_5.2.2.orig.tar.gz
  tar -xf $t --strip-components 1 -C third_party/giflib
  # > libwebp
  rm -rf third_party/libwebp
  mkdir -p third_party/libwebp
  t=third_party/fetch.libwebp_commit_d7bc35d2a5df1e5dac63c07936acce0f8b20079b.tar.gz
  [ -e $t ] || curl -o $t -L https://github.com/webmproject/libwebp/archive/d7bc35d2a5df1e5dac63c07936acce0f8b20079b.tar.gz
  tar -xf $t --strip-components 1 -C third_party/libwebp
  for applet in webpinfo cwebp dwebp gif2webp img2webp webpmux; do
    sed -i.bak "s/int main(/int cmd_${applet}_main(/" third_party/libwebp/examples/$applet.c
  done
  sed -i.bak 's| find_package(${I_LIB})|if(I_LIB STREQUAL "JPEG" AND ECT_LIBJXL_SUPPORT)\nset(JPEG_FOUND TRUE)\nelse()\nfind_package(${I_LIB})\nendif()|' third_party/libwebp/cmake/deps.cmake
  # > libjxl + jpegli
  rm -rf third_party/libjxl
  mkdir -p third_party/libjxl
  t=third_party/fetch.libjxl_commit_12e4bf4087bcfc2a936596cade001f6a1f30b9ef.tar.gz
  [ -e $t ] || curl -o $t -L https://github.com/libjxl/libjxl/archive/12e4bf4087bcfc2a936596cade001f6a1f30b9ef.tar.gz
  tar -xf $t --strip-components 1 -C third_party/libjxl --exclude "*/tools/benchmark/metrics/*.sh"
  sed -i.bak -E \
    -e "s|local down_dir=|local down_dir=$PWD/third_party #|g" \
    -e 's|local local_fn=|local local_fn=$down_dir/fetch.$(basename $path)_commit_$sha.tar.gz ; if [ -e $local_fn ]; then t=$MYDIR/$path ; mkdir -p $t ; tar -zxf $local_fn -C $t --strip-components 1 ; return 0 ; fi #|g' \
    -e 's|if is_git_repository |if false |g' \
    -e '/download_github +(testdata|third_party\/(googletest|zlib|libpng)) /d' \
    third_party/libjxl/deps.sh
  (cd third_party/libjxl ; ./deps.sh ; rm -rf third_party/skcms/profiles/*)
  sed -i.bak 's|set(CMAKE_EXPORT_COMPILE_COMMANDS ON)||' third_party/libjxl/CMakeLists.txt
  # > jpegli inside libjxl
  rm -rf third_party/jpegli
  mkdir -p third_party/jpegli
  t=third_party/fetch.jpegli_commit_c7d342c25d3587ac0110c915989ad94f414b6c8d.tar.gz
  [ -e $t ] || curl -o $t -L https://github.com/google/jpegli/archive/c7d342c25d3587ac0110c915989ad94f414b6c8d.tar.gz
  tar -xf $t --strip-components 1 -C third_party/jpegli --exclude "*/doc" --exclude "*/*.md" --exclude "*/.*"
  jxl_dir=third_party/libjxl
  jpegli_dir=third_party/jpegli
  cp -a $jpegli_dir/lib/jpegli $jpegli_dir/lib/jpegli_lists.cmake $jxl_dir/lib/
  cp -a $jpegli_dir/tools/[cd]jpegli.cc $jxl_dir/tools/
  cp -a $jpegli_dir/lib/extras/enc/jpegli.* $jxl_dir/lib/extras/enc/
  cp -a $jpegli_dir/lib/extras/dec/jpegli.* $jxl_dir/lib/extras/dec/
  sed -i.bak -E \
    -e 's@lib/([^/]*)/(cms|color_encoding|codestream_header|types)\.h@jxl/\2.h@g' \
    -e 's@lib/([^/]*)/(color_encoding_internal|simd_util)\.h@lib/jxl/\2.h@g' \
    -e 's@"lib/base/include_jpeglib\.h"@"lib/extras/include_jpeglib.h"@' \
    -e 's@"lib/base/@"lib/jxl/base/@; s@"lib/extras/xyb_transform\.h"@"lib/jxl/enc_xyb.h"@' \
    -e 's/Jpegli/Jxl/g; s/JPEGLI_/JXL_/g; s/JXL_(ERROR|WARN|TRACE|CHECK)\b/JPEGLI_\1/g' \
    $jxl_dir/lib/extras/*/jpegli.* $jxl_dir/tools/[cd]jpegli.cc $jxl_dir/lib/jpegli/*
  sed -i.bak 's/} JxlDataType;/& int jpegli_bytes_per_sample(JxlDataType data_type);/' $jxl_dir/lib/include/jxl/types.h
  sed -i.bak 's|#include "lib/extras/include_jpeglib.h"|& \n #include "lib/jxl/base/common.h" \n namespace jpegli { using namespace jxl; }|' $jxl_dir/lib/jpegli/common.h
  sed -i.bak \
    -e 's/namespace jpegli {/namespace jxl {/' \
    -e 's/jpegli::/jxl::/g' \
    -e 's/namespace jpegli_tools {/& using namespace jpegxl::tools;/' \
    $jxl_dir/lib/extras/*/jpegli.* $jxl_dir/tools/[cd]jpegli.cc
  sed -i.bak 's|^find_package(JPEG)|set(JPEG_FOUND TRUE)\nset(JPEG_LIBRARIES JPEG::JPEG)\nset(JPEG_INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/include/jpegli")|' $jxl_dir/lib/jxl_extras.cmake
  echo '
    include(jpegli_lists.cmake)
    add_library(jpegli-static STATIC ${JPEGLI_INTERNAL_JPEGLI_SOURCES} ${JPEGLI_INTERNAL_JPEGLI_WRAPPER_SOURCES})
    add_library(JPEG::JPEG ALIAS jpegli-static)
    target_compile_options(jpegli-static PRIVATE ${JPEGXL_INTERNAL_FLAGS})
    target_link_libraries(jpegli-static PUBLIC jxl_base hwy Threads::Threads)
    set(JPEG_LIB_VERSION 62)
    set(BITS_IN_JSAMPLE 8)
    set(MEM_SRCDST_SUPPORTED 1)
    configure_file(../third_party/libjpeg-turbo/jconfig.h.in include/jpegli/jconfig.h)
    foreach(header jpeglib.h jmorecfg.h jerror.h)
      configure_file(../third_party/libjpeg-turbo/${header} include/jpegli/${header} COPYONLY)
    endforeach()
    target_include_directories(jpegli-static PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/include/jpegli)
    target_sources(jxl_extras-internal PRIVATE extras/dec/jpegli.cc extras/enc/jpegli.cc)
    target_link_libraries(jxl_extras-internal PRIVATE jpegli-static)
  ' >> $jxl_dir/lib/CMakeLists.txt
  echo '#include "ect_jpeg.cpp"' >> $jxl_dir/lib/jpegli/entropy_coding.cc
  for applet in jxlinfo cjxl djxl cjpegli djpegli; do
    file=$jxl_dir/tools/$applet.cc
    [ -e $file ] || file=$jxl_dir/tools/${applet}_main.cc
    sed -i.bak "s/int main(/extern \"C\" int cmd_${applet}_main(/" $file
  done
  # > finished
  exit
fi

if [ "$1" = build ]; then
  # === build, should after prepare, without modify source code # ./build.sh build profile-generate/profile-use
  # if [ ! -e $temp_dir/build ]; then
  #   tar -xf $dist_dir/prepare.tar.zst -C $temp_dir
  # fi
  # cd $temp_dir/build
  # export CC="gcc" CXX="g++" CFLAGS="-O3 -flto=auto" LDFLAGS="-Wl,--gc-sections" # gcc
  export CC="clang" CXX="clang++" CFLAGS="-O3 -flto=thin -g" LDFLAGS="-fuse-ld=lld -Wl,--icf=safe"
  if [ "$(uname) $(uname -m)" = "Linux x86_64" ]; then
    # apt-get install ccache cmake ninja-build
    # curl -O -L https://apt.llvm.org/llvm.sh # supports debian 13 and more
    # bash llvm.sh 23 -m https://mirrors.nju.edu.cn/llvm-apt ; apt-get purge --autoremove lldb-23 clangd-23 # or, only install clang-23 lld-23
    export PATH="/usr/lib/llvm-23/bin:$PATH"
    export LDFLAGS="$LDFLAGS -Wl,--gc-sections" # todo: fix ubuntu still link to system zlib
  elif [ "$(uname | cut -d "-" -f 1) $(uname -m)" = "MINGW64_NT x86_64" ]; then
    # C:\msys64\msys2_shell.cmd -clang64 -defterm -here -no-start
    # pacman --noconfirm -Syu --needed $(echo _clang_ccache_cmake_ninja | sed "s/_/ mingw-w64-clang-x86_64-/g")
    export LDFLAGS="$LDFLAGS -static -Wl,--gc-sections -Wl,--as-needed" # static link libc++
  elif [ "$(uname) $(uname -m)" = "Darwin arm64" ]; then
    # brew install llvm@23 lld@23 cmake ninja
    export PATH="$(brew --prefix llvm@23)/bin:$(brew --prefix lld@23)/bin:$PATH"
    export CFLAGS="$CFLAGS -mcpu=apple-m1 -mmacosx-version-min=14.0" MACOSX_DEPLOYMENT_TARGET=14.0
    export LDFLAGS="$LDFLAGS -Wl,-dead_strip"
    export CMAKE_TOOLCHAIN_FILE="$PWD/toolchain.tmp.cmake"
    printf "set(CMAKE_AR $(command -v llvm-ar))\nset(CMAKE_RANLIB $(command -v llvm-ranlib))\n" > "$CMAKE_TOOLCHAIN_FILE"
  else
    uname -a
    exit 1
  fi
  if [ "$2" = asan ]; then
    export CFLAGS="$CFLAGS -g -fsanitize=address,undefined -fno-omit-frame-pointer" # -Wcast-align
    export LDFLAGS="$LDFLAGS -fsanitize=address,undefined"
  elif [ "$2" = profile-generate ]; then
    # export CFLAGS="$CFLAGS -fprofile-update=atomic -fprofile-dir=$PWD/misc/pgo -fprofile-generate" # gcc
    export CFLAGS="$CFLAGS -fprofile-update=atomic -fprofile-generate"
  elif [ "$2" = profile-use ]; then
    # export CFLAGS="$CFLAGS -fprofile-update=atomic -fprofile-dir=$PWD/misc/pgo -fprofile-use" # gcc
    export CFLAGS="$CFLAGS -fprofile-use=$(cygpath -m "$PWD" 2> /dev/null || pwd)/build/misc/pgo"
    llvm-profdata merge -output=build/misc/pgo/default.profdata build/misc/pgo/*.profraw
  else
    echo "pgo not enabled"
  fi
  export CXXFLAGS="$CFLAGS"
  [ "$(command -v ccache)" != "" ] && export CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache # ln -sf /media/kkocdko/KK_TMP_1/home/.cache/ccache ~/.cache/ccache
  # > ect
  find build/ -mindepth 1 -maxdepth 1 ! -name misc -exec rm -rf {} + || true
  cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF
  cmake --build build
  llvm-objcopy --strip-all build/ect$([ -e build/ect.exe ] && echo ".exe")
  exit
fi

if [ "$1" = profile ]; then
  # === run and collect performance profile
  res=build/misc/res ; res_bak=build/misc/res_bak ; mkdir -p $res_bak
  add_res() { t=$res_bak/$1 ; [ "$(sha1sum $t | cut -d " " -f 1)" = $2 ] && return ; rm -rf $t ; curl -o $t -L "$3" ; [ "$(sha1sum $t | cut -d " " -f 1)" = $2 ] ; } # download if not match, then check again
  add_res 001.png c3ed16adab182be08d9482d884f9cf6019aaf9d1 https://user-images.githubusercontent.com/634063/202742985-bb3b3b94-8aca-404a-8d8a-fd6a6f030672.png # github desktop screenshot with alpha
  add_res 002.png c918ba3014052accbe558613c20b15ee6cd201d0 https://github.com/libjxl/testdata/raw/73695d303670c90e4d506ea89d9901b081385089/jxl/flower/flower.png # jxl flower big size test file
  add_res 003.png 227bbba753bbea386dfb1d7cb29a6ea0421ce6fc https://github.com/libjxl/testdata/raw/73695d303670c90e4d506ea89d9901b081385089/jxl/hdr_room.png # jxl hdr room test file
  add_res 004.apk 04c485c24e5078550a577ba7dd7105f9016d7e14 https://github.com/moonlight-stream/moonlight-android/releases/download/v12.2/app-nonRoot-release.apk # moonlight apk
  add_res 005.tgz 02e2546fde63f7ced89b74f0c76771cbe7b1845e https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.59.tar.gz # libpng source code
  add_res 006.zip d856b1ccd937c51aeb9c342e47666fb8c38e7e72 https://mattmahoney.net/dc/enwik8.zip # enwik8
  add_res 007.png a56b45cb4947d7de5941a870b1effe835be61803 https://github.com/utmapp/UTM/raw/refs/tags/v5.0.8/screenmac.png # hd screenshot with wallpaper
  add_res 008.png e9971039b78dad80a73af943235963382cc1679b https://github.com/FreeCAD/FreeCAD/raw/refs/tags/1.1.4/.github/images/bim.png # freecad bim screenshot
  rm -rf build/misc/pgo/default.profdata build/misc/pgo/*.profraw
  for i in 1 2; do # small files twice is enough
    rm -rf $res
    cp -a $res_bak $res
    export LLVM_PROFILE_FILE=build/misc/pgo/$i.%m.profraw
    launch() { time -p build/ect "$@" ; }
    command -v taskset && launch() { time -p taskset -c 2 build/ect "$@" ; }
    if false; then
    time -p build/ect --as cwebp -lossless $res/003.png -o $res/003.webp # to webp lossless
    time -p build/ect --as cwebp -lossless -sharp_yuv -m 6 $res/001.png -o $res/001.webp
    time -p build/ect --as cwebp -crop 100 200 1920 1080 $res/002.png -o $res/002.1.webp # to webp lossy
    time -p build/ect --as cwebp -crop 700 640 1280 720 $res/002.png -o $res/002.2.webp
    time -p build/ect --as dwebp -resize 1280 720 $res/002.1.webp -o $res/002.3.png # webp decode and resize
    time -p build/ect --as img2webp -lossy -sharp_yuv -m 6 $res/002.3.png $res/002.2.webp $res/002.3.png -o $res/002.323.webp # to webp animated
    time -p build/ect --as webpinfo pgo_res/002.323.webp
    launch --as cjxl --num_threads=3 -q 100 -e 8 $res/001.png $res/001.jxl # mathematically lossless
    launch --as cjxl --num_threads=3 -q 68 $res/002.png $res/002.jxl
    launch --as cjxl --num_threads=3 -q 85 -e 8 $res/003.png $res/003.jxl
    launch --as cjxl --num_threads=1 $res/006.gif $res/006.jxl
    launch --as djxl --num_threads=3 --pixels_to_jpeg $res/002.jxl $res/002.jpeg # to normal jpeg
    launch --as jxlinfo $res/002.jxl
    launch --as cjpegli -q 75 $res/001.png $res/001.jpg
    launch --as cjpegli -q 60 $res/002.png $res/002.jpg
    launch --as cjpegli -q 85 $res/003.png $res/003.jpg
    launch --as djpegli $res/002.jpg $res/002.jpg.png
    fi
    launch -6 $res/001.png $res/003.png # high level recompress
    launch -7 $res/005.tgz # gzip decompress + compress
    ZIPALIGN_THREADS_COUNT=3 ZIPALIGN_ZOPFLI_LEVEL=6 launch --as zipalign -z -f -P 4 4 $res/004.apk $res/004.o.apk
  done
  rm -rf $res
  exit
fi

if [ "$1" = bench ]; then
  # === to run benchmark
  res=build/misc/res ; res_bak=build/misc/res_bak ; rm -rf $res ; cp -a $res_bak $res
  [ "$2" = "" ] && exit 1
  name="$2"
  $name -2 $res/001.png # warmup
  launch() { time -p $name "$@" ; }
  command -v taskset && launch() { time -p taskset -c 2 $name "$@" ; }
  launch() { hyperfine --shell /bin/bash --style basic --metrics time_wall_clock:s -r 2 "$name $*" ; }
  launch() { hyperfine -r 5 "$name $*" ; }
  # > png and enwik8 zip
  launch -3 $res/001.png
  launch -6 $res/001.png
  launch -2 $res/002.png
  launch -6 $res/005.tgz
  launch -3 $res/006.zip
  # launch -6 $res/006.zip
  launch -5 $res/007.png
  launch -8 $res/008.png
  # > jpeg lossless transcode
  $name --as cwebp -lossless -crop 700 640 128 256 $res/002.png -o $res/102.webp
  $name --as dwebp $res/102.webp -o $res/102.png
  $name --as cjpegli -p 0 -q 80 $res/102.png $res/102.jpg
  $name --as cjpegli -p 0 -q 75 $res/002.png $res/002.jpg
  $name --as cjpegli -p 0 -q 80 $res/003.png $res/003.jpg
  $name --as cjpegli -p 0 -q 80 $res/007.png $res/007.jpg
  $name --as cjpegli -p 0 -q 95 $res/008.png $res/008.jpg
  cp /media/kkocdko/KK_TMP_1/guanggu-circle.jpg $res/201.jpg
  jpg_hash() { $name --as djpegli $1 "$1".png ; md5sum < "$1".png ; }
  jpg_launch() {
    hash_i=$(jpg_hash $1)
    launch -o "$1".o.jpg $1
    # hyperfine -r 5 --prepare "cp $1 $1.o.jpg" "ect_fhanau_70cd650 -progressive $1.o.jpg"
    hash_o=$(jpg_hash "$1".o.jpg)
    if [ "$hash_i" != "$hash_o" ]; then
      echo "error: file $i hash i=$hash_i o=$hash_o"
      exit 1
    fi
    ls -l "$1"
    ls -l "$1".o.jpg
    echo "====="
  }
  # jpg_launch $res/102.jpg
  jpg_launch $res/002.jpg
  jpg_launch $res/003.jpg
  jpg_launch $res/007.jpg
  jpg_launch $res/008.jpg
  jpg_launch $res/201.jpg
  # > apk
  i_apk=~/misc/res/pkgs/android/tasker/tasker.6.2.22.apk
  i_apk=~/misc/res/pkgs/android/wps/wps.16.8.6.v2.apk
  i_apk=$res_bak/004.apk
  export ZIPALIGN_THREADS_COUNT=3 ZIPALIGN_ZOPFLI_LEVEL=6
  launch --as zipalign -f -p -z 4 $i_apk $res/y.apk # or use -P 16 instead of -p
  zip_hash() { unzip -tqq $1 && unzip -p $1 | $(command -v md5 || echo md5sum) ; }
  hash_zip_i=$(zip_hash $i_apk)
  hash_zip_o=$(zip_hash $res/y.apk)
  if [ "$hash_zip_i" != "$hash_zip_o" ]; then
    echo "error: hash i=$hash_zip_i o=$hash_zip_o"
    exit 1
  fi
  du -sk $i_apk $res/y.apk
  exit
fi

exit 1

# https://blog.llvm.org/2019/09/closing-gap-cross-language-lto-between.html
