# Ubuntu 和 Fedora 安装包

| 目标系统 | 软件包示例 | Fcitx5 插件目录 |
| --- | --- | --- |
| Ubuntu 26.04 amd64 | `fcitx5-finput_0.1.0-1_amd64.deb` | `/usr/lib/x86_64-linux-gnu/fcitx5` |
| Fedora 44 x86_64 | `fcitx5-finput-0.1.0-9.fc44.x86_64.rpm` | `/usr/lib64/fcitx5` |

这两个包分别在目标发行版上编译，包含中日文词库、索引、四项模型、Fcitx5 插件、设置和候选窗。离线听写模型需另行安装。其他发行版或更早版本的系统库可能不满足依赖。

## 安装和升级

在安装包及对应的 `SHA256SUMS` 所在目录运行 `sha256sum -c SHA256SUMS`，再选择适用的命令。

```bash
# Ubuntu
sudo apt install ./fcitx5-finput_0.1.0-1_amd64.deb

# Fedora
sudo dnf install ./fcitx5-finput-0.1.0-9.fc44.x86_64.rpm
```

将桌面输入法框架设为 Fcitx5，重新登录或重启 Fcitx5，在输入法组中添加 Finput 中文、日文和英文。运行 `finput-engine --models` 应显示 `zh=1 zh_rerank=1 ja_lattice=1 ja_s9=1`。这两个发行版上的 Fcitx5 版本与项目原生 Wayland 定位接口的目标版本 5.1.24 不同，原生定位回退到 ClassicUI。

升级时用相同命令指定新包。系统安装由包管理器维护，避免和用户目录下的同名插件混用。卸载使用 `sudo apt remove fcitx5-finput` 或 `sudo dnf remove fcitx5-finput`，个人学习数据保留在 `~/.local/share/finput`。

## Fedora GNOME Wayland

RPM 推荐安装 `fcitx5-autostart`、`fcitx5-configtool`、`fcitx5-gtk3`、`fcitx5-gtk4` 和 `fcitx5-qt6`。若关闭了弱依赖，或是从旧版本升级，请检查这些包是否已安装。使用 Qt 5 应用时可另装 `fcitx5-qt5`。

Fedora 44 的 `0.1.0-9` 新增 GNOME Shell 50 顶栏语言菜单和可选的原生候选窗。启用原生模式后，可使用多行候选、跟随 GNOME 强调色，并在 Shell 中显示听写悬浮窗。升级后如需使用这些功能，请重新登录以加载扩展，再按下文启用 Shell 模式。

安装后注销并重新登录，在桌面终端以普通用户运行以下命令。

```bash
finput-gnome          # 检查会话变量、组件、Fcitx5 连接和当前组
finput-gnome --add    # 需要时把缺少的中日英条目追加到当前组
finput-gnome          # 确认已加入
```

检查命令在未连接 Fcitx5、找不到插件或组中缺少条目时返回非零值。若未连接，可在当前桌面终端运行 `fcitx5 -d` 临时启动，再检查自启动包。若只需要部分语言，可在 Fcitx 5 配置中手动添加。添加命令保留已有条目和布局，不修改 GNOME 输入源或全局环境变量。切换时使用 Fcitx5 配置里的快捷键。

### GNOME 候选窗

GNOME Wayland 下，同时支持客户端候选面板和相对光标坐标的输入框默认由 Fcitx5 输入模块在应用内绘制候选窗。GTK4 和 Qt6 使用 Wayland 弹窗跟随输入光标，无需 GNOME 扩展。面板支持预编辑、选词和横竖排方向。

运行 `finput-gnome --theme` 可启用 RPM 随附的「Finput 青绿」圆角主题。主题应用于当前用户的 Fcitx5 客户端和经典候选面板，也会影响使用这些面板的其他输入法。已打开的应用如仍显示旧主题，可关闭后重新打开。Finput 自绘窗口的多行布局、动画、主题手势和语言图标不适用于客户端面板。

