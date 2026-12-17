#!/usr/bin/env bash
# Regenerate the OpenGL loader in glad/ (glad.h, glad.cpp, KHR/khrplatform.h) with glad 0.1.34,
# then apply tools/glad/patches/*.patch in order. See tools/glad/README.md.
#
#   tools/glad/regenerate.sh [OUTDIR]   write into OUTDIR (default: glad/ of this checkout)
#   tools/glad/regenerate.sh --check    regenerate and compare with glad/ (exit 1 on any difference)
#
# glad/gladegl.{h,cpp} are hand-written and left alone: glad's EGL generator (--spec egl) loads
# EGL functions through a linked eglGetProcAddress; it can't load OpenGL through a libEGL opened
# at run time, which is what gladegl.cpp does.
# Needs python3 (with venv) and access to PyPI; PYTHON overrides the interpreter.
set -euo pipefail

readonly GLAD_VERSION=0.1.34
readonly GLAD_SHA256=43e7ead2a232828eaffd7ff51d33f2be9e0bc8b355eb4bce5f64b16e6e8dafde  # glad-0.1.34.tar.gz
# glad 0.1.34 has no Python 3 wheel: pip builds its sdist with this setuptools (glad also uses its
# pkg_resources at run time when present, else reads its packaged files directly)
readonly SETUPTOOLS_VERSION=80.9.0
readonly SETUPTOOLS_SHA256=062d34222ad13e0cc312a4c02d73f059e86a4acbfbdea8f8f76b28c99f306922  # py3-none-any wheel
# --reproducible: the specification and khrplatform.h packaged with glad, not the latest ones
readonly GLAD_ARGS=(--reproducible --profile="compatibility" --api="gl=2.1" --generator="c" --spec="gl"
  --extensions="GL_APPLE_vertex_array_object,GL_ARB_framebuffer_object,GL_ARB_pixel_buffer_object,GL_ARB_texture_float,GL_ARB_texture_rg,GL_ARB_vertex_array_object,GL_ARB_vertex_buffer_object,GL_EXT_framebuffer_object")
readonly FILES=(glad.h glad.cpp KHR/khrplatform.h)

usage() {
  if [[ $1 -eq 0 ]]; then echo "usage: $0 [--check | OUTDIR]"; else echo "usage: $0 [--check | OUTDIR]" >&2; fi
  exit "$1"
}

here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
check=0
status=0
out=$top/glad
[[ $# -le 1 ]] || usage 2
case "${1:-}" in
  -h|--help) usage 0 ;;
  --check) check=1 ;;
  -*) usage 2 ;;
  "") ;;
  *) out=$1 ;;
esac

tmp=$(mktemp -d "${TMPDIR:-/tmp}/glad-regen.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

"${PYTHON:-python3}" -m venv "$tmp/venv"
pip=("$tmp/venv/bin/pip" install --quiet --disable-pip-version-check --require-hashes)
echo "setuptools==$SETUPTOOLS_VERSION --hash=sha256:$SETUPTOOLS_SHA256" > "$tmp/build.txt"
echo "glad==$GLAD_VERSION --hash=sha256:$GLAD_SHA256" > "$tmp/requirements.txt"
"${pip[@]}" -r "$tmp/build.txt"
"${pip[@]}" --no-build-isolation -r "$tmp/requirements.txt"

# glad looks in the current directory for an extensions file named like the --extensions
# value (and, without --reproducible, for gl.xml and khrplatform.h): run it in an empty one
mkdir "$tmp/gen"
(cd "$tmp/gen" && "$tmp/venv/bin/python" -I -W 'ignore:pkg_resources is deprecated:UserWarning' -m glad --quiet "${GLAD_ARGS[@]}" --out-path "$tmp/gen/out")

# generate and patch in $tmp/glad; glad/ (or OUTDIR) changes only once every patch applied.
# The plug-ins' build files compile no .c files, hence glad.cpp.
mkdir -p "$tmp/glad/KHR"
cp "$tmp/gen/out/include/glad/glad.h" "$tmp/glad/glad.h"
cp "$tmp/gen/out/src/glad.c" "$tmp/glad/glad.cpp"
cp "$tmp/gen/out/include/KHR/khrplatform.h" "$tmp/glad/KHR/khrplatform.h"
for p in "$here"/patches/*.patch; do
  [[ -e $p ]] || continue
  patch --quiet --forward -p2 -d "$tmp/glad" < "$p"
done

if [[ $check == 1 ]]; then
  for f in "${FILES[@]}"; do
    if ! cmp -s "$tmp/glad/$f" "$top/glad/$f"; then
      echo "glad/$f differs from what tools/glad/regenerate.sh generates:" >&2
      diff -u "$top/glad/$f" "$tmp/glad/$f" >&2 || true
      status=1
    fi
  done
  [[ $status == 0 ]] && echo "glad/ matches its regeneration (glad $GLAD_VERSION)"
  exit "$status"
fi

mkdir -p "$out/KHR"
for f in "${FILES[@]}"; do
  cp "$tmp/glad/$f" "$out/$f"
done
