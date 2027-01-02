# Linux 桌面试用

## 当前用户安装

本次在 Arch Linux、Omarchy、Hyprland 和 Fcitx5 5.1.24 上使用独立前缀 `~/.local/opt/finput`。安装目录包含程序、插件、原生模型库、词库和索引，运行时不依赖源码目录。个人学习数据位于 `~/.local/share/finput/profile`，终端测试使用独立的 `cli-profile`。

- `~/.local/bin/finput-cli` 指向安装目录的终端程序。运行 `finput-cli --models` 检查模型，四个值均为 1 时全部就绪。
- `~/.local/bin/finput-settings` 与 `~/.local/share/applications/finput-settings.desktop` 提供独立 Qt 6 设置窗口，配置保存在 `~/.config/finput/finput_settings.json`，保存后由引擎自动热加载。
- `~/.local/share/fcitx5/{addon,inputmethod}/finput.conf` 和 inputmethod 目录下的 finput-ja.conf、finput-en.conf 均指向安装前缀。
- `~/.config/systemd/user/omarchy-fcitx5.service.d/50-finput.conf` 仅对该输入法服务设置 FCITX_ADDON_DIRS，包含安装前缀中的 lib/fcitx5 和 /usr/lib/fcitx5。
- 本轮实测 Default 组依次为 finput、finput-ja、finput-en。用户切换后，Fcitx5 可能记住最近使用的输入法。

## GNOME 顶栏

