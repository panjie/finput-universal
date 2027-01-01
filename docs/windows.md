# Windows 构建

Windows 和 Linux 从仓库根目录使用同一份 CMake 工程。Windows 分支使用原 Finput 的 TSF 文本服务、COM 引擎、注册器及安装器。中日文模型、拼音光标编辑、原样输入标记处理、Lua、方案、词典源文件和 Qt 设置界面共用。平台各自保留 Rime 会话管理、键盘事件、跨进程通信及候选窗实现。

本版本以原 Windows 工程 `2cf0e2c` 为基础，沿用原有的注册标识、安装目录与用户配置。**安装会更新已有 Windows Finput。** 首次测试建议使用单独的 Windows 测试账户或虚拟机，先备份原安装目录下的 `profile`。

## 在 Windows 上构建（x64 + 32 位应用支持）

准备 64 位 Windows、Windows PowerShell 5.1、.NET Framework 4.8、7-Zip 和 MSYS2。使用 **MSYS2 UCRT64** 终端，先安装构建依赖（`mingw-w64-i686-gcc` 用于同时编出 32 位应用所需的 `tip32.dll`）。

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,qt6-base,lua,libzip} mingw-w64-i686-gcc
```

进入源码根目录。若使用了其他 7-Zip 安装路径，调整第一行。初次打包需要联网下载并校验 Weasel、词库和模型。路径中不要混入其他版本的 MinGW 和 Qt。

```bash
export PATH="$PATH:/c/Program Files/7-Zip"
command -v 7z
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DFINPUT_WINDOWS_QT=ON -DFINPUT_WINDOWS_TIP32=ON
cmake --build build/windows --parallel 4
ctest --test-dir build/windows --output-on-failure
cmake --build build/windows --target windows-installer
```

若不需要 32 位应用支持，可省略 `mingw-w64-i686-gcc` 并配置 `-DFINPUT_WINDOWS_TIP32=OFF`（默认 `AUTO`，检测到 `i686-w64-mingw32-g++` 即自动构建）。

输出为 `build/windows/FinputSetup.exe`。编译目录下的引擎和 DLL 还缺少打包时准备的运行库及数据，不能单独用于安装。打包脚本在 `build/windows/platforms/windows/package` 中工作，可保留其 `.cache` 目录加快后续构建。包内的 TSF DLL 文件名包含内容哈希。

安装后从输入法菜单打开设置。默认使用 Qt，Windows 配置写入和索引部署由 `Finput.Settings.exe` 处理。语音模型、已学习自造词管理和沉浸编辑继续调用原生窗口。直接运行 `Finput.Settings.exe --native` 可进入原版设置。若只需 WPF 设置，在独立构建目录中配置 `-DFINPUT_WINDOWS_QT=OFF`。此时可省略 Qt、Lua、libzip 和 pkgconf 开发包。

## Windows ARM64 / ARM64X 构建

ARM64 安装包同时包含原生 ARM64 组件（`tip64-arm64-<hash>.dll`、`FinputEngine.exe`、`FinputTheme.dll`、`register.exe`、ARM64 `rime.dll`）、模拟 x64 所需的 `tip64-x64-<hash>.dll`，以及由 `Build-Arm64X.ps1` 链接的混合包装 `tip64.dll`（需要 LLVM-MinGW 工具链的 `aarch64-w64-mingw32-g++`、`clang.exe`、`ld.lld.exe` 及双架构导入库）。

先按上节在 `build/windows-x64` 中编出 `tip64-x64.dll`（以及可选的 `tip32.dll`），再用 LLVM-MinGW 配置 ARM64 目录并指定 `-DFINPUT_WINDOWS_X64_DIR`：

```bash
cmake -S . -B build/windows-arm64 -G Ninja --toolchain platforms/windows/mingw-arm64.cmake \
  -DCMAKE_BUILD_TYPE=Release -DFINPUT_WINDOWS_QT=OFF \
  -DFINPUT_WINDOWS_X64_DIR="$PWD/build/windows-x64/platforms/windows"
cmake --build build/windows-arm64 --parallel 4
ctest --test-dir build/windows-arm64 --output-on-failure
cmake --build build/windows-arm64 --target windows-installer
```

若在原生 ARM64 Windows 的 MSYS2 CLANGARM64 环境中准备了 ARM64 Qt 6 / Lua / libzip 依赖，也可开启 `-DFINPUT_WINDOWS_QT=ON`。

## 验证范围

- `windows-components` 检查 PE 架构（x64 / ARM64 / 32 位 x86）、TSF 导出（包含 `tip32.dll` 无 `@N` 修饰校验）和模型导出，以及打包资源与共享源文件的一致性。
- `composition` 在本机运行共享输入逻辑，检查 UTF-8 与宽字符拼音映射。
- 启用 Qt 时，Windows 本机的 `windows-settings` 在临时目录构建 WPF、准备配置、应用主题变更，并在移除 MSYS2 搜索路径后渲染 Qt 界面。
- 安装后仍需在 Windows 的记事本等 64 位和 32 位应用中验证 TSF 激活、中日英切换、候选窗、选词、重新登录及卸载。构建测试不注册系统输入法。

仓库包含手动触发或推送 v 开头的标签时运行的 [Windows x64 工作流](../.github/workflows/windows.yml)（同时包含 32 位 `tip32.dll`）。推送工作流后可在 GitHub Actions 中运行，成功后安装包作为构建产物保留三天。公开分发前请核对随包运行库和模型的授权及源码提供要求。

## 在 Linux 上检查 Windows 组件

安装 MinGW-w64 和 Ninja，将 x64（以及可选的 i686）交叉编译工具放入 PATH。在仓库根目录运行以下命令。

```bash
cmake -S . -B build/win-cross -G Ninja --toolchain platforms/windows/mingw-x64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/win-cross --parallel 4
ctest --test-dir build/win-cross --output-on-failure
```

交叉编译默认只生成原生组件（若 `PATH` 中包含 `i686-w64-mingw32-g++`，会同时生成并校验 `tip32.dll`）。要同时检查 Qt 界面，准备与目标 Qt 同版本的宿主机 moc，并把 MSYS2 UCRT64 的 qt6-base、lua、libzip 开发包解压到同一目录。配置时传入 `-DFINPUT_WINDOWS_QT=ON -DFINPUT_QT_SYSROOT=/path/to/ucrt64`。交叉编译不会执行 Windows 程序，也不会生成单文件安装包。
