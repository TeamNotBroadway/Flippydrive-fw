#!/bin/bash
# Rebuild swiss-gc 40a65cb (rev 1867-fd-4) the way original/extracted/swiss-gc.dol was built. Run inside WSL.
# Work dir ~/fd-build/swiss, overlay DEVKITPRO ~/fd-build/dkp-swiss, swiss checkout ~/ext/swiss-gc.
# Output cube/packer/swiss.dol, byte-identical to original/extracted/swiss-gc.dol (no git hash appended).
# Vendor state the repository does not carry, each taken from the original:
# - GIT_REVISION "1867-fd-4" is `git rev-list origin/master --count`-fd-(commits past it): origin/master
#   was a6ca4c9c (HEAD~4) at build time, so the ref is pinned there.
# - gxtexconv is gamecube-tools r88.2eecc96 (gamecube-tools-git at pacman-packages f33af2f), built by hand
#   against FreeImage 3.18.0. The image's gxtexconv 1.0.6 writes a TPL with a zeroed header.
# - buttons.tpl bytes 0x14dd-0x14de (end of image 4, 52x68 I8, in its partial last tile) are 55 31 in
#   the original; r88 writes 00 0b. Not determined by the source; patched in.
# - the packer's xz is 7-Zip 24.09 (7zz, `7z a -mf=ppc -mx=9`); 25.00 is later than the build.
set -e
IMG=${IMG:-/mnt/c/Tools/devkitppc-20250727/root/opt/devkitpro}
W=~/fd-build/swiss; S=$W/src; B=$W/libbuild; SW=~/ext/swiss-gc
export DEVKITPRO=$HOME/fd-build/dkp-swiss
export DEVKITPPC=$DEVKITPRO/devkitPPC
export PORTLIBS_ROOT=$DEVKITPRO/portlibs PORTLIBS_PREFIX=$DEVKITPRO/portlibs/ppc
export PATH=$DEVKITPPC/bin:$DEVKITPRO/tools/bin:/mnt/c/Tools/cmake-3.31.8-linux-x86_64/bin:/mnt/c/Tools/ninja-linux-1.12.1:$PATH
CF="-O2 -mcpu=750 -meabi -mhard-float -ffunction-sections -fdata-sections"   # ppcvars.sh
mkdir -p $S $B
PK=~/ext/pacman-packages   # extremscorner/pacman-packages at f33af2f

