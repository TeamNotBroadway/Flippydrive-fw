#!/bin/bash
# Rebuild OffBroadway/swiss-gc 40a65cb3 (1867-fd-4) with devkitPPC r47.1.
# Run on x86-64 Linux/WSL. Optional offline inputs in build/third-party are
# <project>.git mirrors with full history, and the archives listed below.
set -euo pipefail
export LC_ALL=C TZ=UTC
root=$(cd "$(dirname "$0")/.." && pwd -P)
source "$root/tools/env.sh"
source "$root/tools/prepare_gc.sh"
if (( $# > 1 )) || [[ $# == 1 && $1 != --no-verify ]]; then
    echo "Usage: bash tools/build_swiss.sh [--no-verify]" >&2
    exit 2
fi
fd_check_build_tools
cache=$root/build/third-party
W=${FD_THIRD_PARTY:-$HOME/fd-build/third-party}/swiss
trap 'echo "Swiss build failed at line $LINENO. See logs under $W" >&2' ERR
S=$W/src
B=$W/libbuild
jobs=${JOBS:-8}
image=${IMG:-${DEVKITPRO:-}}
check_devkitppc "$image"
cmake_dir=$image/cmake
if [[ ! -d $cmake_dir ]]; then
    cmake_dir=$cache/opt/devkitpro/cmake
fi
if [[ ! -x $image/devkitPPC/bin/powerpc-eabi-gcc || ! -f $cmake_dir/GameCube.cmake ]]; then
    echo "Need devkitpro/devkitppc:20250727 including opt/devkitpro/cmake in $image" >&2
    exit 1
fi

# Overlay the read-only SDK. Only the private copies of CMake, the PPC
# portlibs and the tool links are changed by this build.
export DEVKITPRO=$W/dkp TMPDIR=$W/tmp
export DEVKITPPC=$DEVKITPRO/devkitPPC
export PORTLIBS_ROOT=$DEVKITPRO/portlibs PORTLIBS_PREFIX=$DEVKITPRO/portlibs/ppc
export PATH=$DEVKITPPC/bin:$DEVKITPRO/tools/bin:$PATH
mkdir -p "$cache" "$S" "$B" "$TMPDIR" "$PORTLIBS_ROOT" "$DEVKITPRO/tools/bin"
# Concurrent package checks share this checkout and its generated files.
exec 9>"$W/build.lock"
flock 9
ln -sfn "$image/devkitPPC" "$DEVKITPPC"
ln -sfn "$image/portlibs/gamecube" "$PORTLIBS_ROOT/gamecube"
for f in "$image"/tools/bin/*; do
    ln -sfn "$f" "$DEVKITPRO/tools/bin/"
done

# The pinned Swiss commit is no longer on a branch. Fetch by object ID
# without tags, retaining the ancestry needed for the embedded version.
checkout() {
    local commit=$2 name=${1##*/} url=https://github.com/$1.git
    local dest=$S/$name
    if [[ -d $cache/$name.git ]]; then url=$cache/$name.git; fi
    if [[ ! -d $dest/.git ]]; then git init -q "$dest"; fi
    if ! git -C "$dest" cat-file -e "$commit^{commit}" 2>/dev/null; then
        git -C "$dest" fetch -q --no-tags "$url" "$commit"
    fi
    git -C "$dest" checkout -q --detach "$commit"
}

download() {
    local file=$cache/$1 digest=$2 url=$3
    if [[ ! -f $file ]]; then
        curl -fsSL --retry 3 -o "$file.part" "$url"
        echo "$digest  $file.part" | sha256sum -c --quiet
        mv "$file.part" "$file"
    else
        echo "$digest  $file" | sha256sum -c --quiet
    fi
}

checkout extremscorner/pacman-packages f33af2f574707c4bec7bdadbcebb43da3901f9bd
PK=$S/pacman-packages
mkdir -p "$DEVKITPRO/cmake"
cp -a "$cmake_dir/." "$DEVKITPRO/cmake/"
cp "$PK/libogc2-cmake/ogc-common.cmake" "$DEVKITPRO/cmake/"
cp "$PK/libogc2-cmake/libogc.cmake" "$DEVKITPRO/cmake/Platform/"

