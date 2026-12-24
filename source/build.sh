#!/bin/sh
# Builds Def Jam Access with llvm-mingw (https://github.com/mstorsjo/llvm-mingw) and MinHook
# (https://github.com/TsudaKageyu/minhook):  TC=/path/to/llvm-mingw/bin MINHOOK=/path/to/minhook ./build.sh
set -e
cd "$(dirname "$0")"
CC=${TC:?set TC to llvm-mingw\'s bin folder}/x86_64-w64-mingw32-clang
MH=${MINHOOK:?set MINHOOK to the MinHook source folder}
mkdir -p out
# the loader the game loads as xinput1_4.dll
$CC -O2 -Wall -shared -o out/xinput1_4.dll proxy.c exports.def -static -s -Wl,--enable-stdcall-fixup
# the mod itself, access\core.dll, reloaded while the game runs
$CC -O2 -Wall -Wno-unused-function -shared -o out/core.dll -DACCESS_CORE \
  access.c $MH/src/hook.c $MH/src/buffer.c $MH/src/trampoline.c $MH/src/hde/hde64.c \
  -I$MH/include -static -s -lwinmm -lgdi32 -lwininet -lbcrypt