GNOME Shell 50 使用 RPM 中的 `finput-position@finput` 扩展。点击顶栏语言标记可选择当前 Fcitx5 组中的输入法或打开设置，右键轮换。使用 `FINPUT_GNOME_PANEL=shell` 时，候选卡片和听写悬浮窗均由 Shell 显示。详见 [GNOME 顶栏、听写与配色](linux-packages.md#gnome-shell-50-原生候选窗)。

## Omarchy 顶栏

在文本框中单击，再点顶栏右侧带下拉箭头的语言标记。左键展开菜单选择「中文」「日本語」「English」或点击底部「设置…」打开设置窗口，右键轮换整个 Fcitx5 列表。中、あ、EN 分别表示三个 Finput 模式。US 表示系统美式键盘，拼和も分别表示原有拼音和 Mozc。全屏应用可能遮住顶栏。切换前先确认或取消正在编辑的文字。

插件源码在 [panjie.finput](../platforms/linux/omarchy/panjie.finput/BarWidget.qml)，用户安装目录为 `~/.config/omarchy/plugins/panjie.finput`。它在 shell.json 的原 omarchy.keyboard-layout 位置显示，复用 Omarchy 的 InputMethodState。弹窗打开时保留打开前的标记，收起时通过 fcitx5-remote 直接选定目标并检查结果。无需模拟用户按键。Fcitx5 按应用或输入上下文管理激活状态，切换窗口后请查看顶栏标记。

| 语言 | Fcitx5 名称 | 终端命令 |
| --- | --- | --- |
| 中文 | finput | `fcitx5-remote -s finput` |
| 日本語 | finput-ja | `fcitx5-remote -s finput-ja` |
| English | finput-en | `fcitx5-remote -s finput-en` |

要恢复原有顶栏，将 `~/.config/omarchy/shell.json` 中的 panjie.finput 改回 omarchy.keyboard-layout。安装前的顶栏和 Fcitx5 配置备份路径记录在 build/desktop/topbar-backup。两项快捷键会在当前输入法组注册了目标模式时同步切换 Fcitx5 条目。

## 使用

在有焦点的终端中运行 `fcitx5-remote -s finput`，或通过 Fcitx5 输入法列表选择 Finput。仅在组中已添加 pinyin 时才可通过 `fcitx5-remote -s pinyin` 切回拼音。当前桌面把 Caps Lock 映射为 Compose，Finput 默认以 CapsLock（同时识别 Multi_key）切换中日文、以轻按 Shift 切换英文并返回；也可在设置中改为 Ctrl+; / Ctrl+' 等快捷键。

| 操作 | 按键 |
| --- | --- |
| 中文拼音选词 | 键入 nihao，按空格确认「你好」 |
| 中日文切换 | 组合为空时轻按 CapsLock（可选 Ctrl+;、Ctrl+J、Alt+Shift） |
| 日文变换 | 键入 nihongo，空格预览，回车确认「日本語」 |
| 英文透传及返回 | 轻按 Shift（可选 Ctrl+'）。有待上屏的纯英文字母时，轻按 Shift 会原样上屏并切到英文 |
| 取消当前输入 | Esc |
| 删除当前高亮词的学习记录 | 打开候选窗，选中目标，按 Ctrl+D。已自定义为翻页键时优先翻页 |

## 应用规则和候选预测

切换中、日、英时，Finput 在光标旁显示与 Windows 版相同的语言图标，停留 1 秒后用 160 毫秒淡出。继续按键或切换窗口会提前收起图标。应用未提供可定位的光标时，图标会显示在屏幕下方。图标内置于 `finput-candidates`，更新时请同时更新 Fcitx5 插件和候选窗程序。

在「输入与切换」设置默认语言和应用规则。焦点进入 Finput 输入框时先按程序名或应用 ID 匹配，忽略 ASCII 大小写、路径以及 .desktop 或 .exe 后缀。未匹配时使用默认语言，选择「系统」则保留框架状态。目标语言须已加入 Fcitx5 当前组。规则只在获得焦点时应用，随后可以手动切换。例如 foot 设为 en 后，进入终端默认英文，仍可通过顶栏选择中文。

开启个人学习后，应用偏好使用 Windows 兼容的进程文件名 16 位十六进制标识，旧版 Linux 学习标识继续用于查找，并在选词时合并迁移。未提供应用名时仅使用通用学习。输入框支持前后文时，每次开始组合最多读取选区前 64 个和选区后 6 个字符用于本地排序，跳过选区内容。密码或敏感输入框不读取前后文，并清除当前组合。

默认使用 CapsLock 切换中日文、Shift 轻按切换英文并返回，也可选 Ctrl+;、Ctrl+J、Alt+Shift 或 Ctrl+'。轻按判定小于 500 毫秒。例如，中文模式下输入 `nihao` 后单独轻按 Shift，松开时会立即上屏 `nihao` 并切到英文，再轻按一次 Shift 返回中文。选择 CapsLock 后也识别此桌面的 Multi_key，按住 CapsLock 和 Shift 再输入可打印 ASCII 键可以输出全角字符，已有候选时先选中当前项。系统或应用截获的按键无法由 Finput 处理。CustomHotkey 可在配置文件里指定 F8 或 Ctrl+Shift+J 等快捷键。未更改桌面键盘映射。

## 验证记录

2026-12-31 在当前单屏 Hyprland 会话测试。运行 `python tests/browser_input.py` 在临时用户目录启动原生 Wayland Chromium、Electron 39 和已安装的 Google Chrome 二进制，检查预编辑与「你好」上屏。运行 `python tests/editor_input.py` 在 foot 内用独立 Neovim 缓冲区检查上屏。两者都会在发键前检查窗口进程。相对定位候选窗等待首个窗口坐标并在显示期间跟踪窗口移动，原生 Wayland 使用合成器定位。没有定位信息时仍保留底部兜底。


2026-12-30 完整资源构建通过五组 CTest，已安装程序的四项模型检查均为 1。通过真实 Fcitx5 服务在独立 Qt 6 Wayland、GTK 4 Wayland 和 Qt 6 XWayland 文本框里得到「你好日本語ok」。Qt Wayland 同时验证了假名预编辑和日文汉字预览。测试仅涉及临时文本框，尚未逐个验证浏览器、编辑器和终端。

Wayland 的 wtype 模拟按键在 XWayland 窗口中映射异常。切换到 XTest 后，10 毫秒事件间隔有一次漏掉首字母，45 毫秒事件间隔完整通过。后续快速复测遇到窗口焦点变化提前停止，尚未确定漏字原因。焦点保护会阻止脚本向其他窗口继续发键。

## 更新与移除

已配置的用户版使用 build/desktop 构建目录，完整资源输入位于 build/full-input。更新时先运行下面三条命令。安装更新前先完成正在输入的文字并退出该用户的输入法服务，再安装和启动，避免覆盖正在映射的资源。

```bash
cmake -S . -B build/desktop -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local/opt/finput" -DFINPUT_FULL_DATA="$PWD/build/full-input"
cmake --build build/desktop --parallel
ctest --test-dir build/desktop --output-on-failure
systemctl --user stop omarchy-fcitx5.service
cmake --install build/desktop
systemctl --user start omarchy-fcitx5.service
```

要撤销此次用户级安装，先从 Fcitx5 的 Default 组移除三个 Finput 条目，恢复原有顶栏并移走 panjie.finput 插件目录，然后移除上面列出的五个符号链接和 50-finput.conf。运行 `systemctl --user daemon-reload` 和 `systemctl --user restart omarchy-fcitx5.service`，再移走安装前缀。保留个人学习目录。安装前配置的备份路径记录在本机 `build/desktop/backup-location`。恢复时注意保留安装后对其他输入法的更改。

## 沉浸写作和词库管理

启用沉浸写作并将切换键设为 CapsLock 后，在没有组合输入时长按约 450 毫秒进入编辑器。Esc 提交时，编辑器先原子保存草稿，插件等待原输入上下文重新获得焦点，最多等待 5 秒。其他输入上下文和敏感框不能接收正文。插件向 Fcitx5 发出提交后回传确认，编辑器据此清除草稿。此确认无法证明应用已经保存正文。

正文超过 512 KiB 时编辑器会提示手动复制。提交失败时编辑器保留草稿并重新显示，Esc 可复制正文。Ctrl+W 主动放弃会删除草稿。草稿位置是 `$XDG_STATE_HOME/finput/immersive-draft.txt`，默认位于 `~/.local/state/finput/`。

设置中的自造词列表会在中日文均加载完成后开放勾选。批量删除按语言、读音和词条文本定位，每批最多 64 条。失败时刷新核对已删除的词条。命令行 `finput-cli --manage-words zh list` 成功但没有词条时返回空输出，失败时退出码非零。插件、设置程序、CLI 和 `finput_words.lua` 需要同步升级。

更改每页候选数、模糊音、自定义词或翻页键时，待所有输入上下文完成组合后，在下一次请求时切换方案。重建失败后沿用旧方案，至少间隔 2 秒后在空闲请求中重试。

## Finput 独立候选窗

GNOME Wayland 优先使用支持相对坐标的客户端候选面板，无需扩展。GNOME Shell 50 可选择 `FINPUT_GNOME_PANEL=shell` 配合新版扩展，直接在 Shell 显示自绘卡片，无需 XWayland。下文的自绘样式、手势和图标也适用于该模式。参见 [Fedora GNOME 安装与检查](linux-packages.md#fedora-gnome-wayland)。

已知限制：GNOME Wayland 的客户端面板只能把整页候选排成一行或一列。设置里选了多行（例如每行 5 个、2 行）时，横排会显示为一行 10 个，不会换行。多行布局在 Shell 原生候选窗和独立候选窗中生效。Finput 设置里的主题和配色适用于 Shell 候选卡片、独立候选窗和听写悬浮窗，客户端面板的外观需要在 Fcitx5 配置工具的「经典用户界面」中修改。详见 [GNOME 候选窗](linux-packages.md#gnome-候选窗)。

在本机已有的 `~/.local/opt/finput` 安装上，从项目根目录运行 `./scripts/update-candidates.sh`。脚本使用 `build/desktop`，编译、运行相关测试并暂存 4 个二进制文件、14 个 Lua 脚本和桌面注册文件，再备份旧版，停止并恢复 `omarchy-fcitx5.service`。不更改个人配置、学习库、词库或其他输入法。仅试装可用 `--stage`，回退使用 `./scripts/update-candidates.sh --rollback <脚本打印的备份目录>`。打开中的设置窗口需要关闭再打开。

- Qt 6 Widgets 编译独立进程 `finput-candidates`，Wayland 使用 LayerShellQt。候选卡与设置预览共用 `settings/CandidateCard.cpp`，预览的点阵背景及示例输入句子不属于弹窗。最多 3 行或 3 列，每行或每列最多 9 个。实际数量取决于当前页可用候选。
- `finput-candidates` 使用 XWayland 后端时先确认 `$DISPLAY` 指向的 X 套接字可连接。GNOME Wayland 下没有可用的 XWayland 时直接以状态码 1 退出，其他 Wayland 桌面改用 Wayland 平台，避免 Qt 加载 xcb 失败后中止进程并留下 core dump。`ctest -R candidates-display` 覆盖这几种环境。
- 当前配置为横排、每行 7 个、2 行时，输入 `shi` 可验证第 8 项换行、点击第 14 项、滚轮或 Page Down 翻页、Esc 隐藏。数字键沿用 Rime 原有逻辑，10 及以上可点击或用方向键移动高亮后确认。日文遵循原有转换逻辑。
- Fcitx5 插件通过独立 socketpair 发送候选和定位信息。候选窗不请求键盘焦点，失焦和敏感框会隐藏。启动握手前及进程异常退出时由原生面板接管。foot 等原生 Wayland v2 应用通过 zwp_input_popup_surface_v2 跟随插入点。该路径依赖 Fcitx5 5.1.24、Fcitx5ModuleWayland、wayland-client 和 wayland-scanner，版本不匹配时回退 ClassicUI。其他使用 Hyprland 相对坐标的应用在弹出时查询活动窗口原点，移动窗口后可能需要重新开始组合。
- 离屏测试 `ctest --test-dir build/desktop -R popup --output-on-failure` 会保存 `build/desktop/candidate-2x7.png`。已验证单屏 Hyprland 1.6 倍缩放下的 foot 和 Qt，跨屏尚未实测。

## 快速输入复测

在 Hyprland 上运行 `python tests/xwayland_input.py`，需要 PySide6、libX11 和 libXtst。脚本创建专用 Qt XCB 窗口，发键前核对 Qt、X11 和 Hyprland 焦点，输入 nihao 后通过 Esc 取消。连续中文及从 finput-en 切回中文各 10 轮，均在确认输入法切换后开始输入。2026-12-31 实测 20/20 通过，按键间隔中位数分别为 10.14 和 10.24 毫秒。尚未复现先前的漏首字，切换尚未确认时的输入不在此次测试范围内。

`python tests/desktop_integration.py` 会从 D-Bus 查询当前输入法组。无 keyboard-us 或 pinyin 时，使用现有 Finput 条目作为切换起点。本轮 Wayland 6/6 通过。两项均为手动桌面测试，会切换输入法并短暂占用焦点。

## 部署后实测记录

2026-12-31，基线 `ceedc77`。Hyprland 单屏 3840×2160，缩放 1.6。用临时用户服务覆盖隔离 FINPUT_CONFIG、FINPUT_PROFILE 和 XDG_STATE_HOME。测试后移除覆盖并重启原服务。日志在本机 `build/verify-desktop/`，未纳入 Git。

- Wayland Qt 6/6，含中日英切换、快捷键、组合保护与密码框。XWayland 首次失焦中止，完整复测 20/20，连续输入和切换后输入的中位键距分别为 10.02 和 10.32 毫秒。foot 中的 Neovim 上屏「你好」。
- 在 Qt 输入框输入 ni，临时更改页数与行数，继续输入 hao 后仍上屏「你好」。临时启用 CapsLock 长按，正常提交一次。另一次将焦点转到独立测试进程，确认无错发。5 秒超时后编辑器重新显示，关闭后再次打开并提交恢复的草稿，原框只收到一次正文。
- 安装版 CLI 和 worker 用隔离库验证 135 条分页查询、64 条批量删除、重启后持久化和无效请求报错。不完整管理连接期间的单次按键响应为 0.9 毫秒。
- foot 两处插入点的变化区域左上角从 (82, 56) 移至 (210, 202)，各连续 6 次截图未见候选消失。首次边缘测试在 Esc 后约 50 毫秒测得 222/5176 像素有差异。稳定窗口布局后，两轮完整复测中 Esc、空格后约 50、150、250 毫秒的差异均为零，另一次失焦中止。截图可能触发重绘，无法排除肉眼可见的瞬时闪烁。未验证多屏。

## 隔离桌面回归（2027-01-01）

已有完整资源和 Qt 构建时，在仓库根目录运行以下命令。需要可建立本地套接字的普通用户环境。每组启动独立的 Sway、D-Bus、XWayland 和 Fcitx5，使用临时 HOME、配置、词库、草稿和应用数据。测试只加载构建目录的 Finput，退出后删除临时目录。直接运行旧的 Python 桌面脚本仍会访问当前桌面。

```bash
cmake --build build/desktop --parallel 4
bash tests/headless.sh
bash tests/headless.sh outputs xwayland_input immersive_dual
```

环境需要 sway、swaymsg、dbus-run-session、XWayland、wtype、Fcitx5 和 Qt 输入法模块、PySide6、libXtst、LayerShellQt。完整矩阵另需 Chromium、Electron 39、foot 和 Neovim。Google Chrome 在 /opt/google/chrome/chrome 存在时加入测试。Code 默认使用 code，可通过 FINPUT_CODE 指定启动命令，缺失时会报告 SKIP。FINPUT_BUILD 可指定其他完整构建目录。

| 组名 | 验证范围 |
|---|---|
| outputs | 两台虚拟显示器，左屏负坐标、1.5 倍，右屏 1 倍。保持候选窗打开，检查往返时的实际输出。常规 popup 测试另覆盖 1、1.25、1.5、1.6、2 倍几何计算 |
| xwayland_input | 先用一次 Esc 释放初始化 XTest，再分别测试连续中文、等待中文确认、切换命令返回后立即输入，每组 10 次。第三组不轮询当前输入法 |
| desktop_integration | Qt Wayland 中日英、快捷键、组合保护和密码框 |
| browser_input | 检查浏览器和 Electron 的预编辑与中文提交事件，使用软件渲染 |
| editor_input、vscode_input | 检查 foot 中 Neovim 的缓冲区和 Code 自动保存的临时文件 |
| immersive_input、immersive_dual | 单屏及双屏下长按 CapsLock，核对全屏所在屏幕、原框接收、其他进程误焦点、超时留稿和重开后仅一次提交 |

在当前 Sway 环境，首次构造 XTest 键盘时曾出现首个 n 的按下和释放均未抵达应用 XCB 事件流。初始化之后的 30 轮回归不覆盖该设备首次创建过程，也不模拟在切换请求抵达 Fcitx 之前已经发出的物理按键。虚拟输出测试不涵盖真实显示器热插拔、驱动和 Hyprland 合成效果。

### 更新和回滚

`bash scripts/update-candidates.sh --stage` 仅构建、测试并暂存。安装或回滚时会对备份目录加锁，备份中记录文件校验值及本次更新前不存在的数据文件。回滚时先校验新格式备份，损坏则在停止服务前退出。旧备份没有缺失清单时保留额外数据文件。仅使用自己生成且信任的备份。校验值用于发现损坏，无法证明来源。

`bash tests/rollback.sh` 使用临时安装前缀和模拟服务管理器，覆盖服务启动失败后的自动恢复、显式回滚、清理新增文件和拒绝已损坏备份。此测试不改变系统服务或 MIME 关联。

## 离线听写、主题特效与自动更新

### 离线听写

Linux x86_64 在「语音输入」页选择「下载安装」后启用听写，默认关闭。可同时安装与 Windows 相同的 SenseVoice-Small int8（约 156 MiB 下载）和 Qwen3-ASR-0.6B int8（约 838 MiB 下载）。安装成功后会选中该模型，点击「切换使用」在下一次听写生效。首次安装还会下载专用 Sherpa-ONNX 2.0.4 CPU 运行库和 Silero VAD。安装期间保持窗口打开。

模型和运行库由 Finput 单独管理，位于 `$XDG_DATA_HOME/finput/voice`（默认 `~/.local/share/finput/voice`）。从 k2-fsa/sherpa-onnx 的 GitHub 发布页下载，校验归档和解压文件的 SHA-256。听写只调用 Finput 自带的推理程序，缺失模型会提示安装，不查找系统识别器或其他应用的模型。录音需要 PipeWire 的 `pw-record`，管理与听写需要 Python 3。

用户级安装也可从终端管理模型。离线安装可在 `--install` 后追加 `--from-dir /path/to/archives` 指定存放原始模型归档、Linux 运行库归档及 `silero_vad.onnx` 的目录。文件名和校验值见 [finput-voice](../platforms/linux/finput-voice)。

```bash
voice="$HOME/.local/opt/finput/bin/finput-voice"
"$voice" --install sense-voice-small-int8
"$voice" --install qwen3-asr-0.6b-int8
"$voice" --select sense-voice-small-int8
"$voice" --status
"$voice" --check
```

- 按住右 Alt 说话，松开识别。也可以按 Ctrl+Alt+空格开始，再按一次结束。与桌面快捷键冲突时可在设置中改键。
- 单次最长 120 秒。录音在内存中传递，使用 Silero VAD 切分语音并由所选模型识别，完成后一次性上屏。支持自动检测、跟随输入模式或指定中、日、英。
- Esc、切换输入框或开始普通输入会取消听写。输入法正在组词时不启动，应用标为密码或敏感的输入框不触发。
- `bash tests/headless.sh voice_input` 用 ffmpeg 将 ALSA 测试音频送入隔离桌面，使用当前选中的 Finput 私有模型，验证 Qt 输入框收到文本。此测试不检查麦克风权限、音量或设备选择。

### 主题与特效

支持导入自定义 `.finput-theme` 主题与特效插件。双击候选窗右键可切换配色，主题自身绑定同一手势时优先。修改已安装插件的脚本或着色器后可热加载。开启「减少动态效果」保留配色与静态背景，停用粒子和脚本动画。

#### 跟随 Omarchy 桌面主题

脚本 [finput-omarchy-theme](../platforms/linux/omarchy/finput-omarchy-theme) 将当前 Omarchy 主题（`~/.local/state/omarchy/current/theme/colors.toml`）和 Hyprland 圆角同步为 Finput 用户主题插件 `~/.config/finput/themes/omarchy/theme.json`（带有 `"platforms": ["omarchy"]` 声明，仅在 Omarchy Linux 上显示，在 Windows 或其他 Linux 发行版下会自动隐藏且禁止导入）。安装为 Omarchy `theme-set` 钩子后，切换 Omarchy 主题时候选窗、语音浮窗与设置窗口都会自动热重载：

```bash
omarchy hook install theme-set platforms/linux/omarchy/finput-omarchy-theme
./platforms/linux/omarchy/finput-omarchy-theme --activate
```

之后可随时在 Finput 设置中切回其他内置或自定义主题，钩子仅更新 `themes/omarchy/theme.json`，不会强行覆盖已选配色。移除跟随只需删除 `~/.config/omarchy/hooks/theme-set.d/finput-omarchy-theme` 和 `~/.config/finput/themes/omarchy/`。

### 用户级自动更新

仅适用于使用 `omarchy-fcitx5.service` 的 `~/.local/opt/finput` 用户级安装。系统包继续通过包管理器升级。默认关闭。更新直接拉取 GitHub 上 `panjie/finput-universal` 的**正式 Release** 预构建包（`finput-linux-x86_64.tar.gz` 或 `fcitx5-finput-*-x86_64.pkg.tar.zst`）并校验 `SHA256SUMS`，不再下载源码在本机编译，也不依赖 Git、CMake 或本地 `full-input` 目录。

按需从终端运行下列命令即可检查、执行或启用定时自动更新：

```bash
updater="$HOME/.local/opt/finput/bin/finput-update"
"$updater" check
"$updater" run
"$updater" enable
systemctl --user list-timers finput-update.timer
journalctl --user -u finput-update.service
```

每天本地时间 04:00 起随机延迟至多 20 分钟，错过后在用户服务恢复时补跑。只跟踪 GitHub 上 `panjie/finput-universal` 的更高版本正式 Release（忽略 Draft 与 Pre-release），下载预构建包并校验 SHA-256 后安全解包至同文件系统暂存目录，检查可执行文件与语言模型就绪后原子切换。设置、沉浸编辑或听写进程仍在运行时会跳过本次更新。替换安装目录时会短暂重启 Fcitx5，启动检查失败会自动回滚到旧版。个人配置和学习目录保持独立。

停用可运行 `"$updater" disable`。手动恢复时关闭设置、听写和沉浸编辑，运行 `"$updater" rollback --backup "$HOME/.local/opt/.finput-backup-XXXXXXXX"`，将示例路径换成日志记录的可信备份路径。回滚会停用定时器。
