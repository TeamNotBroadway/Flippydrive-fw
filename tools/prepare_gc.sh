#!/bin/bash
# Shared by the GameCube builds and the optional release symbol analysis.
# Source this file from a driver. Only prepare_libogc2 needs tools/env.sh.

check_devkitppc() {
    local gcc=$1/devkitPPC/bin/powerpc-eabi-gcc
    if [[ ! -x $gcc ]] || ! gc_compiler=$("$gcc" --version); then
        echo "Missing devkitPPC in $1. Run python3 -I tools/setup_ppc.py." >&2
        return 1
    fi
    gc_compiler=${gc_compiler%%$'\n'*}
    if [[ $gc_compiler != *"(devkitPPC release 47.1) 15.1.0" ]]; then
        echo "Expected devkitPPC r47.1 in $1, found $gc_compiler" >&2
        return 1
    fi
    echo "$gc_compiler in $1"
}

# Archive hashes can vary between build directories. Record what this
# installation produced, then check its compiler, sources and files on reuse.
gc_library_stamp() {
    local revision=$1 file
    shift
    printf '%s\n%s\n' "$gc_compiler" "$revision"
    for file in "$@"; do
        [[ -s $file ]] || return 1
        sha256sum < "$file" || return 1
    done
}

gc_library_current() {
    local stamp=$1 state
    shift
    [[ -s $stamp ]] && state=$(gc_library_stamp "$@") && [[ $(<"$stamp") == "$state" ]]
}

# The SDK overlay starts with stock zlib. Only a completed Swiss build
# has the zlib-ng archive that reproduces backup.dol.
gc_portlibs_version="libdeflate-1.24 xxHash-0.8.3 zlib-ng-2.2.4"
gc_swiss_zlib() {
    local swiss=$1 lib=$1/dkp/portlibs/ppc/lib
    gc_library_current "$swiss/libbuild/portlibs.done" "$gc_portlibs_version" \
        "$lib"/lib{deflate,xxhash,z}.a || return 1
    echo "$lib/libz.a"
}

# Use an editable export if present. Fail on an incomplete export instead
# of silently ignoring edits and switching to the pinned Git objects.
select_upstream() {
    local name=$1 commit=$2
    upstream=
    local dir=${FD_UPSTREAM:-$root/build/source/upstream}
    if [[ ! -e $dir && -z ${FD_UPSTREAM:-} ]]; then return 0; fi
    if [[ ! -d $dir/$name ]] || ! grep -Fxq "$commit  $name" "$dir/REVISIONS"; then
        echo "Incomplete $name source in $dir. See tools/export_upstream.py." >&2
        return 1
    fi
    upstream=$(realpath -- "$dir/$name")
    echo "Building from $upstream"
}

prepare_libogc2() {
    local dir=$OGC_BUILD commit=70f80d8fe1c9106e5217247d083b6b6fabfeb76c
    local repo=https://github.com/extremscorner/libogc2.git
    check_devkitppc "$DEVKITPRO"

    if [[ ! -d $dir ]]; then
        if [[ -d build/third-party/libogc2.git ]]; then
            repo=$PWD/build/third-party/libogc2.git
        fi
        # libogc2 embeds the revision count, so keep the commit history.
        git clone -q --no-checkout "${LIBOGC2_REPO:-$repo}" "$dir"
        git -C "$dir" checkout -q --detach "$commit"
    fi
    # Never reset or delete an existing tree.
    if [[ ! -e $dir/.git || $(git -C "$dir" rev-parse HEAD) != "$commit" ]]; then
        echo "Expected libogc2 70f80d8 in $dir" >&2
        return 1
    fi
    local stamp=$dir/.flippydrive-libogc2 lib=$dir/lib/cube/libogc.a
    if gc_library_current "$stamp" "$commit" "$lib"; then return 0; fi
    make -B -C "$dir" -j"${JOBS:-16}" cube >"$dir/build.log" 2>&1 || {
        echo "Could not build libogc2. See $dir/build.log" >&2
        return 1
    }
    gc_library_stamp "$commit" "$lib" > "$stamp"
}

# SHA-256 of the four embedded images and five standalone entries from the
# 1.4.6 package checked by tools/check_all.sh. No reference files are read.
declare -Ar gc_sha256=(
    [apploader.img]=f9c16679e7e2d65b7d88409624db8e9fff7960578577aec5ceb5b5dbad319f6b
    [payload.dol]=b855c27e891209c93c82d1f9794062dffe5d52ee6ec4b78da17ffe71413d76a4
    [main.dol]=1b787f13a7dd552b3c223517b9d29aa3f9e09c206a94bb30f4f7450b08dc4c49
    [disc.iso]=1996f511a9773ae3500a547a5049d1e2fc429e740e1e29276e0756c7e92af267
    [stub.bin]=e966e0abc6ddad4670bbcec5377b8ee4028887f94805a0ba0395df952b6a16e2
    [remote.dol]=4d40eb8e48cecdda8b777533fa23e2f660012402842c28f4ce6155153674d97f
    [backup.dol]=5c7466427960884e9ec820fafa837e77530c7e5fda86f0687d8391e886cb8c00
    [cubeboot.dol]=27cc2e75596232120bd981f7306a5338c076caef312f8275d54aa6cf67c1c913
    [swiss-gc.dol]=75677ed738e938f21f841a368c77e977da68b767faf60e9bf590c3664f46c86c
)

# check_gc_image NAME FILE [--no-verify]
# Always require a real output and show its digest, including for edited builds.
check_gc_image() {
    local name=$1 path=$2 expected=${gc_sha256[$1]} actual
    if [[ ! -f $path || ! -s $path ]]; then
        echo "Missing or empty GameCube output $path" >&2
        return 1
    fi
    actual=$(sha256sum < "$path")
    actual=${actual%% *}
    printf '%s  %s\n' "$actual" "$name"
    if [[ ${3:-} != --no-verify && $actual != "$expected" ]]; then
        echo "SHA-256 mismatch for $path. Expected $expected for FlippyDrive 1.4.6." >&2
        echo "Use --no-verify for a modified build." >&2
        return 1
    fi
}
