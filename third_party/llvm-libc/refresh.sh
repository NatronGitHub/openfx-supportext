#!/bin/sh
# The vendored subset of LLVM libc (doc/gpu-layer.md, Section 6.5): the files that gpu/cuda/ofxsGPULibm.cpp includes,
# copied unchanged from libc/ of llvm-project at the commit PIN, with libc's LICENSE.TXT; FILES.txt lists them.
#
#   third_party/llvm-libc/refresh.sh <llvm-project checkout>          copy the closure from the checkout (at PIN)
#   third_party/llvm-libc/refresh.sh --check [<llvm-project checkout>]
#                                   check that the closure, computed from the vendored files, is exactly FILES.txt
#                                   and that every file of FILES.txt is here; with a checkout at PIN, also that each
#                                   is identical to libc's
#
# To move to another commit, change PIN and run the first form. The closure is what clang's preprocessor reads for
# nvptx64-nvidia-cuda with the options of supportext_gpu_kernels() (cmake/SupportExt.cmake, _supportext_cuda_ptx()),
# for the default architecture, sm_50 (the vendored headers test no architecture):
# any clang (CLANG, default clang++) that knows that target computes it, Apple's included, since it only
# preprocesses. Run it from anywhere; it writes only in this directory.
set -eu

PIN=030dab6fb7fee30e87fab64d9ba34ddbc280e89a

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
clang=${CLANG:-clang++}

usage() {
    echo "usage: $0 <llvm-project checkout> | --check [<llvm-project checkout>]" >&2
    exit 2
}

# closure <libc include dir>: the files under it that the wrapper includes, relative to it, sorted (besides them, it
# reads only clang's own freestanding headers, of its resource directory, and gpu/cuda/)
closure() {
    res=$("$clang" -print-resource-dir)
    "$clang" --target=nvptx64-nvidia-cuda -march=sm_50 -O3 -std=c++17 -DNDEBUG -DLIBC_FULL_BUILD -ffreestanding \
        -nostdlibinc -I "$root/gpu/cuda" -I "$1" -M "$root/gpu/cuda/ofxsGPULibm.cpp" |
        tr ' \\' '\n\n' | grep -v '^$' | grep -v ':$' |
        while read -r f; do
            case "$f" in
            "$1"/*) echo "${f#"$1"/}" ;;
            "$root"/gpu/cuda/* | "$res"/include/*) ;;
            *) echo "refresh.sh: the wrapper reads $f, outside the vendored files" >&2; echo "!outside" ;;
            esac
        done | sed -e ':a' -e 's|[^/][^/]*/\.\./||' -e 'ta' | LC_ALL=C sort -u
}

# pinned <checkout>: fails unless the checkout is at PIN
pinned() {
    head=$(git -C "$1" rev-parse HEAD)
    if [ "$head" != "$PIN" ]; then
        echo "refresh.sh: $1 is at $head, not at PIN $PIN" >&2
        exit 1
    fi
}

check=0
if [ "${1:-}" = "--check" ]; then
    check=1
    shift
fi
[ $# -le 1 ] || usage
[ $check -eq 1 ] || [ $# -eq 1 ] || usage
src=""
if [ $# -eq 1 ]; then
    src=$(cd "$1" && pwd)
    pinned "$src"
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

if [ $check -eq 0 ]; then
    closure "$src/libc" > "$tmp/files"
    if grep -q '^!outside$' "$tmp/files"; then
        exit 1
    fi
    # remove the files of the old list, then copy the new closure
    if [ -f "$here/FILES.txt" ]; then
        while read -r f; do
            rm -f "$here/$f"
        done < "$here/FILES.txt"
    fi
    find "$here" -type d -empty -delete
    while read -r f; do
        mkdir -p "$(dirname "$here/$f")"
        cp "$src/libc/$f" "$here/$f"
    done < "$tmp/files"
    cp "$src/libc/LICENSE.TXT" "$here/LICENSE.TXT"
    cp "$tmp/files" "$here/FILES.txt"
    echo "refresh.sh: $(wc -l < "$here/FILES.txt" | tr -d ' ') files from llvm-project $PIN"
    exit 0
fi

status=0
closure "$here" > "$tmp/files"
if ! cmp -s "$tmp/files" "$here/FILES.txt"; then
    echo "refresh.sh: the closure differs from FILES.txt (< closure, > FILES.txt):" >&2
    diff "$tmp/files" "$here/FILES.txt" >&2 || true
    status=1
fi
while read -r f; do
    if [ ! -f "$here/$f" ]; then
        echo "refresh.sh: $f of FILES.txt is missing" >&2
        status=1
    elif [ -n "$src" ] && ! cmp -s "$here/$f" "$src/libc/$f"; then
        echo "refresh.sh: $f differs from llvm-project's" >&2
        status=1
    fi
done < "$here/FILES.txt"
(cd "$here" && find . -type f ! -path ./FILES.txt ! -path ./LICENSE.TXT ! -path ./NOTICE ! -path ./refresh.sh |
    sed 's|^\./||' | LC_ALL=C sort) > "$tmp/present"
LC_ALL=C comm -23 "$tmp/present" "$here/FILES.txt" > "$tmp/extra"
if [ -s "$tmp/extra" ]; then
    echo "refresh.sh: files here that FILES.txt doesn't list:" >&2
    cat "$tmp/extra" >&2
    status=1
fi
if [ -n "$src" ] && ! cmp -s "$here/LICENSE.TXT" "$src/libc/LICENSE.TXT"; then
    echo "refresh.sh: LICENSE.TXT differs from llvm-project's" >&2
    status=1
fi
if [ $status -eq 0 ]; then
    echo "refresh.sh: $(wc -l < "$here/FILES.txt" | tr -d ' ') files, the complete closure${src:+, identical to llvm-project $PIN}"
fi
exit $status
