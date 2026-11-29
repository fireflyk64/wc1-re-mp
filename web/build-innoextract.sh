#!/bin/bash
# innoextract for the browser page (web/page/inno-worker.js unpacks GOG installers with it), compiled to an ES module
# for a worker: DEPS/inno-build/innoextract.js and .wasm.  dosbox3d's scripts/build-web.sh builds it the same way.
#
#   web/build-innoextract.sh DEPS      (emcc on PATH)
#
# liblzma and the five Boost libraries innoextract links are compiled with em++ directly (Boost's own b2 emscripten
# toolset predates wasm objects).  innoextract and Boost report errors with C++ exceptions, hence -fwasm-exceptions
# everywhere (Emscripten turns throws into aborts otherwise).
set -euo pipefail
DEPS=$(mkdir -p "$1" && cd "$1" && pwd)
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}
INNO_VERSION=1.9
XZ_VERSION=5.4.6
BOOST_VERSION=1_83_0
SYSROOT=$(dirname "$(command -v emcc)")/cache/sysroot
[ -f "$DEPS/inno-build/innoextract.js" ] && exit 0
cd "$DEPS"
fetch() {    # URL FILE SHA-256
    [ -f "$2" ] || curl -fsSL -o "$2.part" "$1"
    [ -f "$2" ] || mv "$2.part" "$2"
    [ "$(cmake -E sha256sum "$2" | cut -d' ' -f1)" = "$3" ] || { echo "$2: not the expected file" >&2; exit 1; }
}
embuilder build zlib bzip2 > embuilder.log 2>&1
if [ ! -f "$DEPS/xz/lib/liblzma.a" ]; then
    fetch "https://github.com/tukaani-project/xz/releases/download/v$XZ_VERSION/xz-$XZ_VERSION.tar.gz" "xz-$XZ_VERSION.tar.gz" \
        aeba3e03bf8140ddedf62a0a367158340520f6b384f75ca6045ccc6c0d43fd5c
    [ -d "xz-$XZ_VERSION" ] || tar xzf "xz-$XZ_VERSION.tar.gz"
    emcmake cmake -S "xz-$XZ_VERSION" -B xz-build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF > xz-cmake.log
    cmake --build xz-build -j"$JOBS" --target liblzma > xz-build.log
    # (the library and its headers; xz's install wants its tools too)
    mkdir -p "$DEPS/xz/lib" "$DEPS/xz/include"
    cp xz-build/liblzma.a "$DEPS/xz/lib/"
    cp -R "xz-$XZ_VERSION/src/liblzma/api/." "$DEPS/xz/include/"
fi
if [ ! -f "$DEPS/boost/lib/libboost_iostreams.a" ]; then
    fetch "https://archives.boost.io/release/${BOOST_VERSION//_/.}/source/boost_$BOOST_VERSION.tar.gz" "boost_$BOOST_VERSION.tar.gz" \
        c0685b68dd44cc46574cce86c4e17c0f611b15e195be9848dfd0769a0a207628
    [ -d "boost_$BOOST_VERSION" ] || tar xzf "boost_$BOOST_VERSION.tar.gz"
    B="$DEPS/boost_$BOOST_VERSION"
    rm -rf "$DEPS/boost" "$DEPS/boost-obj"
    mkdir -p "$DEPS/boost/lib" "$DEPS/boost/include" "$DEPS/boost-obj"
    ln -sfn "$B/boost" "$DEPS/boost/include/boost"
    build_boost_lib() {
        local name=$1; shift; local objs=()
        for src in "$@"; do
            local o="$DEPS/boost-obj/${name}_$(basename "$src" .cpp).o"
            em++ -O2 -std=c++20 -fwasm-exceptions -I"$B" -DBOOST_ALL_NO_LIB -sUSE_ZLIB=1 -sUSE_BZIP2=1 -c "$B/$src" -o "$o"
            objs+=("$o")
        done
        emar rcs "$DEPS/boost/lib/libboost_$name.a" "${objs[@]}"
    }
    build_boost_lib system libs/system/src/error_code.cpp
    build_boost_lib date_time libs/date_time/src/gregorian/greg_month.cpp
    build_boost_lib filesystem $(cd "$B" && ls libs/filesystem/src/*.cpp | grep -v windows_file_codecvt)
    build_boost_lib program_options $(cd "$B" && ls libs/program_options/src/*.cpp | grep -v winmain)
    build_boost_lib iostreams libs/iostreams/src/file_descriptor.cpp libs/iostreams/src/mapped_file.cpp \
        libs/iostreams/src/zlib.cpp libs/iostreams/src/bzip2.cpp libs/iostreams/src/gzip.cpp
fi
fetch "https://github.com/dscharrer/innoextract/releases/download/$INNO_VERSION/innoextract-$INNO_VERSION.tar.gz" \
    "innoextract-$INNO_VERSION.tar.gz" 6344a69fc1ed847d4ed3e272e0da5998948c6b828cb7af39c6321aba6cf88126
[ -d "innoextract-$INNO_VERSION" ] || tar xzf "innoextract-$INNO_VERSION.tar.gz"
INNO_LINK="-fwasm-exceptions -sUSE_ZLIB=1 -sUSE_BZIP2=1 -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createInnoextract -sENVIRONMENT=worker \
    -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 -sEXPORTED_RUNTIME_METHODS=FS,callMain -sALLOW_MEMORY_GROWTH=1 \
    -sINITIAL_MEMORY=67108864 -sSTACK_SIZE=1048576 -sFORCE_FILESYSTEM=1"
rm -rf inno-build
# (innoextract's build-time version script still says cmake_minimum_required 2.8)
export CMAKE_POLICY_VERSION_MINIMUM=3.5
emcmake cmake -S "innoextract-$INNO_VERSION" -B inno-build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=BOTH \
    -DBOOST_ROOT="$DEPS/boost" -DBoost_INCLUDE_DIR="$DEPS/boost/include" -DBoost_LIBRARY_DIR="$DEPS/boost/lib" \
    -DBoost_NO_SYSTEM_PATHS=ON -DBoost_NO_BOOST_CMAKE=ON -DBoost_USE_STATIC_LIBS=ON \
    -DLZMA_INCLUDE_DIR="$DEPS/xz/include" -DLZMA_LIBRARY="$DEPS/xz/lib/liblzma.a" \
    -DZLIB_INCLUDE_DIR="$SYSROOT/include" -DZLIB_LIBRARY="$SYSROOT/lib/wasm32-emscripten/libz.a" \
    -DBZIP2_INCLUDE_DIR="$SYSROOT/include" -DBZIP2_LIBRARIES="$SYSROOT/lib/wasm32-emscripten/libbz2.a" \
    -DWITH_CONV=builtin -DSET_OPTIMIZATION_FLAGS=OFF -DUSE_LTO=OFF -DUSE_LDGOLD=OFF -DSET_WARNING_FLAGS=OFF \
    -DCMAKE_CXX_FLAGS="-O2 -fwasm-exceptions -sUSE_ZLIB=1 -sUSE_BZIP2=1 -DBOOST_ALL_NO_LIB" -DCMAKE_EXE_LINKER_FLAGS="$INNO_LINK" > inno-cmake.log
cmake --build inno-build -j"$JOBS" > inno-build.log 2>&1 || { tail -30 inno-build.log; exit 1; }
