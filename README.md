# demo

Windows 可执行文件的 C/C++ 项目（使用 llvm-mingw 从 Linux 交叉编译）。

## 工具链

本机已安装 llvm-mingw 到 `~/.local/opt/llvm-mingw`，并加入 `~/.bashrc` 的 PATH。

```bash
export PATH="$HOME/.local/opt/llvm-mingw/bin:$PATH"
```

## 交叉编译

```bash
# C
x86_64-w64-mingw32-gcc -O2 -o app.exe src/main.c

# C++
x86_64-w64-mingw32-g++ -O2 -std=c++17 -o app.exe src/main.cpp

# 无控制台窗口的 GUI 程序
x86_64-w64-mingw32-gcc -mwindows -o app.exe src/main.c

# 嵌入资源（图标等）
x86_64-w64-mingw32-windres app.rc -O coff -o app_res.o
```

注意：默认动态链接 UCRT，依赖的 `api-ms-win-crt-*.dll` 在 Windows 10/11 自带；给老系统用可加 `-static`。
