#!/usr/bin/env bash
# Builds bin/x64/TIVTC24P6.dll on Linux: clang targeting the MSVC ABI, with the
# MSVC SDK that cargo-xwin (or xwin) unpacks. MinGW cannot be used, because the
# AviSynth C++ interface relies on the MSVC ABI.
#   ./build-linux-cross.sh     XWIN=<SDK folder> LLVM=<llvm bin folder> to override
set -euo pipefail
cd "$(dirname "$0")"
XWIN="${XWIN:-$HOME/.cache/cargo-xwin/xwin}"
if [ -z "${LLVM:-}" ]; then
  LLVM="$(dirname "$(readlink -f "$(command -v clang)")")"
fi
# TEST=1 also exports the inner filters (bin/test), see the end of plugin.cpp
OBJ=obj DLL=bin/x64/TIVTC24P6.dll EXTRA=()
[ -z "${TEST:-}" ] || OBJ=obj-test DLL=bin/test/TIVTC24P6.dll EXTRA=(/DTIVTC24P6_TEST)
mkdir -p "$OBJ" "$(dirname "$DLL")"
# No contraction into FMA: it would change the output of eedi3.
CL=("$LLVM/clang" --driver-mode=cl --target=x86_64-pc-windows-msvc /nologo /std:c++17 /O2 /MT /EHsc /w
  /DNDEBUG /DWIN32 /D_WINDOWS /DINTEL_INTRINSICS /D_CRT_SECURE_NO_WARNINGS /clang:-ffp-contract=off
  /Iinclude /Isrc/common "${EXTRA[@]}"
  /imsvc "$XWIN/crt/include" /imsvc "$XWIN/sdk/include/ucrt"
  /imsvc "$XWIN/sdk/include/um" /imsvc "$XWIN/sdk/include/shared")
compile() { # compile <source> [options]
  local src=$1; shift
  local obj="$OBJ/$(echo "${src#src/}" | tr / _).obj"
  [ "$obj" -nt "$src" ] && [ -z "$(find src include \( -name "*.h*" -o -name "*.inl" \) -newer "$obj" -print -quit)" ] && return
  case "$src" in src/eedi3/eedi3.cpp|src/eedi3/PlanarFrame.cpp|src/nnedi3/*) ;; *) set -- "$@" /DNOMINMAX ;; esac
  "${CL[@]}" "$@" /c "$src" "/Fo$obj"
}
fail=0
for f in src/*.cpp src/{common,tivtc,tdeint,nnedi3,eedi3}/*.cpp; do
  while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-3}" ]; do wait -n || fail=1; done
  case "$f" in
    *_avx.cpp) compile "$f" /clang:-mavx & ;;
    *_avx2.cpp) compile "$f" /clang:-mavx2 & ;;
    *_sse41.cpp|*ASM.cpp|src/tdeint/*|src/tivtc/*) compile "$f" /clang:-msse4.1 & ;;
    *) compile "$f" & ;;
  esac
done
while [ -n "$(jobs -rp)" ]; do wait -n || fail=1; done
wait
[ $fail = 0 ]
for f in src/nnedi3/*.asm; do
  "$LLVM/llvm-ml" -m64 /nologo /c "/Fo$OBJ/$(basename "$f" .asm).asm.obj" "$f"
done
"$LLVM/llvm-rc" /nologo "/fo$OBJ/weights.res" src/nnedi3/weights.rc
"$LLVM/lld-link" /nologo /dll "/out:$DLL" "$OBJ"/*.obj "$OBJ/weights.res" \
  "/libpath:$XWIN/crt/lib/x86_64" "/libpath:$XWIN/sdk/lib/ucrt/x86_64" "/libpath:$XWIN/sdk/lib/um/x86_64" \
  kernel32.lib user32.lib advapi32.lib /noimplib
