# Finput Universal

[开发交接文档（当前状态、复现与待办）](docs/HANDOFF.md)
[中日文输入质量回归与盲测基线](docs/quality.md)

Finput Universal 是中日英输入法。Linux 使用 Fcitx5，Windows x64 使用 TSF。两端共用拼音编辑、Lua、方案、中日文模型和 Qt 设置界面。

- [Windows 构建、打包与验证](docs/windows.md)
- [Linux 安装与桌面验证](docs/linux-desktop.md)
- [Linux 离线听写、主题特效与自动更新](docs/linux-desktop.md#离线听写主题特效与自动更新)
- [Arch Linux 本地打包与 AUR 发布（`fcitx5-finput-git`）](docs/arch-package.md)
- [Ubuntu 26.04（DEB）与 Fedora 44（RPM）安装和打包](docs/linux-packages.md)

## Linux 本地构建与试用

本机验证环境为 Arch Linux、Fcitx5 5.1.24、librime 1.18.0 和 librime-lua（Lua 5.5）。需要支持 C++20 的编译器、CMake 3.20+、pkg-config、Python 3.10+、Fcitx5 开发文件、librime 开发文件、rime_deployer 和与 librime-lua 匹配的 Lua 开发库（本机为 Lua 5.5，可通过 -DFINPUT_LUA=lua5.5 选择）。默认使用 /usr/share/rime-data 下的 Rime prelude、雾凇拼音 cn_dicts/8105 与 base，以及 /usr/share/opencc 数据。仅构建和测试无需管理员权限。

```bash
./scripts/build.sh
FINPUT_DATA="$PWD/build/data" FINPUT_PROFILE="$PWD/build/demo-profile" ./build/finput-cli
```

终端逐行输入按键。下面八行分别演示中文选词和日文转换。

```text
nihao
:1
:ja
nihongo
:space
:enter
:zh
:quit
```

- 直接输入 ASCII 字符会按顺序送入引擎。终端换行只发送本行，输入法回车用 `:enter`。
- `:zh`、`:ja`、`:en` 切换语言并清空当前组合。英文原样透传。
- `:1` 至 `:9` 模拟候选点击。直接键入数字则交给当前方案解释。
- `:next`、`:prev` 翻页，`:down` 下移，`:back` 退格，`:esc` 取消。

## Fcitx5

Omarchy 可通过[顶栏下拉菜单](docs/linux-desktop.md#omarchy-顶栏)直接选择 Finput 中文、日文、英文。安装插件后请在 Fcitx5 输入法组中同时添加 finput、finput-ja 和 finput-en。

构建脚本默认配置 /usr 前缀。插件安装目录由 CMAKE_INSTALL_LIBDIR 决定，Arch Linux 为 /usr/lib/fcitx5，Fedora 44 x86_64 为 /usr/lib64/fcitx5。注册文件在 /usr/share/fcitx5，数据在 /usr/share/finput。安装后的 finput-cli 与 finput-engine 使用同一可执行程序，插件以 --worker 参数启动后者。两端通过私有 Unix socketpair 通信。引擎不使用现有 Rime 的用户目录。

先在临时目录检查安装布局。下面的命令不会改变系统配置。

```bash
DESTDIR="$PWD/build/staged" ./scripts/install.sh
DESTDIR="$PWD/build/staged" ./scripts/uninstall.sh
```

需要系统安装时，在完成构建后运行 `sudo ./scripts/install.sh`，重新启动 Fcitx5，在配置工具中取消仅显示当前语言的限制并添加 Finput。系统卸载使用同一构建目录运行 `sudo ./scripts/uninstall.sh`，保留个人数据。安装脚本不会自动修改输入法列表。卸载脚本依赖最近一次安装生成的清单，暂存安装和卸载应使用相同的绝对路径 DESTDIR。两个脚本均可将构建目录作为第一个参数，默认使用 build。

- 可在设置中指定默认语言和按应用切换规则，详见[桌面使用说明](docs/linux-desktop.md#应用规则和候选预测)。默认在没有待上屏文字时轻按 CapsLock 切换中日文。轻按 Shift 进入英文或返回上次语言。若有待上屏的纯英文字母，轻按 Shift 会先原样上屏，再切到英文。已保存的快捷键优先。每个输入上下文独立。
- 中文空格上屏，日文空格预览、回车确认。可点击当前页候选。密码及敏感输入框按框架标记透传。
- 插件用户数据位于 `$XDG_DATA_HOME/finput/profile`，终端使用独立的 cli-profile。XDG_DATA_HOME 默认是 ~/.local/share。开发时可用 FINPUT_DATA、FINPUT_PROFILE、FINPUT_ENGINE 指定资源目录、用户目录及引擎可执行文件。一个用户目录只允许一个引擎持有写锁。

## 自动化验证

```bash
ctest --test-dir build --output-on-failure
ctest --test-dir build -R latency -V
```

- cli 测试中文数字选词、空格、分页、退格、取消、英文透传、日文预览及上屏，并检查运行时错误。
- fcitx 测试启动隔离的 Fcitx5 实例，验证注册文件、实际加载插件、上下文隔离、鼠标选词回调、失效候选、语言切换、重置、密码框透传。只加载 Finput，测试宿主会报告缺少 keyboard-us。测试直接向插件派发事件，未覆盖桌面快捷键路由、应用光标位置、Wayland/X11 显示或现有 Rime 同时启用的行为。
- latency 测试预热一次再回放 30 轮，统计通信和逐键处理 P50/P95/P99，校验每轮首选上屏。未计入界面绘制、冷启动或完整语言模型。测试数据与用户学习目录隔离。

## 资源和限制

桌面限制：GNOME Wayland 下由应用自行绘制的候选面板不支持多行候选，也不读取 Finput 设置里的主题和配色，GNOME Shell 50 可启用 Finput 扩展并以 `FINPUT_GNOME_PANEL=shell` 启动 Fcitx5，在纯 Wayland 下使用多行和主题，见 [GNOME 候选窗](docs/linux-packages.md#gnome-候选窗)。

Lua、方案、辅助词典、日文表达与第三方声明源自 Finput Windows 仓库 2cf0e2c。保留原项目 LICENSE 与 resources/ 下的来源说明。已适配 Linux 路径、可选模型加载和 Lua 5.5 循环变量。默认中文使用本机雾凇拼音和 Finput IT 词条，日文用原项目维护词表与 basic_ja.tsv 生成 946 条测试数据。当前资源用于本机验证，分发前还需核对系统词库来源和许可。

[完整资源构建与离线导入](docs/full-data.md) 覆盖原版词库、预测索引、日文整句词典及中日文模型。Linux 原生库已编译并通过小型词典和损坏文件回退测试。完整资源已通过四项加载检查和中日文整句输入测试，已完成[Windows 与 Linux 两套 Lua 的同环境对照](docs/windows-parity.md)。Windows 原生组件的验证范围见 [Windows 构建说明](docs/windows.md)。
