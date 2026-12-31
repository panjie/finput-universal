# Finput Universal 跨平台实施方案

以 Linux 为首发平台，先在 Arch Linux、Omarchy、Hyprland 上验证。保留 Windows 版的输入算法、Lua 扩展、用户学习与语言模型。原仓库独立维护。本文件记录目标和验收条件，当前实现范围及运行方法见 [README](../README.md)。

## 技术路线

使用 C++20、CMake、librime、librime-lua 和 LevelDB。Python 负责资源准备与测试，优先复用原 C# 词典构建工具。Qt 6 Widgets 设置程序独立运行。核心以 UTF-8 表示文本，光标位置在平台边界转换。C++ 公共层管理按键、会话、候选、配置、词典、模型和学习，原生前端负责焦点、快捷键、预编辑显示、候选交互和上屏。

| 平台 | 前端 | 计划 |
| --- | --- | --- |
| Linux | Fcitx5 | 首发，使用框架候选窗 |
| macOS | InputMethodKit | 第二个桌面平台 |
| Windows | TSF | 保留现有 TIP，逐步接入共享核心 |
| Linux | IBus | 后续兼容 GNOME 等环境 |
| Android | JNI、软键盘 | 评估移动模型、内存与功耗 |
| iOS | Keyboard Extension | 评估扩展限制与数据共享 |

Linux 数据路径为应用 → Fcitx5 → 独立 Finput 插件 → Unix 域套接字 → finput-engine → librime、Lua、词库与模型。独立进程隔离 librime 全局状态，允许现有 fcitx5-rime 继续工作。优先使用私有 socketpair，避免公开监听和残留套接字。若将来能证明进程内隔离安全，再对比两种方式的性能。

## 工程与目录

- core/ 放平台无关引擎、会话、配置、模型和协议。
- platforms/linux/ 放 Fcitx5 与引擎通信，其他平台按需添加。
- resources/ 放 schemas、Lua、词库和许可声明，模型与主题按需部署。
- tools/、scripts/、tests/ 分别放资源工具、构建安装入口和自动化测试。
- 后续增加 settings/、packaging/、third_party/。按 XDG 规范分离配置、持久数据、缓存与运行状态。默认目录为 ~/.config/finput、~/.local/share/finput、~/.cache/finput 和 $XDG_RUNTIME_DIR/finput，按实际需要创建。

## 分步交付

### 1. 跨平台工程

建立 CMake 工程、资源部署、测试、日志和第三方来源记录。隔离生成 Rime 索引，避免写入当前用户的 Rime 目录。允许本机雾凇拼音和精简日文词条用于早期验证，明确区分完整词库和测试数据。以 CMake 配置、构建和 CTest 测试成功为验收条件。

### 2. v0.1.0 引擎与终端

参考原 native/engine.hpp、engine.cpp、common.hpp 和 state_wire.hpp，移除 COM、Windows 消息循环、DLL 路径和宽字符依赖。通过统一接口初始化、创建销毁会话、处理按键、选择候选、切换语言和重置。用 finput-cli 验证拼音、罗马字、假名、日文汉字、候选分页、数字选择、空格、回车、退格、Esc、中日英切换和多会话隔离。

### 3. v0.2.0 Fcitx5 插件

提供独立输入法注册、引擎按需启动及异常恢复。支持按键透传、预编辑光标、候选显示、鼠标选择、焦点切换和上屏。优先使用 Fcitx5 原生候选窗。测试 Chromium、Firefox、VS Code、Neovim、Ghostty 或 Alacritty、Qt、GTK、Electron 及 XWayland 应用，验证密码框、候选位置、应用切换和已有 Rime 共存。桌面实测通过后发布首个试用版。

### 4. v0.3.0 完整词库

迁移万象字词、IT/AI、预测索引、简繁、简拼、全拼与纠错资源。日文覆盖 Mozc、KANJIDIC2、现代词、IT、固定表达、符号和读音变体。补齐英文、Emoji、数字、符号和自定义词。优先验证 BuildChineseDictionary、BuildJapaneseDictionary、BuildJapaneseModel 和 BuildPinyinIndex 在 .NET 下运行。统一下载、版本锁定、校验、缓存、授权记录与生成入口。在相同资源和配置下对比 Windows 候选。

### 5. v0.4.0 语言模型

移植 zh_lm.hpp、ja_lm.hpp、ja_lm.cpp 和 shuntelligence。以 mmap、munmap、close 和 Lua C API 替代 Windows 内存映射与动态符号查找。共享库 libfinput-model.so 导出 luaopen_finput_zh_lm 和 luaopen_finput_ja_lm，通过 FINPUT_ZH_LM_HOST 和 FINPUT_JA_LM_HOST 指定。验证 Lua 5.4/5.5 ABI，保留 AVX2/FMA/SSE、前缀缓存和异步预热，后续支持 ARM64。验证长句重排、整句转换、原质量测试和无模型回退。

### 6. v0.5.0 输入体验

- P0 覆盖全拼、罗马字、中日英切换、简繁、翻页、学习、自定义词、中英文与日英文混输、vv 行内非转换、数字标点。
- P1 增加 Caps Lock 和 Shift 手势、全角、光标编辑、日文分段及假名切换、上下文、按应用学习、删除错误记录、Emoji 和 Lua 扩展。实测 Wayland 快捷键冲突。
- P2 后续评估主题、自绘候选窗、语音、沉浸式编辑、主动补全与自动更新。

### 7. v0.6.0 设置

使用独立 Qt 6 Widgets 程序，尽量兼容 finput_settings.json 与 appearance.ini。覆盖常规、中文、日本語、候选转换、快捷键、外观、用户词库、学习、模型、语音、扩展和关于。验证旧配置及学习数据导入。

### 8. v0.7.0 性能与质量回归

复用 tests/engine 中 chinese-quality-curated、chinese-quality-families、中日文 blind-4d、ranking-cases、memory.lua 与 chinese-decisions.lua。按阶段测量，分别统计冷启动、预热后延迟、通信、界面提交和内存。先优化通信、复制、词典和候选生成，再依据数据处理 Lua 与模型热点。监控首选准确率及上屏一致性。

| 指标 | 待验证目标 |
| --- | --- |
| 普通按键 P50 / P95 / P99 | < 1 / 3 / 8 ms |
| 长句按键 P95 | < 10 ms |
| 通信往返 P95 | < 0.5 ms |
| 选中候选 | < 2 ms |
| 中日文热切换 | < 20 ms |
| 空闲 CPU | 接近 0% |

### 9. v0.8.0 至 v1.0.0 发布

先提供本地安装和卸载脚本，再制作 Arch PKGBUILD，随后评估 AUR、DEB、RPM。初期合并为 fcitx5-finput，之后按需拆分核心、插件、设置、模型和语音包。验证升级保留用户数据、可回滚和卸载，完成 Linux 稳定版后推进 v1.1.0 macOS 适配。