# overlay: image devkitPPC/tools, copied cmake + portlibs/ppc minus zlib 1.3 (zlib-ng-compat replaces it)
if [ ! -d $DEVKITPRO ]; then
  mkdir -p $DEVKITPRO/portlibs
  ln -s $IMG/devkitPPC $DEVKITPRO/devkitPPC; mkdir -p $DEVKITPRO/tools/bin  # gxtexconv replaced below; base_tools puts tools/bin first in PATH
  for f in $IMG/tools/*; do [ "${f##*/}" = bin ] || ln -s $f $DEVKITPRO/tools/; done
  for f in $IMG/tools/bin/*; do ln -s $f $DEVKITPRO/tools/bin/; done
  cp -a $IMG/cmake $DEVKITPRO/cmake
  for p in gamecube wii wiiu; do ln -s $IMG/portlibs/$p $DEVKITPRO/portlibs/$p; done
  cp -a $IMG/portlibs/ppc $DEVKITPRO/portlibs/ppc
  rm -f $PORTLIBS_PREFIX/lib/libz.* $PORTLIBS_PREFIX/include/zlib.h $PORTLIBS_PREFIX/include/zconf.h $PORTLIBS_PREFIX/lib/pkgconfig/zlib.pc
  git -C $PK show f33af2f:libogc2-cmake/ogc-common.cmake > $DEVKITPRO/cmake/ogc-common.cmake
  git -C $PK show f33af2f:libogc2-cmake/libogc.cmake > $DEVKITPRO/cmake/Platform/libogc.cmake
fi

# libogc2 4887481 -> "libogc2 r2241.4887481"
if [ ! -f $DEVKITPRO/libogc2/lib/cube/libogc.a ]; then
  [ -d $S/libogc2 ] || git clone -q --shared /mnt/c/Tools/libogc2 $S/libogc2
  git -C $S/libogc2 checkout -q 4887481
  (cd $S/libogc2; env -u CFLAGS -u CXXFLAGS make -j16 >$W/ogc.log 2>&1; make install >$W/ogc-inst.log 2>&1)
fi

dl(){ [ -f $S/$2 ] || curl -sL -o $S/$2 $1; }
dl https://github.com/ebiggers/libdeflate/archive/refs/tags/v1.24.tar.gz libdeflate-1.24.tar.gz
dl https://github.com/Cyan4973/xxHash/archive/refs/tags/v0.8.3.tar.gz xxHash-0.8.3.tar.gz
dl https://github.com/zlib-ng/zlib-ng/archive/refs/tags/2.2.4.tar.gz zlib-ng-2.2.4.tar.gz
echo "ad8d3723d0065c4723ab738be9723f2ff1cb0f1571e8bfcf0301ff9661f475e8  $S/libdeflate-1.24.tar.gz
aae608dfe8213dfd05d909a57718ef82f30722c392344583d3f39050c7f29a80  $S/xxHash-0.8.3.tar.gz
a73343c3093e5cdc50d9377997c3815b878fd110bf6511c2c7759f2afb90f5a3  $S/zlib-ng-2.2.4.tar.gz" | sha256sum -c --quiet

if [ ! -f $PORTLIBS_PREFIX/lib/libxxhash.a ]; then
  export CFLAGS="$CF" CXXFLAGS="$CF" CPPFLAGS="-I$PORTLIBS_PREFIX/include" LDFLAGS="-L$PORTLIBS_PREFIX/lib"
  cd $B; rm -rf inst; for t in libdeflate-1.24 xxHash-0.8.3 zlib-ng-2.2.4; do tar xf $S/$t.tar.gz; done
  inst(){ DESTDIR=$B/inst cmake --install $1 >/dev/null; }
  (cd libdeflate-1.24; powerpc-eabi-cmake -B build -DCMAKE_INSTALL_PREFIX=$PORTLIBS_PREFIX -DLIBDEFLATE_BUILD_GZIP=OFF -DLIBDEFLATE_BUILD_SHARED_LIB=OFF >/dev/null; cmake --build build >/dev/null; inst build)
  (cd xxHash-0.8.3; git -C $PK show f33af2f:ppc-libxxhash/xxHash-0.8.3.patch > $B/xx.patch; (cd ..; patch -Np 0 -i xx.patch >/dev/null)
   export CFLAGS="${CFLAGS/-O2/-O3}" CXXFLAGS="${CXXFLAGS/-O2/-O3}"
   powerpc-eabi-cmake cmake_unofficial -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=$PORTLIBS_PREFIX -DXXHASH_BUILD_XXHSUM=OFF >/dev/null; cmake --build build >/dev/null; inst build)
  (cd zlib-ng-2.2.4; powerpc-eabi-cmake -B build-compat -DCMAKE_INSTALL_PREFIX=$PORTLIBS_PREFIX -DZLIB_ENABLE_TESTS=OFF -DZLIB_COMPAT=ON >/dev/null; cmake --build build-compat >/dev/null; inst build-compat)
  cp -a $B/inst$PORTLIBS_PREFIX/. $PORTLIBS_PREFIX/
  unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS
fi

# libdvm 87e908c (last before 2025-06-05) + fatfs-mod 966554a (pinned submodule)
if [ ! -f $DEVKITPRO/libogc2/lib/cube/libdvm.a ]; then
  [ -d $S/libdvm ] || git clone -q https://github.com/extremscorner/libdvm.git $S/libdvm
  [ -d $S/fatfs-mod ] || git clone -q https://github.com/extremscorner/fatfs-mod.git $S/fatfs-mod
  git -C $S/libdvm checkout -q 87e908c; git -C $S/fatfs-mod checkout -q 966554a2c1ec9178343300280520ed3dd9288502
  rm -rf $S/libdvm/fatfs $S/libdvm/build; cp -a $S/fatfs-mod $S/libdvm/fatfs
  rm -rf $B/dvminst; (cd $S/libdvm; catnip build gamecube >$W/dvm.log 2>&1; DESTDIR=$B/dvminst catnip install gamecube >>$W/dvm.log 2>&1)
  cp -a $B/dvminst$DEVKITPRO/. $DEVKITPRO/
fi

# libpsoarchive 53113b3: no autotools here, so compile src/*.c directly (configure adds only WORDS_BIGENDIAN)
if [ ! -f $PORTLIBS_PREFIX/lib/libpsoarchive.a ]; then
  [ -d $S/libpsoarchive ] || git clone -q https://github.com/extremscorner/libpsoarchive.git $S/libpsoarchive
  cd $S/libpsoarchive; git checkout -q 53113b3347c9e3b650b1278b06ba8950fc4b3d23
  rm -rf ../psob; mkdir ../psob
  for f in error AFS-read AFS-write GSL-read GSL-write PRS-comp PRS-decomp PRSD-crypt PRSD-decomp PRSD-comp; do
    powerpc-eabi-gcc $CF -DWORDS_BIGENDIAN -Iinclude -c src/$f.c -o ../psob/$f.o; done
  powerpc-eabi-ar cru $PORTLIBS_PREFIX/lib/libpsoarchive.a ../psob/*.o; powerpc-eabi-ranlib $PORTLIBS_PREFIX/lib/libpsoarchive.a
  mkdir -p $PORTLIBS_PREFIX/include/psoarchive; cp include/*.h $PORTLIBS_PREFIX/include/psoarchive/
fi

# gxtexconv r88 + FreeImage 3.18.0 (static), compiled directly: no autotools here
X=~/ext/gxbin
if [ ! -x $X/gxtexconv ]; then
  dl "https://downloads.sourceforge.net/project/freeimage/Source%20Distribution/3.18.0/FreeImage3180.zip" FreeImage3180.zip
  echo "f41379682f9ada94ea7b34fe86bf9ee00935a3147be41b6569c9605a53e438fd  $S/FreeImage3180.zip" | sha256sum -c --quiet
  FI=$B/FreeImage; [ -d $FI ] || (cd $B; python3 -m zipfile -e $S/FreeImage3180.zip . >/dev/null)
  (cd $FI; CXXFLAGS="-O2 -fPIC -fexceptions -fvisibility=hidden -std=c++14 -DNO_LCMS -D__ANSI__" \
    CFLAGS="-O2 -fPIC -fexceptions -fvisibility=hidden -DNO_LCMS -D__ANSI__" make -f Makefile.gnu -j8 libfreeimage.a >$W/fi.log 2>&1)
  G=$S/gamecube-tools; [ -d $G ] || git clone -q https://github.com/extremscorner/gamecube-tools.git $G
  git -C $G checkout -q 2eecc96
  mkdir -p $X/glstub/GL $X/o; cd $X/o; rm -f *.o
  printf '%s\n' 'typedef unsigned char GLboolean, GLubyte; typedef unsigned int GLenum, GLuint; typedef int GLint;' \
    'typedef short GLshort; typedef unsigned short GLushort; typedef void GLvoid;' '#define GL_FALSE 0' '#define GL_TRUE 1' > $X/glstub/GL/gl.h
  for f in $G/dxtn/source/*.c; do gcc -O2 -I$X/glstub -c $f -o ${f##*/}.o; done
  for f in $G/squish/source/*.cpp; do g++ -O2 -c $f -o ${f##*/}.o; done
  for f in $G/gxtool/*.cpp; do g++ -O2 -std=c++17 -DPACKAGE_VERSION='"1.0.4"' -I$X/glstub -I$G/dxtn/source -I$G/squish/source -I$FI/Source -c $f -o ${f##*/}.o; done
  g++ -o $X/gxtexconv *.o $FI/libfreeimage.a
