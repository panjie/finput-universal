# Finput Universal 交接文档

更新于 2027-01-02，上海时区。面向下一位接手开发的 AI。用户使用中文交流。

## 最新进展（2026-01-02 Fedora GNOME 验收）

[Fedora 验收记录](linux-packages.md#验收记录2026-01-02)：独立 GNOME 会话 7 组、真实浏览器 6 组和 CTest 29/29 均通过，测试新增日文转换与英文直通。Linux 工作流的 Arch 任务此前因容器缺少 `gcc-libs` 一直失败，已补上依赖。登录会话的人工输入、物理多屏和物理麦克风仍待验证，详见记录末尾。 `v0.1.0` 已发布为公开 Release（<https://github.com/panjie/finput-universal/releases/tag/v0.1.0>），附件为 DEB、RPM、Arch 包、通用 tar.gz 与合并的 SHA256SUMS，不含 Windows 安装包；Windows 工作流首次在 Actions 上运行，在编译 `tip32_lua_core.o` 时失败。

## 历史进展（2027-01-01 Linux 听写、特效和更新）

[使用与回滚](linux-desktop.md#离线听写主题特效与自动更新)。完整资源 21/21、精简资源 17/17。隔离 Sway 下用录音样本和独立安装的 SenseVoice-Small、Qwen3-ASR-0.6B 验证两组默认快捷键，物理麦克风待验。更新器通过本地标签仓库、替身服务和真实目录交换测试，尚未通过线上新版标签升级。

## P2 桌面兼容性与可靠性（2027-01-01）

完整资源 19/19、精简资源 15/15、更新包 12/12。暂存目录 `build/desktop/candidate-update.04CJ9HdL`，未安装。修复候选窗跨屏重定位、双屏沉浸窗口开错屏、插件退出期间编辑器仍在运行时注册定时器导致的崩溃。更新脚本增加并发锁、备份校验及新增文件回退。已加 Linux 和 Windows 标签构建检查，远端未运行。

[隔离桌面回归](linux-desktop.md#隔离桌面回归2027-01-01) 八组通过，包括双屏候选窗、XWayland 30/30、Qt 6/6、Chromium、Electron 39、Chrome、foot/Neovim、Code OSS 1.138.0（临时 Electron 42）及单屏和双屏沉浸写作。跨平台 Lua 学习记录模拟 90 天对照通过。后续仍需物理多屏、微软发行版 VS Code 和 Windows 原生验收。未触碰盲测集。

## 历史进展（2026-12-31 Windows x64/32位/ARM64 接入与 Linux 端验证）

已接入 Windows TSF、COM 引擎、注册器、单文件安装器与共享 Qt 6 设置界面（详见[Windows 构建说明](windows.md)），并补齐 32 位 `tip32.dll` 构建/校验、ARM64/ARM64X 构建与打包脚本、`finput-settings.exe` 资源图标，以及 `qt-ui` 在安装/升级/迁移/卸载时的进程检测与旧文件清理。已在 Linux 上完成 x64 + Qt + 32 位 `tip32.dll` 交叉编译、`windows-components` PE 与导出校验，以及 x64/ARM64 两套 C# 程序编译检查。尚未在真实 Windows 机器或 GitHub Actions 上执行实际打包、安装与桌面实机输入验收。

## 历史进展（2026-12-31 Linux 本地交付）

已提交快捷键、设置窗口及主题修改。中日文学习按 Windows 文件名与 Linux 旧标识兼容，合并时分别计算时间衰减，总分上限为 6。Lua 应用规则可使用程序名、路径、.desktop 或 .exe。插件和工作进程请求同步改为 344 字节，必须一起更新。完整资源 16/16，精简资源 12/12，更新包 9/9。暂存目录 `build/desktop/candidate-update.hMwoIuGH`，未部署。

[Arch 本地包](arch-package.md) 已从 `85a09c2` 构建，包版本 0.1.0-9，旧包 0.1.0-5 来自 `1ad67d7`。两包在临时根目录中双向切换均保留中日文选词，卸载后临时用户数据逐文件一致。原 Windows 项目和系统桌面安装未修改。现有真实桌面验证记录来自以前版本。

完整资源构建空闲时运行三轮 latency，通信 P95 为 0.004–0.006 毫秒，中文 shurufa 为 1.77–1.83 毫秒，日文 nihongo 为 5.00–5.15 毫秒。日文高于计划中的 3 毫秒目标。该测试只计入预热后的请求往返，未测应用绘制。后续优先定位日文逐键耗时并进行新包真实桌面验收。盲测集仍保留。

## 历史进展（2026-12-31 Windows 算法一致性审计）

已恢复原版中文纠错优先级，详见[平台一致性审计](windows-parity.md)。

## 历史进展（2026-12-31 评测集拆分）

原语料改用 `quality-development` 回放。新验证集和盲测集各 128 条，详见[评测流程与首次验证](quality.md)。新验证集中文漏键和换位合计首选仅 3/36，建议在开发集中扩充长句错拼并改进纠错召回。真实引擎尚未跑新盲测集，定版前请保留。桌面部署状态未变。

## 历史进展（2026-12-31 中日文输入质量，已暂存未部署）

中文整句备选、混拼、拼音纠错和日文标点内转换已更新。日文评测修正了重复标点，见[同口径对照](quality.md)。完整资源 CTest 15/15，精简资源 11/11，更新包测试 8/8。暂存目录 `build/desktop/candidate-update.ptzywte5`。当前桌面仍使用上一版。部署后如需回退，请使用该次安装新生成的备份，旧备份不包含本轮新增的五个 Lua 脚本。

## 历史进展（2026-12-31 审查修复已部署）

独立本地 Git 仓库已建立，分支 `main`，基线标签 `linux-desktop-baseline` 指向 `ceedc77`。无远端。已运行 `scripts/update-candidates.sh --install`，部署测试 6/6，7 个文件与暂存包逐字节一致，四项模型均为 1。回退命令如下。

```bash
./scripts/update-candidates.sh --rollback ~/.local/state/finput/backups/candidates-5AKhjyqk
```

在真实桌面上用临时配置、草稿目录和隔离词库验证，已移除临时服务覆盖，原服务处于 active，个人 Finput 配置校验和不变。新建 Qt 输入框确认使用 finput 中文。详见[桌面验证记录](linux-desktop.md#部署后实测记录)。

## 历史进展（2026-12-31 审查修复，部署前）

源码已加入沉浸写作的原上下文确认与草稿保护、组合结束后重建方案、跨重启缓存清理和中断回滚、自造词异步管理及分页。用法见[桌面说明](linux-desktop.md#沉浸写作和词库管理)。更新脚本会同步安装新版 `finput_words.lua`。完整资源 CTest 15/15，精简资源 `build/review-min` 11/11，`scripts/update-candidates.sh --stage` 6/6。暂存目录 `build/desktop/candidate-update.0jhdtNef`。仅运行隔离测试，当前桌面服务和个人词库未改动。沉浸提交确认覆盖 Fcitx5 分发，仍需在实际桌面验证应用接收与焦点恢复。修改前代码备份为 `build/snapshots/pre-review-fixes-1798702885.tar.gz`。

## 历史进展（2026-12-31 原生候选窗边缘残影）

用户照片中，终端外侧保留两行候选。已在 nativepopup.cpp 按 Fcitx5 ClassicUI 的关闭顺序先提交空缓冲，再释放 popup 角色和表面。已部署，备份在 ~/.local/state/finput/backups/candidates-O9GNZOxI。部署测试 4/4。运行 `python tests/popup_edge.py` 测量 foot 下边缘，Esc 和空格后均为 0/17628 个残留像素。旧版能重现跨边缘布局但截图未捕捉到延迟，截图可能触发刷新，仍需以物理屏幕观察为准。

## 历史进展（2026-12-31 08:52 桌面 P0）

本轮按用户确认的优先级完成应用默认语言、上下文预测、按应用学习、特殊按键、错误学习删除和桌面兼容性复测。用法见[桌面说明](linux-desktop.md#应用规则和候选预测)。当前用户的 foot → en 已实测生效，手动切回中文后 Neovim 正常上屏。保持原有快捷键、语言组与用户设置。未引入新的 Lua 文件。

- Fcitx5 焦点事件应用规则。worker 请求包已更新至 324 字节，需同步部署插件和 CLI。隔离词库中验证了应用哈希写入、选区前文排序和 Ctrl+D 对中日文学习记录的跨重启删除。CLI 可用 :forget 复测。
- 特殊键通过隔离 Fcitx5 事件测试，未改用户配置进行物理按键测试。完整 CTest 13/13，Wayland 6/6，XWayland 约 10 毫秒键距 20/20。Chromium、Chrome、Electron 39 和 foot 中的 Neovim 通过，Qt 两行候选窗翻页位置稳定，Esc 后消失。仍需验证多屏混合缩放和更多宿主，Electron 测试使用临时文本框。
- 用户安装已更新，omarchy-fcitx5.service active，四项模型均为 1。回到本轮之前可运行 `scripts/update-candidates.sh --rollback ~/.local/state/finput/backups/candidates-LfiRhEee`。candidates-VRW47qKq 是中途版本。源码快照为 `build/snapshots/handoff-20261231-p0.tar.gz`。

## 历史进展（2026-12-31 08:25 日文重排、XWayland 与 worker）

已更新用户安装中的 `share/finput/lua/finput_ja_lm.lua`，旧文件在 `~/.local/state/finput/backups/ja-filter-vdNxkX0R/`。服务 active，四项模型正常，当前 finput。仅此 Lua 文件需要更新，候选窗更新脚本不包含 Lua。源码快照为 `build/snapshots/handoff-20261231-ja-recall.tar.gz`。

- [输入质量](quality.md) 原来丢失的 20 条日文整句全部恢复，前 30 命中 954 → 974，首选仍为 879。中文成绩不变。新增 20 条回归、3 组过滤约束及 worker 故障、超时和冷启动长句测试。完整资源 CTest 13/13 通过。
- [桌面复测](linux-desktop.md#快速输入复测) 当前 Default 组仅 finput、finput-ja、finput-en。Wayland 6/6 通过，XWayland 约 10 ms 键距 20/20 通过。之前漏首字未复现，尚不能认定已修复。
- 后续可在独立日文语料评估新增次选的噪声，继续测试 XWayland 切换确认前的首键、Chrome 和编辑器，并补齐完整用户安装与回滚脚本。

## 上次进展（2026-12-31 08:15 Wayland 光标定位）

修复 foot 候选窗固定在屏幕底部的问题，已部署。上版备份 `~/.local/state/finput/backups/candidates-zq9da9UC`。原生 wayland_v2 走 `platforms/linux/fcitx5/nativepopup.cpp`，Qt 子进程经 memfd 传像素，Fcitx5 持有输入弹窗，Hyprland 负责跟随光标。仅在匹配 5.1.24 版本时启用，否则该路径回退到 ClassicUI。实测 foot 两个插入点均跟随，截图见 `build/desktop/foot-pos{0,1}.png`。Qt Wayland 另测正常，11/11 CTest 通过。快照 `build/snapshots/handoff-20261231-native-popup.tar.gz`。

## 上次进展（2026-12-31 独立候选窗）

**已于 08:10 部署到实际用户系统。** 通过 `./scripts/update-candidates.sh` 安装到 `~/.local/opt/finput`，旧版备份 `~/.local/state/finput/backups/candidates-OdKxv4Gv`。服务 active，恢复 finput 中文。已在 Hyprland 1.6 倍缩放、Qt Wayland 测试框实测输入 shi，确认真实候选层两行各 7 个，Esc 隐藏。截图 `build/desktop/live-2x7.png`。详见[候选窗说明](linux-desktop.md#finput-独立候选窗)。已通过 11/11 CTest 及 `--stage` 暂存检查。源码快照为 `build/snapshots/handoff-20261231-candidates.tar.gz`。

引擎单页上限现为 27，设置预览和独立 Qt 候选窗共享 `settings/CandidateCard.cpp`，已接入字体、字号、横竖排、行列数及内置配色。见 `platforms/linux/{CandidateWindow.hpp,candidate.cpp,popup.hpp,fcitx5/popupclient.hpp}`。下文旧版部署记录仅供对照。

## 上次进展（2026-12-31 07:37）

已按第 7 节优先级 1 迁移输入质量回归，见[复现方法和逐项基线](quality.md)。本轮只改测试、构建注册和文档，未安装或改动运行中的输入法。下文 6/6 是上轮记录，当前完整资源构建 **9/9 CTest 通过**，新增 ranking、learning、segmentation。已另跑中日文各 1,000 条盲测，后续可用 `cmake --build build/desktop --target quality-blind` 重跑。新快照为 `build/snapshots/handoff-20261231-0737.tar.gz`。

下一步优先排查日文开启重排后 20 条整句掉出前 30 的问题（净减少 13 条）。本轮未迁移中文模板生成器，也未进行 XWayland 桌面测试。

## 1. 先读这一页

**当前交付物是已安装并运行的 Linux 输入法原型，含完整词库、四项语言模型、加固后的 Omarchy 顶栏切换菜单，以及提前实现并复刻 Windows 版的原生 Qt 6 设置窗口。**

本轮已收尾前次交接的语言切换问题，并应用户要求提前实现了完整复刻 Windows 版 UI 的 `finput-settings`（8 个分类页、6 套内置主题 × 深浅双色、中日双语界面、候选窗与信纸实时预览），同时打通了 `finput_settings.json` 的**运行期选项热重载**和**方案级配置自动增量编译**（每页候选数、自定义翻页键、中文模糊拼音、中日文自定义词均可免重启 Fcitx5 实时生效）。

| 事项 | 交接时的事实 |
| --- | --- |
| 新项目 | `/home/panjie/dev/finput-universal`，后文命令默认从这里执行 |
| Windows 原项目 | `/home/panjie/dev/finput`，参考提交 `2cf0e2c`。独立维护，本轮仅只读参考其 `settings/`，未修改 |
| 版本控制 | 当前仓库使用本地 `main` 分支，无远端。源码快照保存在 `build/snapshots/`（接手前快照 `handoff-20261230-2207.tar.gz` 与本轮交接快照），避免清理或覆盖。不要把原仓库当作新项目提交目标 |
| 用户偏好 | 尽快跨平台，Linux 优先，保持中日文输入体验与低延迟；设置窗口要求完全复刻 Windows 版 UI。技术栈采用 C++20、librime、Lua、CMake、Qt 6 Widgets 与原生前端 |
| 目标平台 | Arch Linux x86_64（Omarchy、Hyprland）与 Fedora 44 GNOME，均使用 Fcitx5。其余平台尚未实施 |
| 版本号 | CMake 工程与 `finput-settings` 为 0.1.0，顶栏插件 1.0.0。`v0.1.0` 标签对应提交 `a558e5e`，已发布公开 Release |
| 运行状态 | `omarchy-fcitx5.service` 为 `active`，Default 组为 `keyboard-us`、`mozc`、`pinyin`、`finput`、`finput-ja`、`finput-en`，四项模型 `zh=1 zh_rerank=1 ja_lattice=1 ja_s9=1`。用户已创建 `~/.config/finput/finput_settings.json` |

**保留 `build/`。** 除编译产物之外，里面还有已校验的下载缓存、生成好的完整数据、本地 .NET SDK、源码快照和备份路径记录。新建测试构建目录即可。此次交接未修改系统级文件。

## 2. 五分钟接手检查

以下命令只检查或使用隔离测试数据，先确认目录与环境，再决定是否需要重建。

```bash
cd ~/dev/finput-universal
systemctl --user is-active omarchy-fcitx5.service
busctl --user call org.fcitx.Fcitx5 /controller org.fcitx.Fcitx.Controller1 InputMethodGroupInfo s Default
fcitx5-remote -n
finput-cli --models
finput-settings --version
python tools/full.py --check
ctest --test-dir build/desktop --output-on-failure
omarchy plugin validate ~/.config/omarchy/plugins/panjie.finput
diff -qr platforms/linux/omarchy/panjie.finput ~/.config/omarchy/plugins/panjie.finput
cmp build/desktop/libfinput.so ~/.local/opt/finput/lib/fcitx5/libfinput.so
cmp build/desktop/finput-settings ~/.local/opt/finput/bin/finput-settings
```

- 交接时 `finput-cli --models` 输出 `zh=1 zh_rerank=1 ja_lattice=1 ja_s9=1`，`finput-settings --version` 输出 `finput-settings 0.1.0`。
- 注意：`build/desktop/finput-cli` 与 `~/.local/opt/finput/bin/finput-cli` 逐字节略有差异属于正常现象，因为 `cmake --install` 会将安装版 RPATH 改写为 `$ORIGIN/../lib/finput`。
- 九个资源文件 SHA-256 全部通过；两处插件目录、`libfinput.so`、`finput-settings` 均一致；**6/6 CTest 全部通过**（`fcitx`、`cli`、`latency`、`models`、`resources`、`settings`）。
- 隔离测试已安装 CLI 时同时隔离 `FINPUT_PROFILE` 与 `FINPUT_CONFIG`，避免读写用户学习记录或个人配置：

```bash
tmp=$(mktemp -d)
printf 'jintiantianqihenhao\n:space\n:ja\nkyouhatenkigaii\n:space\n:enter\n' |
  FINPUT_PROFILE="$tmp/profile" FINPUT_CONFIG="$tmp/settings.json" finput-cli
rm -rf "$tmp"
```

- 实机 Wayland 桌面集成测试可用 [tests/desktop_integration.py](../tests/desktop_integration.py)（需在无干扰的 Wayland 桌面运行，内置 Hyprland 焦点保护，失焦立即中止；不要再运行 `build/desktop/` 下旧临时脚本）。

## 3. 代码导航与运行路径

按键从应用经 Fcitx5 进入 `libfinput.so`，插件通过私有 Unix socketpair 调用独立 `finput-engine --worker`。工作进程运行 Rime、Lua、模型及用户学习，并返回 UTF-8 预编辑、光标、候选与上屏结果。独立进程隔离 librime 全局状态，避免和 `fcitx5-rime` 共用引擎或用户目录。

设置路径：`finput-settings` 原子写入 `~/.config/finput/finput_settings.json`；`core/engine.cpp` 与 `platforms/linux/fcitx5/addon.cpp` 按 250 ms 节流检测文件 `stat` 变化并热加载。运行期选项通过 `api->set_option()` 即时应用；方案级配置（每页候选数、翻页键、中文模糊拼音、自定义词）则在 `profile/.finput-stage` 中增量编译 `finput_zh.schema.yaml` / `finput_ja.schema.yaml`（仅中文模糊音开启时增量重建约 35 KB 的 `finput_zh.prism.bin`，绝不触碰 32 MB 的 `finput_ja.prism.bin`），原子替换至 `profile/build/` 后就地重载 Rime（不重加载神经网络模型）。

| 文件或目录 | 职责与注意点 |
| --- | --- |
| [core/settings.hpp](../core/settings.hpp)、[settings.cpp](../core/settings.cpp) | 全量 Windows 兼容 `Settings` 结构、无外部依赖 JSON 原子读写、旧键迁移（如 `Blue->Indigo`、`ChineseRerank`）、`buildOptionsYaml()`、`rimePageKey()`、自定义词解析与 `schemaSettingsSignature()`。编为静态库 `finput-config` 供 core/addon/settings 共享，无 Qt 依赖 |
| [core/engine.hpp](../core/engine.hpp)、[engine.cpp](../core/engine.cpp) | Request、Result、Language、会话表、Rime API、配置热加载（`applySettings`）与增量方案编译（`syncSchemaBuild`、`initRime`）。配置文件不存在时保持 `finput_options.yaml` 默认值，删除配置时清理 `profile/build/` 回退默认 |
| [settings/Theme.hpp](../settings/Theme.hpp)、[Theme.cpp](../settings/Theme.cpp) | 精确移植 Windows 版 6 套主题 × 深浅双色全部 17 项色值、系统深浅色检测、整点随机色、动态 QSS 与完整简体中文 / 日本語双语词表 |
| [settings/Widgets.hpp](../settings/Widgets.hpp)、[Widgets.cpp](../settings/Widgets.cpp) | 自定义 `BrandLogoWidget`（几何 F 标）、`NavRailButton`（8 项线性矢量图标）、`ToggleSwitch`（38×22 动画开关）、`PillSegmentGroup`、`SegmentGroup`、`CandidatePreviewWidget`（14×14 点阵舞台 + `この紙に書く。` 候选预览）、`ImmersivePreviewWidget`（深色 A4 信纸预览） |
| [settings/SettingsWindow.hpp](../settings/SettingsWindow.hpp)、[SettingsWindow.cpp](../settings/SettingsWindow.cpp)、[main.cpp](../settings/main.cpp) | 复刻 Windows `Settings.xaml` 840×640 窗口与 200 px 彩色侧栏的 8 个分类页、自动保存、自定义词 400 ms 防抖、左下角版本号状态弹窗（异步 `finput-cli --models` + `fcitx5-remote -n`）；支持 `--config`、`--page`、`--render <png>` |
| [platforms/linux/fcitx5/addon.cpp](../platforms/linux/fcitx5/addon.cpp) | InputContext 状态、activate（跨语言切换清理残留组合）、可配置快捷键（读取 `SwitchShortcut` / `EnglishShortcut`）、候选点击（1–9 标签与 id/revision 校验）、瞬态模式提示（已移除残留 `AuxUp`）、敏感框透传 |
| [platforms/linux/channel.cpp](../platforms/linux/channel.cpp)、wire.hpp、worker.cpp | `posix_spawn`、`SOCK_SEQPACKET`、定长请求与 UTF-8 返回包（64 KiB 上限，1 s 超时） |
| [platforms/linux/main.cpp](../platforms/linux/main.cpp) | CLI 与 worker 共用入口，profile 文件锁，模型预热与 `--models` 体检 |
| [platforms/linux/finput-settings.desktop](../platforms/linux/finput-settings.desktop) | 桌面应用启动器条目（`Finput 设置`） |
| [platforms/linux/omarchy/panjie.finput/](../platforms/linux/omarchy/panjie.finput/) | Omarchy 顶栏 QML、manifest 与 4 份 i18n（含「设置…」入口）。源码与 `~/.config/omarchy/plugins/panjie.finput/` 为两份拷贝，CMake 不会自动同步 |
| [core/model/](../core/model/)、`resources/`、`tools/` | 原生中日文模型库（`libfinput-model.so`）、Lua/schema/词典与资源准备脚本（本轮未改词库构建流程） |
| [tests/settings.cpp](../tests/settings.cpp)、[tests/desktop_integration.py](../tests/desktop_integration.py) | 新增：设置 JSON 往返 + 引擎实时简繁/页大小/翻页键/模糊音/自定义词热生效 + 离屏 Qt 8 页 UI 测试；以及带 Hyprland 焦点保护的可重复 Wayland 桌面集成测试 |

原版行为参考 `~/dev/finput/docs/{architecture,protocol,chinese-context-decoding,chinese-quality}.md`、`native/{engine,tip}.hpp`、`settings/{Settings.xaml,SettingsWindow.cs,Profile.cs}` 和 `tests/engine/`。

## 4. 构建、数据和安装

**当前桌面用 `build/desktop`，安装前缀为 `~/.local/opt/finput`。** 旧 `build/` 配置为 `/usr`，不要用 `scripts/build.sh` / `install.sh` / `uninstall.sh` 覆盖当前用户版。

### 重建当前用户版

```bash
cmake -S . -B build/desktop -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local/opt/finput" \
  -DFINPUT_FULL_DATA="$PWD/build/full-input"
cmake --build build/desktop --parallel
ctest --test-dir build/desktop --output-on-failure
```

已验证 Fcitx5 5.1.24、librime 1.18.0、librime-lua（Lua 5.5）和 **Qt 6.12.1 (`Qt6Widgets`)**。若无 Qt6 开发包，CMake 会自动跳过 `finput-settings` 与 `settings-test`。重新生成完整词库仅在需要时使用 `build/downloads`、`build/full-input` 和 `build/sdk-local`（步骤未变，见 [docs/full-data.md](full-data.md)）。

### 更新正在使用的版本

部署 C++ 产物（`libfinput.so`、`finput-cli`、`finput-settings`）时先停 `omarchy-fcitx5.service` 再安装并启动（注意 `trap` 确保异常也会拉起服务）：

```bash
(
  set -e
  systemctl --user stop omarchy-fcitx5.service
  trap 'systemctl --user start omarchy-fcitx5.service' EXIT
  cmake --install build/desktop
)
systemctl --user is-active omarchy-fcitx5.service
finput-cli --models
```

同步顶栏插件时，记得**同时同步 `BarWidget.qml` 和 `i18n/*.json`**，先比对再拷贝，并用 `omarchy plugin validate` 与 `omarchy agent look plugin` 检查：

```bash
diff -qr platforms/linux/omarchy/panjie.finput ~/.config/omarchy/plugins/panjie.finput
cp platforms/linux/omarchy/panjie.finput/BarWidget.qml ~/.config/omarchy/plugins/panjie.finput/
cp platforms/linux/omarchy/panjie.finput/i18n/*.json ~/.config/omarchy/plugins/panjie.finput/i18n/
omarchy plugin validate ~/.config/omarchy/plugins/panjie.finput
```

修改桌面配置前阅读本机 `omarchy` 与 `omarchy-make-plugin` 技能，切勿修改 `/usr/share/omarchy/`。

## 5. 本机配置与回退点

- 安装前缀：`~/.local/opt/finput/`。
- 命令行与启动器链接：
  - `~/.local/bin/finput-cli` → `~/.local/opt/finput/bin/finput-cli`
  - `~/.local/bin/finput-settings` → `~/.local/opt/finput/bin/finput-settings`
  - `~/.local/share/applications/finput-settings.desktop` → `~/.local/opt/finput/share/applications/finput-settings.desktop`
- Fcitx5 注册链接：`~/.local/share/fcitx5/addon/finput.conf` 与 `~/.local/share/fcitx5/inputmethod/{finput,finput-ja,finput-en}.conf`。
- systemd drop-in：`~/.config/systemd/user/omarchy-fcitx5.service.d/50-finput.conf`（设置 `FCITX_ADDON_DIRS`）。
- **用户个人数据（严禁测试覆盖或删除）**：
  - 学习与用户编译缓存：`~/.local/share/finput/profile`（CLI 独立用 `cli-profile`）
  - 个人设置文件：`~/.config/finput/finput_settings.json`（`tests/isolated.py` 已隔离 `XDG_CONFIG_HOME`）
- Omarchy 顶栏：`~/.config/omarchy/shell.json` 右侧使用 `panjie.finput`，恢复原指示器改回 `omarchy.keyboard-layout`。
- 备份与源码快照：
  - 安装前备份：`~/.local/state/finput/backups/20261230-214526/`
  - 顶栏修改前备份：`~/.local/state/finput/backups/20261230-215530-topbar/`
  - 源码快照：`build/snapshots/handoff-20261230-2207.tar.gz`（上轮起点）与 `build/snapshots/handoff-20261231-0731.tar.gz`（本轮交接点）

## 6. 本轮已完成项与边界说明

### A. 语言切换与顶栏插件收尾（已完成并实机验证）
- **`addon.cpp`**：
  - 修复按 `Ctrl+;` / `Ctrl+'` 后调用 `setAuxUp()` 导致 `"EN"` / `"あ"` 浮窗长期滞留的问题，改为多入口走 `setCurrentInputMethod` 自带提示、单入口走 `instance.showInputMethodInformation(ic)`。
  - 修复跨语言 `activate()` 未清理残留组合的问题。
  - 候选标签扩展为 `1.`–`9.`；快捷键改为动态读取 `finput_settings.json`（`SwitchShortcut`: `Ctrl+;` / `Ctrl+J` / `None`；`EnglishShortcut`: `Ctrl+'` / `None`）。
- **`BarWidget.qml`**：
  - 左键打开菜单前先通过 `fcitx5-remote -n` 探测真实当前输入法（60 ms 超时回退），绕开 `InputMethodState` 500 ms 轮询滞后与 `HyprlandFocusGrab` 抢焦。
  - 切换成功后用 `settled` 保持显示最多 650 ms（仅在 `InputMethodState` 追平目标值时提前释放），消除关闭弹窗后闪回旧标记的问题。
  - 关闭弹窗后按 `max(80, Style.duration(120) + 40)` ms 延迟（关闭动画时不再退化为 30 ms），最多 3 次有界重试，并加入单调 `switchSeq` 与 1500 ms `stallTimer` 防止卡死。
  - 菜单底部新增分隔线与「设置… / Settings… / 設定…」入口，通过 `root.bar.run(...)` 启动 `finput-settings`。
- **实机验证**：`python tests/desktop_integration.py` 在独立 Qt 6 Wayland 窗口中实测 6/6 全通过（US→中文、拼音→日文含假名与汉字预览、英文透传、`Ctrl+'`/`Ctrl+;` 同步 Fcitx5 条目、组合中快捷键保护 + Esc、密码框透传）。注：最后一次部署后重跑时用户切到其他窗口触发焦点保护提前中止（前两项已通过），如需再次全量复测，保持测试窗口焦点 3 秒即可。

### B. Windows 复刻版 Qt 6 设置窗口与配置打通（已完成并部署）
- **实时生效（已全部打通并有自动化测试）**：
  - 窗口自身：6 套内置主题 × 深浅/跟随系统、简体中文/日本語界面语言切换、候选窗与深色信纸实时预览。
  - 运行期选项（`api->set_option` 热生效）：`CandidateRerank`、`PersonalLearning`、`Association`、`Completion`、`EnglishMixed`、`UppercaseConversion`、`NumericAssociation`、`Emoji`、`VvRawMode`、`ContinuousPunctuation`、`AutoPairSymbols`、`Simplification`、`ChineseCorrection`、`ChineseDirectSymbols`、`FullShape`、`JapaneseDirectSelect`、`JapaneseCorrection`、`JapaneseDirectSymbols`、以及日语四项模糊音（清浊音/长音/促音/拗音）。
  - 快捷键（`addon.cpp` 热生效）：`SwitchShortcut`、`EnglishShortcut`。
  - 方案级配置（`Engine::syncSchemaBuild` 毫秒级增量编译热生效）：`PageSize` × `CandidateLines`（1–9）、`PrevPage` / `NextPage`、中文模糊拼音（平翘舌/鼻边音/前后鼻音）、中日文 `CustomWords`。
  - Linux 支持离线听写最终上屏、沉浸编辑、主题插件及特效。

## 7. 验证范围、性能基线与剩余工作

本轮交接时 `ctest --test-dir build/desktop --output-on-failure` **6/6 全部通过**（`fcitx`、`cli`、`latency`、`models`、`resources`、`settings`）。

| 本轮完整资源实测，毫秒（`ctest -R latency -V`） | P50 | P95 | P99 |
| --- | ---: | ---: | ---: |
| 空请求往返 (`ping`, n=300) | 0.003 | 0.005 | 0.005 |
| `shurufa` (n=210) | 0.367 | 1.781 | 7.729 |
| `nihongo` (n=210) | 0.394 | 3.920 | 4.875 |

**后续建议优先级（按用户最新需求调整）**

1. **对齐 Windows 输入质量回归**：迁移 `~/dev/finput/tests/engine/` 中的中日文 TSV、排序与学习用例到本仓库自动化测试，固定词库与初始学习状态，重点核实 vv 混输、日文分段、上下文与个性化学习。
2. **排查 XWayland 漏首字与跨应用矩阵验证**：定位 XWayland XTest 10 ms 间隔偶发漏首字问题，并系统验证 Chrome、VS Code / 编辑器、foot 等真实应用中的预编辑、候选定位、密码框和顶栏切换体验。
3. **提高可靠性与可重复部署**：补充 worker 异常退出、超时、首键冷启动与长句测试；编写面向用户前缀 `~/.local/opt/finput` 的一键安装/更新/回滚脚本（统一管理二进制、Fcitx5 符号链接、systemd drop-in、`.desktop` 与 Omarchy 顶栏插件同步）；核对全部第三方许可声明。
4. **按需补齐 Linux 设置后端与跨平台解耦**：继续验证真实麦克风和原生候选窗手势。跨平台适配（macOS / Windows 共享核心）前先解耦 `core/model` 的 Linux `mmap` 与 `platforms/linux/` IPC。

补充阅读：[README](../README.md) · [原始路线图](implementation-plan.md) · [完整资源构建](full-data.md) · [桌面安装与使用](linux-desktop.md)。若规划与本机事实不同，以源码、当前配置及复测结果为准。