**已知限制：客户端面板不支持多行候选。** 设置中的候选行数（`CandidateLines`）只在 Finput 自绘候选窗里生效。客户端面板收到的是整页候选和横排、竖排方向；Fcitx5 的候选列表接口不提供每行个数，面板会自行把整页排完。例如设置每行 5 个、2 行时，每页 10 个候选的数量正确，但横排显示为一行 10 个，竖排显示为一列 10 个，不会换成两行或两列。Fcitx5 面板主题的圆角和字体不受影响，它们是 Fcitx5 面板开放的外观配置，而排列方式由面板内部决定。需要多行布局时，请按下一节让 Finput 自绘候选窗。

**已知限制：Finput 设置里的主题和配色不改变客户端面板。** 深浅色、配色和季节特效只作用于 Finput 自绘候选窗和听写悬浮窗。客户端面板读取的是 Fcitx5 的主题，需要在 Fcitx5 配置工具的「经典用户界面」中修改主题、深色主题和字体；本机可选 `default`、`default-dark` 和 `finput`，修改后对所有使用 Fcitx5 面板的输入法生效。

#### GNOME Shell 50 原生候选窗

新版 RPM 随附 Finput 扩展，沿用旧定位扩展的标识。安装或更新后若 Shell 仍加载旧版，请注销并重新登录。保存正在输入的内容后运行以下命令，最后一条会重启 Fcitx5。

```bash
gnome-extensions enable finput-position@finput
finput-gnome
FINPUT_GNOME_PANEL=shell fcitx5 -rd
```

检查输出应包含「GNOME Shell 候选窗扩展已连接」。在 Finput 设置中选择每行 3 个、2 行，输入 `nihao`，再切换深浅色检查效果。此模式不要求 XWayland。Qt 离屏绘制候选卡片，通过会话 D-Bus 定向发送图像，Shell 负责显示、跟随窗口和回传鼠标坐标。多行、主题、手势和语言图标共用 Finput 的绘制与交互代码。

**顶栏**　扩展启用后，当前 Fcitx5 组包含 Finput 时显示语言标记。中、あ、EN 对应中文、日文和英文，US 对应系统美式键盘。左键打开当前组菜单，圆点标记当前输入法，底部可打开 Finput 设置。右键依次轮换组内条目。切换应用后标记随焦点刷新，快捷键切换的显示可能延迟约一秒。

**听写**　Shell 模式下，听写胶囊在焦点窗口所在屏幕的工作区顶部或底部居中，位置可在语音设置中选择。胶囊允许鼠标穿透，显示准备、录音频谱、计时、识别、预览和提示。录音时顶栏同时显示麦克风，结束后消失。扩展仅显示听写程序发送的图像，不访问麦克风。旧版扩展缺少语音接口时沿用独立悬浮窗。

**外观**　深浅色选择「系统」后跟随 GNOME 明暗偏好。启用新版扩展时，主题色一栏增加「跟随 GNOME 强调色」色块，选中后设置预览、自绘候选卡片和听写胶囊将同步调整。深浅色和强调色可独立设置。原来的内置配色、随机轮换、主题插件仍可选，不会自动覆盖个人选择。顶栏和菜单沿用 Shell 样式。

多屏时，扩展根据光标所在屏幕的工作区定位，空间不足时向上展开。窗口横跨两屏时，以光标为准。缺少光标位置时，使用窗口中心附近屏幕的底部。缩放变化时按目标屏幕重新绘制，图像最多按四倍分辨率生成，过大的候选卡片会降低渲染倍率。升级扩展后需重新登录才能加载新代码。

环境变量只对这次启动的 Fcitx5 生效。长期使用可将它加到现有 Fcitx5 启动命令。运行 `env -u FINPUT_GNOME_PANEL fcitx5 -rd` 恢复默认模式。扩展未加载、版本过旧、渲染失败或缺少焦点窗口时回退到 Fcitx5 面板。此模式面向有焦点窗口的应用，Shell 搜索框不在支持范围内。

#### XWayland 自绘候选窗

