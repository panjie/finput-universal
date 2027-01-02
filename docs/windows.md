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

安装后从输入法菜单打开 Qt 设置。点击左下角版本号可直接检查更新。语音模型、已学习自造词和沉浸编辑也在 Qt 中操作。安装包会从内嵌负载启动 Qt 安装窗口。Windows 配置写入、索引部署、更新校验和输入法注册由后台程序处理。默认读取 GitHub Releases 的公开 Atom 订阅源，并核验发行版是否包含对应架构的 Windows 安装包。可通过 `FINPUT_UPDATE_BASE_URL` 指定带有增量更新清单的 GitLab 源。仅构建原生组件时可使用 `-DFINPUT_WINDOWS_QT=OFF`，这个配置不生成安装包。

## Windows ARM64 / ARM64X 构建

ARM64 安装包同时包含原生 ARM64 组件（`tip64-arm64-<hash>.dll`、`FinputEngine.exe`、`FinputTheme.dll`、`register.exe`、ARM64 `rime.dll`）、模拟 x64 所需的 `tip64-x64-<hash>.dll`，以及由 `Build-Arm64X.ps1` 链接的混合包装 `tip64.dll`（需要 LLVM-MinGW 工具链的 `aarch64-w64-mingw32-g++`、`clang.exe`、`ld.lld.exe` 及双架构导入库）。

先按上节在 `build/windows-x64` 中编出 `tip64-x64.dll`（以及可选的 `tip32.dll`），再用 LLVM-MinGW 配置 ARM64 目录并指定 `-DFINPUT_WINDOWS_X64_DIR`：

```bash
cmake -S . -B build/windows-arm64 -G Ninja --toolchain platforms/windows/mingw-arm64.cmake \
  -DCMAKE_BUILD_TYPE=Release -DFINPUT_WINDOWS_QT=OFF \
  -DFINPUT_WINDOWS_X64_DIR="$PWD/build/windows-x64/platforms/windows"
cmake --build build/windows-arm64 --parallel 4
ctest --test-dir build/windows-arm64 --output-on-failure
```

生成 ARM64 安装包需要 `-DFINPUT_WINDOWS_QT=ON`。原生 ARM64 Windows 可使用 MSYS2 CLANGARM64 的 Qt 6、Lua 和 libzip。使用 LLVM-MinGW 交叉构建安装包时，还需用 `-DFINPUT_QT_SYSROOT` 指定 ARM64 Qt 依赖目录，并用 `-DMOC_EXECUTABLE` 指定能在构建机上运行的同版本 Qt moc。配置后运行 `cmake --build build/windows-arm64 --target windows-installer`。

## 验证范围

- `windows-components` 检查 PE 架构（x64 / ARM64 / 32 位 x86）、TSF 导出（包含 `tip32.dll` 无 `@N` 修饰校验）和模型导出，以及打包资源与共享源文件的一致性。
- `composition` 在本机运行共享输入逻辑，检查 UTF-8 与宽字符拼音映射。
- 启用 Qt 时，Windows 本机的 `windows-settings` 在临时目录构建后台程序、准备配置、应用主题变更，并在移除 MSYS2 搜索路径后渲染 Qt 设置和沉浸编辑界面。
- 安装后仍需在 Windows 的记事本等 64 位和 32 位应用中验证 TSF 激活、中日英切换、候选窗、选词、重新登录及卸载。构建测试不注册系统输入法。

### 发布 Windows 安装包

[Windows x64 工作流](../.github/workflows/windows.yml) 在推送与仓库 `VERSION` 一致的正式标签（例如 `v0.1.1`）后构建、测试和打包。通过检查后，发布任务将 `FinputSetup-windows-x64.exe` 和 `SHA256SUMS-windows-x64.txt` 上传到同标签的 GitHub Release。已有 Release 时，原有附件和发布说明会保留。没有 Release 时，任务会创建它。重跑会跳过内容相同的附件。如果同名附件内容不同，任务会停止并保留已发布文件。手动运行工作流只生成供测试的 Actions 产物，保留三天。

安装包内含 32 位应用支持，Windows 程序的版本号来自根目录 `VERSION`。Qt 设置会识别正式 Release 中的 x64 安装包。使用过显示为 `1.6.1` 的旧 Windows 开发构建时，请手动安装一次采用项目版本号的安装包，之后即可按项目发布版本检查更新。公开分发前请核对随包运行库和模型的授权及源码提供要求。

## 在 Linux 上检查 Windows 组件

安装 MinGW-w64 和 Ninja，将 x64（以及可选的 i686）交叉编译工具放入 PATH。在仓库根目录运行以下命令。

```bash
cmake -S . -B build/win-cross -G Ninja --toolchain platforms/windows/mingw-x64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/win-cross --parallel 4
ctest --test-dir build/win-cross --output-on-failure
```

交叉编译默认只生成原生组件（若 `PATH` 中包含 `i686-w64-mingw32-g++`，会同时生成并校验 `tip32.dll`）。要同时检查 Qt 界面，准备与目标 Qt 同版本的宿主机 moc，并把 MSYS2 UCRT64 的 qt6-base、lua、libzip 开发包解压到同一目录。配置时传入 `-DFINPUT_WINDOWS_QT=ON -DFINPUT_QT_SYSROOT=/path/to/ucrt64`。交叉编译不会执行 Windows 程序，也不会生成单文件安装包。