build_portlibs=false
if ! gc_swiss_zlib "$W" >/dev/null; then
    build_portlibs=true
    mkdir -p "$PORTLIBS_PREFIX"
    # Invalidate the old stamp before copying anything. An interrupted
    # installation must never advertise stock zlib as the Swiss build.
    rm -f "$B/portlibs.done"
    cp -a "$image/portlibs/ppc/." "$PORTLIBS_PREFIX/"
    rm -f "$PORTLIBS_PREFIX"/lib/libz.* "$PORTLIBS_PREFIX"/include/{zlib,zconf}.h \
        "$PORTLIBS_PREFIX/lib/pkgconfig/zlib.pc"
fi

# libogc2 r2241.4887481. CubeBoot uses a different revision.
ogc_rev=4887481e900917ad94d98b69c33eedeeca4d800b
ogc_lib=$DEVKITPRO/libogc2/lib/cube/libogc.a
if ! gc_library_current "$B/ogc.done" "$ogc_rev" "$ogc_lib"; then
    checkout extremscorner/libogc2 "$ogc_rev"
    env -u CFLAGS -u CXXFLAGS make -B -C "$S/libogc2" -j"$jobs" >"$W/ogc.log" 2>&1
    make -C "$S/libogc2" install >>"$W/ogc.log"
    gc_library_stamp "$ogc_rev" "$ogc_lib" > "$B/ogc.done"
fi

# The vendor's portlibs replace zlib 1.3 with zlib-ng in compatibility mode.
CF="-O2 -mcpu=750 -meabi -mhard-float -ffunction-sections -fdata-sections"
if "$build_portlibs"; then
    download libdeflate-1.24.tar.gz ad8d3723d0065c4723ab738be9723f2ff1cb0f1571e8bfcf0301ff9661f475e8 \
        https://github.com/ebiggers/libdeflate/archive/refs/tags/v1.24.tar.gz
    download xxHash-0.8.3.tar.gz aae608dfe8213dfd05d909a57718ef82f30722c392344583d3f39050c7f29a80 \
        https://github.com/Cyan4973/xxHash/archive/refs/tags/v0.8.3.tar.gz
    download zlib-ng-2.2.4.tar.gz a73343c3093e5cdc50d9377997c3815b878fd110bf6511c2c7759f2afb90f5a3 \
        https://github.com/zlib-ng/zlib-ng/archive/refs/tags/2.2.4.tar.gz
    (
        cd "$B"
        export CFLAGS="$CF" CXXFLAGS="$CF" CPPFLAGS="-I$PORTLIBS_PREFIX/include" LDFLAGS="-L$PORTLIBS_PREFIX/lib"
        rm -rf -- "$B/inst"
        for pkg in libdeflate-1.24 xxHash-0.8.3 zlib-ng-2.2.4; do
            rm -rf -- "$pkg"
            tar xf "$cache/$pkg.tar.gz"
        done
        patch -Np0 -i "$PK/ppc-libxxhash/xxHash-0.8.3.patch"
        build_portlib() {
            local src=$1
            shift
            powerpc-eabi-cmake -S "$src" -B "$src/build" -DCMAKE_INSTALL_PREFIX="$PORTLIBS_PREFIX" "$@"
            cmake --build "$src/build" -j "$jobs"
            DESTDIR=$B/inst cmake --install "$src/build"
        }
        build_portlib libdeflate-1.24 -DLIBDEFLATE_BUILD_GZIP=OFF -DLIBDEFLATE_BUILD_SHARED_LIB=OFF
        CFLAGS="${CF/-O2/-O3}" CXXFLAGS="${CF/-O2/-O3}" \
            build_portlib xxHash-0.8.3/cmake_unofficial -DCMAKE_BUILD_TYPE=None -DXXHASH_BUILD_XXHSUM=OFF
        build_portlib zlib-ng-2.2.4 -DZLIB_ENABLE_TESTS=OFF -DZLIB_COMPAT=ON
    ) >"$W/portlibs.log"
    cp -a "$B/inst$PORTLIBS_PREFIX/." "$PORTLIBS_PREFIX/"
    gc_library_stamp "$gc_portlibs_version" "$PORTLIBS_PREFIX"/lib/lib{deflate,xxhash,z}.a \
        > "$B/portlibs.done.part"
    mv "$B/portlibs.done.part" "$B/portlibs.done"
