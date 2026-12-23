#!/usr/bin/env bash
# 交叉编译脚本（不需要 make）。在 Linux 上生成 build/FileTimeTool.exe。
set -euo pipefail
cd "$(dirname "$0")"

if ! command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then
    export PATH="$HOME/.local/opt/llvm-mingw/bin:$PATH"
fi

CC="${CC:-x86_64-w64-mingw32-gcc}"
RC="${RC:-x86_64-w64-mingw32-windres}"
CFLAGS=(-O2 -std=c11 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)
LDFLAGS=(-municode -mwindows -static-libgcc)
LIBS=(-lcomctl32 -lcomdlg32 -lshell32 -lole32 -luser32 -lgdi32 -luxtheme)

[ -f assets/app.ico ] || python3 tools/make_icon.py
mkdir -p build

"$CC" "${CFLAGS[@]}" -c src/main.c -o build/main.o
(cd src && "$RC" -I . --codepage=65001 -O coff app.rc -o ../build/app.res.o)
"$CC" build/main.o build/app.res.o -o build/FileTimeTool.exe "${LDFLAGS[@]}" "${LIBS[@]}"
echo "built build/FileTimeTool.exe"