fi
ln -sf $X/gxtexconv $DEVKITPRO/tools/bin/gxtexconv

# 7-Zip 24.09 as `7z`
Z=~/ext/7zz-2409
if [ ! -x $Z/7zz ]; then
  mkdir -p $Z; curl -fsSL -o $Z/7z.tar.xz https://github.com/ip7z/7zip/releases/download/24.09/7z2409-linux-x64.tar.xz
  echo "914c7e20ad5ef8e4d3cf08620ff8894b28fe11b7eb99809d6930870fbe48a281  $Z/7z.tar.xz" | sha256sum -c --quiet
  tar xJf $Z/7z.tar.xz -C $Z 7zz
fi
mkdir -p ~/ext/fakebin7; ln -sf $Z/7zz ~/ext/fakebin7/7z; export PATH=~/ext/fakebin7:$PATH

cd $SW; git checkout -q 40a65cb37d1efd9271500d3e0566dec0bbd77930
git update-ref refs/remotes/origin/master a6ca4c9c
make -C cube/patches >$W/sw-patches.log 2>&1
cd cube/swiss; rm -rf build swiss.elf swiss.dol source/images/images.tpl source/images/images.h; mkdir build
(cd source/images/buttons; gxtexconv -s buttons.scf -d $SW/cube/swiss/build/buttons.d -o $SW/cube/swiss/build/buttons.tpl)
printf '\x55\x31' | dd of=build/buttons.tpl bs=1 seek=$((0x14dd)) conv=notrunc 2>/dev/null
make >$W/sw-swiss.log 2>&1
cd ../packer; rm -rf build swiss.dol swiss.elf; make >$W/pk.log 2>&1
cmp swiss.dol /mnt/f/flippydrive-fw/original/extracted/swiss-gc.dol && echo "IDENTICAL: swiss-gc.dol" || { echo "DIFFERS: swiss-gc.dol"; exit 1; }