fi

dvm_rev=87e908c063d841e4645194bd20992a14d6f884ed
fatfs_rev=966554a2c1ec9178343300280520ed3dd9288502
dvm_lib=$DEVKITPRO/libogc2/lib/cube/libdvm.a
if ! gc_library_current "$B/dvm.done" "$dvm_rev $fatfs_rev" "$dvm_lib"; then
    checkout extremscorner/libdvm "$dvm_rev"
    checkout extremscorner/fatfs-mod "$fatfs_rev"
    (
        cd "$S/libdvm"
        mkdir -p fatfs
        git -C "$S/fatfs-mod" archive HEAD | tar -x -C fatfs
        catnip build gamecube
        DESTDIR=$B/dvminst catnip install gamecube
    ) >"$W/dvm.log" 2>&1
    cp -a "$B/dvminst$DEVKITPRO/." "$DEVKITPRO/"
    gc_library_stamp "$dvm_rev $fatfs_rev" "$dvm_lib" > "$B/dvm.done"
fi

# libpsoarchive's configure adds only WORDS_BIGENDIAN on this target.
pso_rev=53113b3347c9e3b650b1278b06ba8950fc4b3d23
pso_lib=$PORTLIBS_PREFIX/lib/libpsoarchive.a
if ! gc_library_current "$B/pso.done" "$pso_rev" "$pso_lib"; then
    checkout extremscorner/libpsoarchive "$pso_rev"
    (
        cd "$S/libpsoarchive"
        mkdir -p "$B/pso" "$PORTLIBS_PREFIX/include/psoarchive"
        for f in error AFS-read AFS-write GSL-read GSL-write PRS-comp PRS-decomp PRSD-crypt PRSD-decomp PRSD-comp; do
            powerpc-eabi-gcc $CF -DWORDS_BIGENDIAN -Iinclude -c "src/$f.c" -o "$B/pso/$f.o"
        done
        powerpc-eabi-ar rcs "$B/pso.new.a" "$B/pso/"*.o
        mv "$B/pso.new.a" "$pso_lib"
        cp include/*.h "$PORTLIBS_PREFIX/include/psoarchive/"
    )
    gc_library_stamp "$pso_rev" "$pso_lib" > "$B/pso.done"
fi

# The image's gxtexconv 1.0.6 writes a zeroed TPL header. Build r88 with
# static FreeImage 3.18.0 and just the GL types used by its DXT encoder.
X=$W/gxbin
if [[ ! -x $X/gxtexconv ]]; then
    download FreeImage3180.zip f41379682f9ada94ea7b34fe86bf9ee00935a3147be41b6569c9605a53e438fd \
        https://downloads.sourceforge.net/project/freeimage/Source%20Distribution/3.18.0/FreeImage3180.zip
    FI=$B/FreeImage
    python3 -m zipfile -e "$cache/FreeImage3180.zip" "$B"
    # FreeImage's bundled JXR codec calls _byteswap_ulong without a prototype.
    CXXFLAGS="-O2 -fPIC -fexceptions -fvisibility=hidden -std=c++14 -DNO_LCMS -D__ANSI__" \
        CFLAGS="-O2 -fPIC -fexceptions -fvisibility=hidden -DNO_LCMS -D__ANSI__ -DHAVE_UNISTD_H -Wno-error=implicit-function-declaration" \
        make -C "$FI" -f Makefile.gnu -j"$jobs" libfreeimage.a >"$W/fi.log" 2>&1
    checkout extremscorner/gamecube-tools 2eecc969b974535746c61bf948b7e00cf93dbc18
    G=$S/gamecube-tools
    mkdir -p "$X/glstub/GL" "$X/o"
    printf '%s\n' 'typedef unsigned char GLboolean, GLubyte; typedef unsigned int GLenum, GLuint; typedef int GLint;' \
        'typedef short GLshort; typedef unsigned short GLushort; typedef void GLvoid;' \
        '#define GL_FALSE 0' '#define GL_TRUE 1' >"$X/glstub/GL/gl.h"
    (
        cd "$X/o"
        for f in "$G"/dxtn/source/*.c; do gcc -O2 -I"$X/glstub" -c "$f" -o "${f##*/}.o"; done
        for f in "$G"/squish/source/*.cpp; do g++ -O2 -c "$f" -o "${f##*/}.o"; done
        for f in "$G"/gxtool/*.cpp; do
            g++ -O2 -std=c++17 -DPACKAGE_VERSION='"1.0.4"' -I"$X/glstub" \
                -I"$G/dxtn/source" -I"$G/squish/source" -I"$FI/Source" -c "$f" -o "${f##*/}.o"
        done
        g++ -o "$X/gxtexconv" ./*.o "$FI/libfreeimage.a"
    )
fi
ln -sfn "$X/gxtexconv" "$DEVKITPRO/tools/bin/gxtexconv"

# The packer uses 7-Zip 24.09 with -mf=ppc -mx=9, without a Git trailer.
if [[ ! -x $W/7z/7zz ]]; then
    download 7z.tar.xz 914c7e20ad5ef8e4d3cf08620ff8894b28fe11b7eb99809d6930870fbe48a281 \
        https://github.com/ip7z/7zip/releases/download/24.09/7z2409-linux-x64.tar.xz
    mkdir -p "$W/7z"
    tar xJf "$cache/7z.tar.xz" -C "$W/7z" 7zz
fi
ln -sfn "$W/7z/7zz" "$DEVKITPRO/tools/bin/7z"

commit=40a65cb37d1efd9271500d3e0566dec0bbd77930
select_upstream swiss-gc "$commit"
if [[ -n $upstream ]]; then
    # The upstream Makefiles generate files under the source directory.
    SW=$(mktemp -d "$W/swiss-gc.XXXXXXXX")
    trap 'rm -rf -- "$SW"' EXIT
    cp -R "$upstream/cube" "$SW/"
else
    checkout OffBroadway/swiss-gc "$commit"
    SW=$S/swiss-gc
    # Pin the historical origin/master in our private checkout, yielding 1867-fd-4.
    git -C "$SW" update-ref refs/remotes/origin/master HEAD~4
    git -C "$SW" config core.abbrev 8
fi
cd "$SW"
make -C cube/patches >"$W/sw-patches.log" 2>&1

cd cube/swiss
rm -rf build swiss.elf swiss.dol source/images/images.tpl source/images/images.h
mkdir build
(
    cd source/images/buttons
    gxtexconv -s buttons.scf -d "$SW/cube/swiss/build/buttons.d" -o "$SW/cube/swiss/build/buttons.tpl"
)
# The source leaves two padding bytes in the last tile of image 4 unspecified.
# Reproduce the vendor's 55 31 before compiling the generated texture.
printf '\x55\x31' | dd of=build/buttons.tpl bs=1 seek=$((0x14dd)) conv=notrunc status=none
debug="-g -fdebug-prefix-map=$SW=${upstream:-$root/build/source/upstream/swiss-gc}"
make -j"$jobs" CPPFLAGS="$debug" >"$W/sw-swiss.log" 2>&1
cd ../packer
rm -rf build swiss.elf swiss.dol
make CPPFLAGS="$debug" >"$W/pk.log" 2>&1
check_gc_image swiss-gc.dol swiss.dol "$@"
cp swiss.dol "$root/build/swiss-gc.dol"
out=$root/build/source/gamecube
mkdir -p "$out"
for ext in elf dol; do
    cp "swiss.$ext" "$out/swiss-gc.$ext"
    cp "../swiss/swiss.$ext" "$out/swiss-inner.$ext"
done
echo "Built build/swiss-gc.dol"