XWayland 应用提供全局坐标时保留自绘候选窗。若想让支持客户端面板的应用也使用自绘窗口，可在启动 Fcitx5 时设置 `FINPUT_GNOME_PANEL=custom`，例如 `FINPUT_GNOME_PANEL=custom fcitx5 -rd`。自绘窗口要求 XWayland 且 `QT_QPA_PLATFORM` 未指定或为 xcb。只有相对坐标时，可用 `gnome-extensions enable finput-position@finput` 启用 RPM 随附的 GNOME 50 扩展提供窗口原点，无法定位时显示在屏幕下方。无 XWayland 时回退到 Fcitx5 面板。

GNOME Shell 搜索框等界面可能需要 [Kimpanel 扩展](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland#GNOME)。独立听写悬浮窗在有 XWayland 且未指定 Qt 平台时优先使用 X11，纯 Wayland 下位置由桌面决定。

#### 浏览器与 Electron 原生 Wayland

Chrome、VS Code（含 Flatpak）等 Chromium/Electron 原生 Wayland 应用走 GNOME 的 `text-input-v3` 路径，由 Fcitx5 内置的 `ibusfrontend` 接管会话总线的 `org.freedesktop.IBus` 并转交给 Finput，无需切换为系统 IBus 输入法。推荐配合 `FINPUT_GNOME_PANEL=shell` 使用：既可在无 XWayland 环境下显示多行与主题自适应候选卡片，也可避免默认模式首次按需拉起 XWayland 时触发系统 `ibus-daemon --xim` 抢占 `org.freedesktop.IBus`。使用 `fcitx5 -rd` 重启 Fcitx5 后，已打开的 Chrome 或 VS Code 窗口需切走再切回一次焦点以恢复输入。

Firefox（RPM 与 Flatpak）原生 Wayland 经由 GTK 输入模块连接 Fcitx5，默认客户端面板和 Shell 候选窗模式均可直接使用，无需为 Flatpak 额外开放 D-Bus 权限。

### 桌面复测

1. 在 GNOME 文本编辑器和 Qt 6 文本框各输入一次 `nihao`，检查预编辑、鼠标选词、上屏和失焦隐藏。
2. 在 Firefox、Chrome 和 VS Code 中重复测试，记录原生 Wayland 或 XWayland，以及是否使用 Flatpak。若原生 Wayland Chrome/VS Code 仅输出英文，先运行 `finput-gnome` 检查 `org.freedesktop.IBus` 是否由 Fcitx5 接管，并在重启 Fcitx5 后重新聚焦窗口。
3. 切换到日文输入 `nihongo` 并转换，再切换到英文。多屏环境下移动窗口并检查候选位置。
4. 若出现异常，附上 `finput-gnome` 输出、应用名称和复现步骤。容器验证覆盖输入法组读写，无法验证真实 GNOME 窗口定位或快捷键。

### 验收记录（2026-01-02）

在 Fedora 44 工作站（GNOME Shell 50.0、Fcitx5 5.1.25、x86_64 单显示器虚拟机）上，用提交 `58d6efe` 之后的源码构建（`build/rpm`）完成下列检查，全部通过：

- **独立 GNOME 会话**（`tests/gnome-client.sh`）：客户端面板和 Shell 候选窗两组均通过，包括 GTK 4 与 Qt 6 文本框的预编辑、候选跟随光标、空格上屏和鼠标选词，顶栏菜单切换中日英，听写悬浮窗，深浅色与强调色，以及禁用扩展后的回退。`monitors 1`、`1.25`、`1.5`、`2`、`2.5` 五档双屏缩放均通过。测试包含日文 `nihongo` 转换为「日本語」和英文直通 `hello`。
- **真实浏览器**（独立会话，同一构建）：Chrome 159 原生 Wayland 经 Fcitx5 `ibusfrontend` 输入并上屏「你好」，空格选词和鼠标点击候选卡片各通过一次。Firefox 162 Flatpak 与 Firefox 150 RPM 在 Shell 候选窗和默认客户端面板两种模式下均通过。IBus `libpinyin` 正向对照通过。
- **CTest**：`ctest --test-dir build/rpm` 29/29 通过。RPM 内含第三方许可文件、GNOME 扩展和推荐组件。

未覆盖：登录会话中的人工输入、物理多屏和物理麦克风。Mutter 拒绝非门户的 RemoteDesktop 会话，而 `xdg-desktop-portal 1.21.1` 在创建 RemoteDesktop 会话时会断言退出，因此没有用脚本操作登录桌面。桌面若导出了 `FINPUT_GNOME_PANEL`，上述测试会自行屏蔽该变量。

### 无头回归

在 Fedora 44 安装 GNOME Shell、Zenity 4、Python GObject、Qt6 开发库、Fcitx5 开发库和 GTK4、Qt6 输入模块后，运行 `FINPUT_BUILD=build/rpm bash tests/gnome-client.sh`。测试在独立 D-Bus 和无头 GNOME 会话中禁用扩展，向 GTK4 和 Qt6 文本框输入 `nihao`，检查 Wayland 弹窗锚点移动、空格上屏和独立候选窗没有启动。

运行 `FINPUT_BUILD=build/rpm bash tests/gnome-client.sh shell` 可在独立会话里加载工作树中的扩展。测试不向 Fcitx5 提供 DISPLAY，检查顶栏菜单、模拟听写悬浮窗、卡片高度、深浅色、系统强调色、光标移动、鼠标上屏及禁用扩展后的回退。语音用例只发送模拟状态和频谱，不打开麦克风。

双屏回归使用 `FINPUT_BUILD=build/rpm bash tests/gnome-client.sh monitors 1.5`。主屏倍率可替换为 `1`、`1.25`、`2` 或 `2.5`，副屏固定为 100%。仅在隔离会话中移动 Qt 窗口、移除虚拟副屏和切换焦点，检查首帧、跨屏位置、贴边避让及渲染倍率。

在准备好[隔离桌面测试环境](linux-desktop.md)的开发机上，可以让 Finput 走 GNOME 分支并使用 Sway 测试应用输入。该命令无法模拟 Mutter 的窗口定位、GNOME Shell 和登录自启动。

```bash
XDG_CURRENT_DESKTOP=GNOME XDG_SESSION_TYPE=wayland bash tests/headless.sh \
  desktop_integration xwayland_input browser_input editor_input vscode_input
```

## 本地构建

在 x86_64 Linux 上准备 Python 3.10+、.NET SDK 8+ 和 Docker。使用 Podman 时先执行 `export CONTAINER_RUNTIME=podman`。在仓库根目录运行以下命令，已有完整的 [build/full-input](full-data.md) 时可跳过第一步。

```bash
python3 tools/full.py --download
bash scripts/package-container.sh deb
bash scripts/package-container.sh rpm
```

脚本使用当前工作树，在目标发行版容器中安装构建依赖，下载并校验第三方声明中指定的四份 Rime 配置，运行 CTest，再用 CPack 生成安装包。可通过 `JOBS` 调整编译并行度。另一个干净容器通过 apt 或 dnf 安装软件包，检查模型、中日文输入和卸载。输出位于 `build/deb.XXXXXXXX/` 和 `build/rpm.XXXXXXXX/`，包含安装包与 `SHA256SUMS`。

## 发布

[Linux 工作流](../.github/workflows/linux.yml) 在 PR、main 推送、v 标签及手动运行时构建并检查两个包。手动运行或推送 v 标签时，下载对应的 `Finput-ubuntu-26.04-amd64` 和 `Finput-fedora-44-x86_64` Actions 产物。版本号读取仓库根目录的 `VERSION`，发布前应与标签一致。

工作流不自动创建公开 Release。公开分发前请核对 [第三方资源许可](../resources/THIRD-PARTY-NOTICES)，将安装包和合并后的 SHA256SUMS 加入发布附件。`v0.1.0` 已按此流程发布：<https://github.com/panjie/finput-universal/releases/tag/v0.1.0>。
