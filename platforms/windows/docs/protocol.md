# 组件间接口约定

Finput 由三个部分组成，用不同语言编写，彼此之间没有编译期检查：

| 组件 | 代码 | 职责 |
| --- | --- | --- |
| TIP 组件（`tip32-<哈希>.dll`、`tip64.dll`） | `native/tip.hpp`、`state_wire.hpp`、`engine_channel.hpp`、`caps_gesture.hpp`、`profile_switcher.hpp`，`tip.cpp` 只含 DLL 入口 | 加载在每个应用进程里，处理按键，绘制候选窗和语言栏按钮 |
| `FinputEngine.exe`（旧版 `broker.exe`） | `native/engine.hpp`、`engine.cpp`、`native/state_wire.hpp`、`native/input_pipe*.hpp`；`data/lua/*.lua`、`data/finput_*.schema.yaml`（源码位于 `lua/`、`schemas/`） | 通过 COM 和本地输入管道提供服务，一个进程承载 librime、Lua 脚本和全部会话 |
| `Finput.Settings.exe`、`FinputSetup.exe` | `settings/*.cs`、`installer/Setup*.cs`、`installer/InstallEngine.cs` | 设置窗口、索引部署、安装与迁移 |

本文列出它们交换的全部数据。修改其中任何一项时，按表中的「写入方」和「读取方」逐个同步。`composition.ps1`、`japanese.ps1` 和 `apply.ps1` 三个测试覆盖了这些路径。

## 1. TIP 组件调用 `FinputEngine.exe`

桌面应用通过 COM `IDispatch` 调用，CLSID 是 `engineId`（`native/common.hpp`）。参数固定为两个 `VT_I4`，下文记作 `a`（`rgvarg[1]`）和 `b`（`rgvarg[0]`）。写入方是 `Engine::Invoke`，读取方是 `Tip::request`。32 位 TIP 在 32 位 COM 视图里登记同一个 CLSID，指向 x64 `FinputEngine.exe`；跨进程参数和返回值格式与 64 位 TIP 相同。

AppContainer 和打包应用使用 `native/input_pipe*.hpp` 定义的 v1 本地命名管道（桌面应用 COM 激活失败时也会回退到该管道）。每条消息携带三个 32 位有符号整数 `operation`、`a`、`b`；应答以 32 位 `HRESULT` 开头，成功时接上与下方返回数组等价的 UTF-16 字符串，每项以 NUL 结尾。服务端验证账户和 Windows 会话、限制应答长度，每个连接有独立的输入会话。管道接受全部输入与选词操作（`State`、`Key`、`Cancel`、`Choose`、`Grid`、`ChooseAbsolute`、`GridKey`、`SetLanguage`、`SegmentHit`、`LeaveEnglish`、`EnableCommitCaret`、`SetContext`、`SetEditorContext`、`MovePinyinCaret`）和只读的 `UiSettings`、`UiTheme`，始终拒绝 `Rebuild`、`PrepareRebuild`、`PublishRebuild`。对非 AppContainer 客户端（打包桌面应用、提权应用、COM 不可用宿主及回退调用方）允许 `OpenSettings` 并返回 6 个空字符串，对 AppContainer 客户端则拒绝 `OpenSettings`。

### 操作编号

`Operation` 的数值就是 `DISPID`。升级后旧版 TIP 组件仍留在已打开的应用里，所以新操作只能追加到末尾，已有编号不能改动或复用。

| 编号 | 操作 | `a` | `b` | 作用 |
| --- | --- | --- | --- | --- |
| 1 | `State` | 0 | 0 | 只读取当前状态 |
| 2 | `Key` | 按键符号 | 修饰键掩码 | 处理一次按键 |
| 3 | `Cancel` | 0 或 1 | 0 | 清空组合。仅在宿主确认刚上屏的词已被完整退格删除并开始重新输入时传 1，其余传 0。 |
| 4 | `Rebuild` | 非 0 表示全量 | 0 | 重新部署。有未确认的读音时返回 `HRESULT_FROM_WIN32(ERROR_BUSY)`，命令行调用方以退出码 `4` 区分 |
| 5 | `Choose` | 当前页内的序号 | 0 | 选中候选 |
| 6 | `OpenSettings` | 0 | 0 | 启动 `Finput.Settings.exe` |
| 7 | `Grid` | 绝对序号 | 最多向小序号回退的步数 | 移动展开网格的高亮 |
| 8 | `ChooseAbsolute` | 绝对序号 | 0 | 选中候选 |
| 9 | `GridKey` | 按键符号 | 修饰键掩码 | 同 `Key`，但保持网格展开 |
| 10 | `SetLanguage` | `LANGID`，`0x0804` 为中文，`0x0411` 为日文 | 0 按方案默认处理，1 开启 `ascii_mode` | 切换方案，可同时进入英文模式。`b` 为 0 且方案相同时沿用当前模式 |
| 11 | `SegmentHit` | 读音单元序号 | 0 | 点击了候选窗标题里的某个读音 |
| 12 | `UiSettings` | 0 | 0 | 只读返回当前用户的 `appearance.ini` |
| 13 | `LeaveEnglish` | 0 | 0 | 关闭当前方案的 `ascii_mode` |
| 14 | `EnableCommitCaret` | 1 | 0 或 1（位 0 表示支持上屏后定位光标） | 保留旧版操作号和参数。支持成对符号定位的文本服务发送 1，旧引擎拒绝时以 0 重试。旧引擎若返回 `~` 续写菜单，文本服务保留已提交文字并取消菜单。 |
| 15 | `SetContext` | 字符串长度（管道）或 1 个 `VT_BSTR`（COM） | 0 | 在新组合起笔前传递光标前最多 64 个 UTF-16 字符的宿主文档上下文，写入 `finput_surrounding_context` 供中日文神经重排使用。密码框、安全桌面或凭据宿主不读取原文；确认光标前为空时传递 `\x01` 哨兵清空旧上下文。连接时先发送空串探测，旧版引擎拒绝后静默回退 |
| 16 | `OpenImmersive` | 目标前台窗口句柄低 32 位 | 目标焦点窗口句柄低 32 位 | 启动 `Finput.Settings.exe --immersive` 进入全屏深色 A4 信纸沉浸式编辑模式。与 `OpenSettings` 相同，本地管道仅对非 AppContainer 客户端开放 |
| 18 | `SetEditorContext` | 字符串长度（管道）或 1 个 `VT_BSTR`（COM） | 0 | 空串探测，旧引擎拒绝后回退到 15。正文依次为应用标识、前文、后文，字段间用 U+0002 分隔。应用标识为空或 16 位小写十六进制，前后文上限分别为 64 和 16 个 UTF-16 代码单元，总长最多 98。选区内的文字不传递 |
| 19 | `MovePinyinCaret` | 预编辑文本中从 0 开始的 UTF-16 偏移量（0–65535） | 0 | 点击中文拼音或日文假名读音时移动到最近的有效边界，保留完整候选。自动插入的空格不单独占用按键位置 |
| 20 | `UiTheme` | 分片序号（0–64） | 0 | 只读分片返回当前用户的 `profile/active_theme.fpack`（Base64 编码，供 AppContainer 宿主加载自定义主题着色器、Lua 特效与贴图；下标 0 为当前分片，下标 1–3 为总分片数、总字节数与 FNV-1a 内容哈希） |
| 21 | `PrepareRebuild` | 0 | 0 | 仅 COM。检查未完成的输入，空闲时返回当前索引代数（`VT_I4`） |
| 22 | `PublishRebuild` | 调用进程 PID | 准备时的索引代数 | 仅 COM。再次检查输入和代数，忙碌或过期时返回 `HRESULT_FROM_WIN32(ERROR_BUSY)` |

全量 `--apply` 在调用进程中编译到 `profile/.finput-index-<PID>`，引擎只在发布时暂停 Rime 并切换生成文件。切换失败时尝试恢复旧文件，未能恢复的备份保留在暂存目录的 `previous` 子目录。旧版引擎不支持操作 21 时沿用操作 4。

设置页另用仅限 COM 的 `ManageWords`（DISPID 17），参数为配置目录、语言（`zh` / `ja`）、请求，均为 BSTR。引擎验证配置目录后在独立会话中处理：`list` 返回每行 `读音<TAB>词条`；`delete<TAB>读音<TAB>词条` 删除对应的自造记录。两者不读写设置中的手动注册词，也不经输入管道传输词表。

分页请求 `list<TAB>游标` 按读音从游标之后最多检查 64 个读音，首次游标为空。返回首行为下一次游标（空表示结束），后续行是词条；即使本页没有词条，也按游标判断是否继续。`delete_batch<LF>` 后接最多 64 行 `读音<TAB>词条`，同一语言共用一次私有会话。旧引擎仍可使用原单次请求。

修饰键掩码沿用 librime 的定义：1 是 Shift，4 是 Ctrl，`1 << 30` 表示松开。2 是 librime 的 Caps Lock 位，TIP 组件只在按住 Shift+Caps Lock 时把它加到可打印按键上，见下文「Caps Lock 手势」。

### 返回数组

`SetContext` 和 `SetEditorContext` 成功时，COM 返回空值，管道返回 6 个空字符串。输入和选词操作返回一个 `VT_ARRAY | VT_BSTR`，读取方要求至少 6 项。`UiSettings` 也返回 6 项。下标 0 是 `appearance.ini` 的 UTF-16 文本，下标 1 是主题包修改时间和文件大小组成的版本标记（无文件时为 `0`，旧引擎返回空串），其余为空。`EngineChannel` 检测到变化后通过独立管道异步读取 `UiTheme`，仅接收版本仍匹配的结果。读取失败时保留上次成功的外观和主题包，一秒后可重试。

| 下标 | 内容 |
| --- | --- |
| 0 | `"1"` 表示按键已被吞掉，`"0"` 表示没有。`GridKey` 另有 `"grid"`（吞掉并保持网格）和 `"grid-pass"`（不吞但保持网格） |
| 1 | 方案 ID，`finput_ja` 或 `finput_zh` |
| 2 | `ascii_mode` 是否开启，`"1"` 或 `"0"` |
| 3 | 需要上屏的文字 |
| 4 | 显示在光标处的读音 |
| 5 | 高亮候选的序号，其后可以依次追加三段内容，见下 |
| 6 起 | 候选文字。网格展开时是从所在网格页开头算起的一整页 |

下标 5 在一个字符串里依次拼接以下几段，每一段都可以省略：

1. 序号本身。展开网格且有多页时，序号后追加 `/已知页数`，如 `25/3` 表示高亮的候选绝对序号为 25，至少有 3 页。普通网格仅向前探测一页。如果 `EnableCommitCaret` 声明支持光标定位，可能紧接 `^N`（如 `0^1`），表示插入下标 3 的文字后，将光标从文字末尾向左移动 N 个 UTF-16 单元。该标记只用于自动补全的成对符号，不改变候选的序号。可编辑的中文拼音或日文假名读音在序号字段末尾携带 `@N`，N 是下标 4 中的 UTF-16 光标偏移。未携带时，TIP 不接管 Ctrl+左右键和读音点击。中文普通模式由引擎将显示位置映射到原始拼音并在编辑时短暂移动 Rime 光标；日文普通模式与中日文分段模式由 Lua 维护光标偏移和编辑边界，保持 Rime 光标位于末尾以便整串选词。
2. 一个空格，然后每个候选一个字符：`0` 表示无标记，`1` 表示自定义词，`2` 表示学习词，`4` 表示固定词句补全。如果有模型标记，再接一个空格和同样长度的 `0`/`1` 序列。后一序列中的 `1` 表示显示闪电，原有标记序列仍供旧版 TIP 使用。
3. 一个换行，然后是下面三种形式之一：
   - 分段布局（含长句精修模式 Clause Studio）：前段为兼容旧版 TIP 的若干行「类型、单元序号、冒号、文字」（`=` 已锁定或字面量分段、`-` 非当前分段读音单元、`*` 当前分段读音单元，单元序号从 1 开始）；若随后出现单独的 `---` 分隔行，新 TIP 继续解析 `S:<当前段序号>:<行内改读音 0|1>:<zh|ja>`、每段的 `C:<段序号>:<起单元>:<止单元>:<标记 A/L/U/T/P>:<当前文本><TAB><注音>` 以及多页时的 `P:<当前页>:<已知页数>`，按 Rime 是否到达末页指示下一页，驱动 Direct2D 四区精修卡片与右侧翻页圆点指示器。`SegmentHit` 除正整数单元序号外，支持负哨兵动作码：`-(1000+段号)` 聚焦指定段、`-2001`/`-2002` 收缩/扩展当前段右边界并级联重译、`-2003` 切换锁定、`-2004` 整句上屏、`-2005` 确认当前候选并推进。
   - 提示标记：`?` 表示显示「Tab 分段」提示，`??` 表示在它前面再显示「Ctrl+数字选词」和分隔符 `/`。`?-n` 表示数字联想，只显示「Ctrl+数字选词」；展开的候选网格也让普通数字键继续输入。`?-c` 表示不可分段但仍用 `Ctrl+数字` 选词的日文菜单（如纯数字、数字加假名、大写字母或标点），候选数大于 1 时显示「Ctrl+数字选词」。`?-r` 表示 `vv` 触发的行内非转换状态，显示「非转换 · vv退出」／「無変換 · vv解除」，并阻止展开网格里的普通数字键选词，同时允许 `Ctrl+数字` 选词。开启 `finput_ja_direct_select` 时，普通日文菜单不发 `??` 和 `?-c`（改为 `?` 或无提示），TIP 据此直接用数字键选词并允许集成宿主显示候选编号。旧版 TIP 将 `?-n`、`?-c` 和 `?-r` 视为 `?-`。

当下标 5 含 `?-r`、候选为空且下标 4 仅有 `·` 时，该点只用于候选窗占位。TIP 保留引擎的非转换状态和候选窗，结束正文中的 TSF 组合。输入实际字符时，再从当前光标位置开始预编辑，避免空列表项中的文字移到上一行。切换语言、重连或超时恢复时也跳过占位点。普通中点仍是正文。自定义 `Ctrl+数字` 翻页键在有目标页时优先翻页，否则按候选槽位选词。

行内非转换的边界字节 `0x1e` 和 `0x1f` 只用于 Rime 内部输入，不进入上屏、读音和候选字段。活动期间光标停在末尾。退出后，Lua 将原始字节位置映射到可见读音的 UTF-16 偏移，用原有 `@N` 和 `MovePinyinCaret` 处理光标与点击。删除最后一个非转换段时，普通拼音或假名编辑器接管光标。

分段布局由 `finput_segments.lua` 写入属性 `finput_segment_layout`，引擎原样转发。下标 5 的文本格式由 `native/state_wire.hpp` 的 `encodeMenuMeta` / `decodeMenuMeta` 统一编解码；提示文字由 `Tip::request` 生成，语言跟随 `appearance.ini` 的 `japanese_ui`。读音候选通过 TSF `ITfCandidateListUIElementBehavior` 发布，包括在 `TF_TMAE_UIELEMENTENABLEDONLY` 模式下。读音候选在提交时结束。宿主可以接管显示，并调用 `SetSelection`/`Finalize` 选词或 `Abort` 关闭；未接管时，Finput 自绘窗口以当前插入点为锚。

### Caps Lock 手势

TIP 组件在能安装钩子时由焦点所在线程的低级键盘钩子接管 Caps Lock，并在激活、线程／文档焦点变化及按键到达时检查或恢复钩子（当宿主阻塞导致系统静默摘除钩子时自动重装并回退到 TSF 回调）；写入方是 `Tip::capsKey`，读取方是 `finput_words.lua` 的 `fullwidth` 处理器。AppContainer 宿主（任务栏搜索）不能安装该钩子，`Tip::key` 改用 TSF 的按键回调驱动同一状态机。

| 按键 | 条件 | 行为 |
| --- | --- | --- |
| 单独按下 | 中日文模式 | 吞下，保持大小写锁定；松开时向 TIP 的隐藏消息窗口投递切换消息（失败时回退为发送扫描码 `0x3A` 的 F13）来切换方案 |
| 单独按下 | 英文模式 | 吞下，保持大小写锁定；松开时触发同上的切换路径（经由 `LeaveEnglish` 返回当前方案的中日文输入） |
| 按下时 Shift 已按住 | 中日文模式，没有 Ctrl、Alt、Win | 吞下直到松开，开始全角组合键 |
| Caps Lock 已按住，再按下 Shift | 中日文模式，Caps Lock 的按下已被吞掉 | 轻按转为全角组合键，Shift 照常交给 TSF |
| 组合键期间松开 Caps Lock 或 Shift | | 结束组合键；Caps Lock 的松开被吞下，Shift 照常交给 TSF |
| 组合键按住期间 | | `Tip::key` 给不带 Ctrl 的可打印按键（`0x21`–`0x7e`）加上掩码 2 |
| 其他情况 | 如按住 Ctrl、Alt、Win，或英文模式下按住 Shift | 交给系统，Caps Lock 照常切换大小写锁定 |

中日切换键可以在设置里选「Caps Lock」（默认）、「Alt+Shift」或「Ctrl+J」。选了 Alt+Shift 或 Ctrl+J 时，`appearance.ini` 的 `caps_switch=0` 让 `CapsLockGesture::onKey` 一律返回 `Pass`：钩子和 TSF 都不再接管 Caps Lock，全角组合键和长按 Caps Lock 沉浸编辑也随之停用，Caps Lock 恢复为系统的大小写锁定键；且空闲状态下系统大写锁定开启时，中日文模式直接放行可打印按键，由 Windows 输出大写字母（Shift+字母照常输出小写且不触发 Shift 切英文）。选了 Alt+Shift 时，`appearance.ini` 写入 `alt_shift_switch=1`，`AltShiftGesture::onKey` 监听干净的 Alt+Shift 组合（先按任一键均可，期间无 Ctrl、Win 或其他键按下，且在松开首个修饰键时触发；按住 Alt 连续轻按 Shift 可连续切换）：在低级键盘钩子中触发时，TIP 先投递切换消息（走 `F13` 绑定或在英文模式下走 `LeaveEnglish`），再以带 `FALT` 标记的 `SendInput` 注入未分配虚拟键 `0xE8` 按下／抬起与当前松开的修饰键抬起，以阻止 Windows 自带 `Left Alt+Shift` 语言切换和窗口菜单栏激活，同时不干扰 `Alt+Shift+Tab`、`Alt+Shift+Space` 等其他组合快捷键；在无法安装钩子的 AppContainer 宿主中，由 `Tip::key` 在 TSF 按键回调里驱动同一状态机。使用 Ctrl+J 或自定义快捷键时，TIP 依据 `[key_bindings]` 的 `language` 认领按键，优先发送 `SetLanguage` 或 `LeaveEnglish`，避免被组词处理器截获。钩子在每次 Caps Lock、Alt 和 Shift 事件上都不读配置文件，用的是每次 `Tip::ui()` 读取、焦点变化与按键回调同步刷新的副本；若钩子在设置异步保存期间用旧副本误吞了一次 Caps Lock 轻按，`handleCapsTap` 刷新配置后会补发一次 Caps Lock 切换，不会丢失按键。

Caps Lock 由 `Tip::capsLockKey` 按虚拟键或扫描码 `0x3A` 识别。日文键盘布局下，按住 Shift 时这个键被报成 `VK 0xF0` 而不是 `VK_CAPITAL`，此时松开 Caps Lock 可能没有对应的事件，所以松开 Shift 也会结束组合键。若松开事件随后到达，钩子仍会吞下它，避免把只有松开、没有按下的 Caps Lock 交给其他程序。下一次 Caps Lock 按下会清除这条等待记录。

在 Excel 中，即使低级键盘钩子已安装，Caps Lock 也可能直接到达 TSF。此时和任务栏搜索一样，`OnTestKeyDown` 按手势状态判断是否接管，`OnKeyDown` 记录按下，松开时触发切换。Windows 在这条路径上已改变大小写锁定状态，因此 `CapsLockGesture::restore` 会补发一对有标记的 Caps Lock 按键。钩子放行这对按键，让 Windows 恢复原来的锁定状态，TSF 再将其吞下，避免重复切换输入法。

`fullwidth` 在两个方案里都紧跟 `ascii_composer`：先让 librime 看到这个按键，取消它对「轻按 Shift」的判断，再上屏全角字符，有待上屏的读音则先提交当前候选。带 Ctrl 的按键不加掩码 2，librime 看到的与平时完全一样。上屏的全角字符不经过 Rime 的输入，`finput_words.lua` 用它隔开前后的词，两者不会被连成一个学习的词组。

Windows 日语键盘布局的假名锁定（`VK_KANA`）可能把字母键直接映射成半角片假名。`Tip::key` 只在用于解读按键的键盘状态副本中忽略它，不改变系统锁定状态。假名锁定开启时，英文模式会直接上屏对应的拉丁字符。选择 Ctrl+J 且 Caps Lock 开启时，空闲的中日文模式也会直接写入按 Caps Lock 和 Shift 计算出的字符，避免应用再次按日语布局翻译同一个按键。

英文模式下，TIP 会接收带 Shift 的按键，让 librime 区分组合键和单独轻按 Shift。宿主可能在预检接收按键后不再生成 `WM_CHAR`，所以当 librime 未处理带 Shift 的半角可打印字符时，TIP 会直接上屏；带 Ctrl、Alt 或 Win 的快捷键不走这条路径。

开启自动补全成对符号时，TIP 根据 `appearance.ini` 的 `[ui]` 段 `auto_pair_symbols`（`0` 关闭、`1` 开启）接收英文左括号及引号，插入半角配对符号并在同一次 TSF 编辑中定位光标；不弹候选窗。不读取英文上下文给引擎。单引号只在能确认它不紧跟字母、数字或下划线时配对。中日文由 schema 的 `finput/auto_pair_symbols` 在直接输入或确认候选时处理。终端进程（如 `WindowsTerminal.exe`、`OpenConsole.exe`、`conhost.exe`、`mintty.exe` 等）跳过 `EnableCommitCaret` 能力协商与英文自动配对，避免终端无法通过 TSF 回退光标导致落位到右符号之后。

### 语音听写

引擎在听写开始时读取 `appearance.ini` 的 `[voice]` 段，包括 `output_mode`（`live`、`segment` 或 `final`，缺省或无效值按 `segment` 处理）、`post_process`（默认开启，控制片段定稿时的去口癖、增强 ITN 及个人词库／IT 词库同音纠偏）与 `commands`（默认开启，控制独立短句语音微指令：`换行`/`改行`、`撤回上一句`/`取り消し`、`清空本次`/`やり直し`）。

跟随输入模式时，引擎优先读取录音目标线程的 `Finput.ProfileSwitch` 窗口属性 `Finput.InputLanguage`（中日文 LANGID）。旧组件没有该属性时使用引擎最近记录的语言。实时草稿按最长 4.8 秒的音频块预览，定稿时按完整语音段重新识别。

实时模式使用 `native/voice_draft.hpp` 定义的 `WM_COPYDATA` 消息。引擎向原焦点线程的 `Finput.ProfileSwitch` 窗口发送开始、修订、定稿或丢弃请求。消息携带听写序号、焦点窗口句柄和 UTF-16 文字。TIP 在原 TSF 组合范围内更新草稿。首次组字不可用时，引擎在语音悬浮窗显示草稿，片段定稿后通过原有的输入路径上屏。撤回或清空已上屏文字时，`EraseSuffix` 请求要求 TIP 核对光标前的原文并一次性删除。文字不匹配、接口不可用或结果不确定时停止并提示用户检查已输入的文字，不模拟退格。

## 2. C++ 与 Lua 之间

两边都通过 librime 会话交换状态：C++ 用 `RimeApi`，Lua 用 `ctx`。属性属于会话，随会话销毁。

### 属性

| 名称 | 写入方 | 读取方 | 取值 |
| --- | --- | --- | --- |
| `finput_ja_conversion` | `finput_japanese.lua` | 同左、`finput_associate.lua`、`finput_emoji.lua` | 处于日文轮选或变换状态时等于当前输入，否则为空 |
| `finput_ja_preview_candidate` | `engine.hpp` | `finput_japanese.lua` | 在展开网格移动高亮后写入 `1`，让普通日文读音在光标处预览所选候选；仅展开网格不触发 |
| `finput_ja_katakana` | `finput_japanese.lua` | 同左 | Ctrl+K 切到片假名时等于当前输入，否则为空 |
| `finput_ja_hiragana` | `finput_japanese.lua` | 同左 | 含大写字母时 Ctrl+K 切到平假名时等于当前输入，否则为空 |
| `finput_ja_alphabet` | `finput_japanese.lua` | 同左 | Ctrl+K 主动切到字母候选时等于当前输入，否则为空 |
| `finput_zh_alphabet` | `finput_zh_mixed.lua`（由 `finput_segments.lua` 触发） | `finput_zh_mixed.lua`（由 `finput_english.lua` 输出） | 中文按 Ctrl+K 切到原样字母时等于当前输入，否则为空；继续输入、退格或进入分段时清空 |
| `finput_ja_caret` | `finput_japanese.lua` | `engine.hpp` | 普通日文假名读音可编辑时为 `<UTF-16偏移>\t<预期预编辑文本>`，引擎核对预编辑一致后写入 `@N` |
| `finput_ja_caret_state` | `finput_japanese.lua` | 同左 | 普通日文读音内部编辑状态 `<原始字节偏移>:<0|1>:<原始输入>`，用于在中间输入未完罗马字时避免与后文融合 |
| `finput_decimal_width` | `finput_japanese.lua`、`finput_numeric.lua` | `finput_japanese.lua` | 小数点按键后保留的已选数字宽度（`half` 或 `full`），让 `3.` 继续输入为 `3.14` 时仍按所选宽度预览；新组合开始时清空 |
| `finput_zh_completion_editing` | `engine.hpp` | `finput_completion.lua` | 中文读音光标移到中间时置为 `1`，回到末尾时清空 |
| `finput_ja_click` | `engine.hpp` | `finput_japanese.lua` | 普通日文读音下，`MovePinyinCaret` 通过合成的 F23 事件传递点击偏移，事件处理后清空 |
| `finput_segment_layout` | `finput_segments.lua` | `engine.hpp`、`finput_japanese.lua`、`finput_emoji.lua`、`finput_associate.lua` | 上文的分段布局，空字符串表示没有在分段 |
| `finput_segment_caret` | `finput_segments.lua` | `engine.hpp` | 中日文分段预编辑文本中的 UTF-16 光标偏移，计入已确认的文字，忽略候选窗音节间的间距 |
| `finput_segment_click` | `engine.hpp` | `finput_segments.lua` | 中日文分段时，`MovePinyinCaret` 通过合成的 F23 事件传递点击偏移，事件处理后清空 |
| `finput_segment_code` | `finput_segments.lua` | `finput_words.lua` | 当前分段的原始罗马字或拼音 |
| `finput_segment_preferred` | `finput_segments.lua` | `finput_segments.lua`、`finput_zh_lm.lua` | 中文混合简拼或纠错候选中与当前段对齐的整句用词。前文改选、边界不匹配或退出分段时清空。按原始拼音查询其他候选，确认纠错后才按修正读音学习 |
| `finput_segment_reading` | `finput_segments.lua` | 无，仅供排查 | 当前分段的假名或音节 |
| `finput_segment_hit` | `engine.hpp` | `finput_segments.lua` | 被点击的单元序号，只在送出 F24 之前临时写入 |
| `finput_grid_page` | `engine.hpp`、`finput_words.lua` | `finput_japanese.lua`、`finput_words.lua`、`engine.hpp` | 网格每页的候选数。在网格中翻页或处理 Ctrl+D 后，Lua 写入哨兵值 `paged`，引擎读到后保持网格展开并把它清空。普通候选窗处理 Ctrl+D 时不写入该属性 |
| `finput_replace_seq` | `engine.hpp` | `finput_words.lua` | 以参数 1 取消时记录新的取消序号，普通取消清空。与读音、时间和中断记录共同判断是否撤销上次学习。 |
| `finput_cancel_seq` | `engine.hpp`（处理 `Cancel` 时递增） | `finput_symbols.lua`、`finput_context.lua`、`finput_words.lua` | 焦点离开或组合被取消时的序列号，用于清空数字后标点态、候选重排上下文和相邻词学习状态 |
| `finput_surrounding_context` | `engine.hpp`（处理 `SetContext` 或 `SetEditorContext` 时写入，在 `Cancel`、切换方案或提交后清空） | `finput_context.lua` | TIP 通过 TSF 读取的光标前宿主文档上下文（最多 64 字）；值为 `\x01` 表示确认光标前为空（如文首或密码框），覆盖引擎内部缓存 |
| `finput_right_context` | `engine.hpp` | `finput_context.lua` | 当前组合的后文，提交、取消、切换语言或收到旧协议前文时清空 |
| `finput_application` | `engine.hpp` | `finput_words.lua`、`finput_context.lua` | 宿主程序文件名转小写后计算的 64 位标识。为空时仅使用全局偏好。同名程序共用标识，可通过猜测程序名匹配 |
| `finput_commit_caret_supported` | `engine.hpp` | `finput_words.lua` | 文本服务声明支持上屏后定位光标时为 `1`；未声明的连接保留普通符号行为 |
| `finput_commit_pair` | `finput_words.lua` | `engine.hpp`（读取后清空） | 确认左符号时写入「左符号、制表符、右符号」；只有左符号与原本的上屏文字末尾匹配时，引擎才追加右符号并生成 `^N` |
| `finput_interruptions` | `finput_words.lua`（直出字母、标点/小数点、全角手势或 `commit_literal` 时递增） | `finput_words.lua` | 按会话隔离的中断计数器，防止不同应用会话间的组词配对互相干扰 |
| `finput_user_appearance` | `finput_user.lua` | `engine.hpp`（读取后清空） | 单文件用户脚本请求异步切换或恢复主题/模式/特效的制表符分隔键值（`theme=`、`mode=`、`effect=`，各值限于 `[A-Za-z0-9._-]{1,64}`；另支持 `ephemeral=1` 仅更新运行时外观而不改写 `finput_settings.json`，以及 `restore=1` 按 `finput_settings.json` 恢复全局外观），由引擎后台串行队列无窗口调用 `Finput.Settings.exe` |

### 选项与配置

| 名称 | 写入方 | 读取方 | 说明 |
| --- | --- | --- | --- |
| 选项 `finput_hide_emoji` | `engine.hpp`，读音开始时取自 `appearance.ini` 的 `emoji` | `finput_emoji.lua` | 为真时不显示 Emoji 候选 |
| 选项 `finput_zh_correction` | `finput_words.lua`（读取 `finput/zh_correction`，缺省开启） | `finput_zh_correction.lua` | 是否使用本地中文模型筛选拼音纠错候选 |
| 选项 `finput_ja_correction` | `finput_words.lua`（读取 `finput/ja_correction`，缺省开启） | `finput_ja_correction.lua` | 是否使用共享键盘错误模型、日语词格和 S9 模型提供罗马字敲键纠错候选 |
| 选项 `finput_ja_direct_select` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省关闭） | `finput_japanese.lua`、`finput_segments.lua`、`finput_numeric.lua`、`engine.hpp` | 是否启用日文空格直接上屏与数字键直接选词（默认关闭，开启后行为与中文一致；不新增 IPC 字段） |
| 选项 `finput_vv_raw_mode` | `Profile.BuildYaml` 下 `common:` 的 `finput/vv_raw_mode`，由 `finput_words.lua` 初始化 | `finput_raw.lua` | 中日文共用，默认开启。关闭后不再识别新的 `vv` 入口，已有非转换段仍可编辑和退出。 |
| 选项 `finput_continuous_punctuation` | `Profile.BuildYaml` 下 `common:` 的 `finput/continuous_punctuation`，由 `finput_words.lua` 初始化 | `finput_punctuation.lua` | 中日文共用：保留标点并整段转换；默认开启，不新增 IPC 字段 |
| 选项 `finput_direct_symbols` | `Profile.BuildYaml` 在 `chinese:`、`japanese:` 分别写入 `finput/direct_symbols`，由 `finput_words.lua` 初始化 | `finput_symbols.lua` | 中文默认开启，日文默认关闭。直接提交单键符号首选，不记录为手动选择，支持配对补全。 |
| 选项 `finput_auto_pair_symbols` | `Profile.BuildYaml` 下 `common:` 的 `finput/auto_pair_symbols`，由 `finput_words.lua` 初始化 | `finput_words.lua` | 中日文共用：确认左括号或左引号时补全对应的右符号并定位光标，兼容直接输入；默认关闭 |
| 选项 `finput_rerank` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省取内置默认值） | `finput_zh_lm.lua`、`finput_ja_lm.lua` | 是否启用候选智能排序，设置窗口为中日文写入同一个默认值 |
| 选项 `finput_associate` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省取内置默认值） | `finput_associate.lua` | 是否显示日期、时间和常用符号联想候选 |
| 选项 `finput_english_mixed` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省开启） | `finput_english.lua`、`finput_zh_correction.lua`、`finput_ja_correction.lua` | 是否在中日文模式下对常见小写英文词提供无切换英文混输候选 |
| 选项 `finput_completion` | `finput_words.lua`（读取 `finput/completion`，缺省开启） | `finput_completion.lua` | 是否在原首选之后显示随包收录的完整词句 |
| 选项 `finput_numeric` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省取内置默认值） | `finput_numeric.lua` | 与 `finput_associate` 同时开启时，暂留数字组合，提供算术和日期联想 |
| 选项 `finput_uppercase_conversion` | `finput_words.lua`（按 `finput/*` 具名配置初始化，缺省取内置默认值） | `finput_words.lua` | 控制中文模式下空闲状态按 Shift+字母是否进入变换候选（默认开启；中文已在组合中时始终并入当前读音；日文模式下无论句首还是组合中，大写字母始终进入变换） |
| 配置 `finput_page/prev`、`finput_page/next` | `Profile.BuildYaml` | `finput_words.lua`、`finput_segments.lua` | 翻页键，默认是 `bracketleft` 和 `bracketright`，按键名沿用 librime 的写法 |
| 配置 `finput_words/<读音>` | `Profile.BuildYaml` | `finput_words.lua` | 设置窗口里的自定义词，按读音分组 |
| 配置 `finput_word_versions/<读音>` | `Profile.BuildYaml` | `finput_words.lua` | 与上一个列表逐项对应的版本号 |
| 配置 `finput/rerank`、`finput/associate`、`finput/numeric` | `Profile.BuildYaml` | `finput_words.lua` | 位于 `common:` 下，以具名配置写入中日文共享功能的默认开关 |
| 配置 `finput/ja_direct_select` | `Profile.BuildYaml` | `finput_words.lua` | 位于 `japanese:` 下，以具名配置写入日文空格上屏与数字选词的默认开关 |
| 配置 `key_binder/bindings` | `Profile.BuildYaml` | librime、`finput_segments.lua` | 仅绑定当前启用的切换键：Caps Lock 和 Alt+Shift 模式绑定 `accept: F13`，Ctrl+J 或自定义模式替换为对应的 Rime 键名（不再保留 F13），Lua 用此绑定识别切换事件 |
| 配置 `menu/page_size`、`ascii_composer/switch_key/*`、`speller/algebra` | `Profile.BuildYaml` | librime 内置组件 | 每页候选数、Shift 切英文、中文模糊音 |

这些配置写在 `profile/finput_options.yaml`，由两个方案的 `__patch` 引入。

### 候选上的约定

Lua 生成的候选用 `type` 和 `comment` 两个字段传递控制信息：

| 字段 | 取值 | 含义 |
| --- | --- | --- |
| `type` | `finput_word` | 来自学习记录或设置的自定义词 |
| | `finput_initials:<完整读音>` | 中文简拼、混合拼音、末音节前缀、模糊音或容错拼写匹配到的自定义词或学习词；提交、删除和基础词库判定都使用完整读音 |
| | `finput_reading:<完整读音>` | 中文全拼别名（如带分词符 `'` 或旧版非规范读音记录）匹配到的新造词，按完整读音处理且不触发简拼碰撞降权 |
| | `finput_piece` | 分段模式下的分段候选，`quality` 为 20000 |
| | `finput_sentence`、`kana` | 整句模型的转换结果、假名原文 |
| | `finput_digit` | 日文数字的各种写法 |
| | `finput_alphabet` | 主动字母转换、中日文英母语大写混输（支持多段连续混排如 `woshiFNSTdepanjie` → `我是FNST的潘捷`、`1gatsuhiraharasangaFNSTnihoumonsurutokini` → `1月平原さんがFNSTに訪問するときに`、`watashihaFinputwotsukau` → `私はFinputを使う`、`USBmemori` → `USBメモリ`、`seiseiAI` → `生成AI`）或缩写回退中的原样输入及全半角、大小写形式 |
| | `finput_associate` | 动态联想的日期、时间、算术结果或中文常用符号，不参与学习 |
| | `finput_circled` | 联想的带圈数字（⓪–⑳），以初始权重参与排序并像普通候选一样参与学习，关闭 `finput_associate` 时隐藏 |
| `comment` | `finput_user_word` | 分段拼出或在设置中添加且基础词库未收录的新词，候选窗显示圆点 |
| | `finput_learned_word` | 直接选中的候选（含自动整句）、自动学习的相邻词组合，或基础词库已有的自定义词，供排序和 Ctrl+D 使用，本身不显示标记 |
| | `finput_promoted_word` | 比同一输入片段的未学习基础顺序更靠前的学习词，包括学习后才出现在简拼下的词，候选窗显示上箭头，genuine 候选保留 `finput_learned_word` |
| | `finput_model_word/<原注释>` | 中日文重排改变首选时，仅新首选显示闪电。拼写纠错候选独立使用同一标记。原候选仍用于上屏和学习 |
| | `finput_completion` | 固定词句补全候选，候选窗显示补全标记，提交时跳过短读音学习 |
| | `finput_correction:<正确读音>` | 中日文敲键纠错候选保留的原始注释。显示时复用 `finput_model_word/` 标记，提交时按正确读音学习 |
| | `finput_numeric` | 来自数字组合，包括原输入；引擎为这组候选传递 `?-n` 提示 |
| | 空 | 普通候选 |

其余 `type`（`phrase`、`user_phrase`、`sentence`）来自 librime 自己的翻译器。

## 3. 文件

路径都相对于安装目录。

| 文件 | 写入方 | 读取方 | 内容 |
| --- | --- | --- | --- |
| `profile/finput_settings.json` | `Profile.Save` | `Profile.Load` | 设置窗口的全部选项。`CustomHotkey`（可选，默认空串）支持仅通过配置文件将中日切换键覆盖为任意 `Ctrl+<键>`、`Ctrl+Shift+<字母>`、`F1–F12` 或 `Ctrl+F1–F12`（如 `Ctrl+;`、`Ctrl+Space`、`Ctrl+Shift+J`、`F8`），生效时禁用 Caps Lock/Alt+Shift 手势并同步写入 `appearance.ini` 的 `language=` 与 `finput_options.yaml` 的 `key_binder/bindings`；`VoiceHoldKey` 支持 `Right/Left Alt`、`Right/Left Ctrl`、`Scroll Lock`、`Pause`、`Insert`、`F1–F12`、`None`；`VoiceToggleKey` 支持 `F1–F12` 及含 `Ctrl`/`Alt` 的 `Space`/`A–Z`/`0–9`/`F1–F12` 组合键与 `None`；当上述项为非预设值时，设置窗口下拉框会动态附加并选中当前值，改回内置预设后自动恢复默认列表。`ColorSeed` 和 `EffectSeed` 分别控制随机主色调和四季特效，0 表示固定，正数为随机种子。再次点击随机按钮会更换该项的种子。 |
| `profile/finput_options.yaml` | `Profile.BuildYaml` | librime | 上文列出的 Rime 配置 |
| `profile/appearance.ini` | `Preferences.WriteAppearance` | TIP 组件（AppContainer 中经 `UiSettings` 读取）、`engine.hpp` | `[ui]` 段保存主题、配色、字体、字号（`font_size`，单位 pt，有效值为 9–20，默认 12）、排版、`japanese_ui`、`emoji`、`sakura_effect`（花吹雪，默认 `0` 关闭，`1` 开启，开启时优先于圣诞特效）、`firefly_effect`（流萤，默认 `0` 关闭，`1` 开启，开启时优先于圣诞特效）、`ginkgo_effect`（银杏雨，深色主题叠加秋月，默认 `0` 关闭，`1` 开启，开启时优先于圣诞特效，四种特效互斥）和 `christmas_effect`（`0` 关闭、`1` 开启、`2` 默认自动——在本地时间 12 月 24 日平安夜至 26 日圣诞节次日自动开启，任意主题通用）。`caps_switch` 在切换键为 Caps Lock 时为 `1`、选了 Alt+Shift 或 Ctrl+J 时为 `0`，新旧 TIP 都按它决定是否接管 Caps Lock；`alt_shift_switch` 在切换键为 Alt+Shift 时为 `1`，其余为 `0`。`[key_bindings]` 段的 `language` 写入当前 Ctrl+J 或 `CustomHotkey` 的 Rime 键名，使用 Caps Lock 或 Alt+Shift 时为空。`LuaHotkeys` 为以空白分隔的组合键列表，生成多行 `lua=` 供 TIP 在中日文模式转发给 `on_key`。语言切换优先。随机模式按本地整点轮换，`[ui]` 中的 `color_seed` 和 `effect_seed` 分别用于从六种内置配色和四种特效中选取，连续两小时不重复。启用随机主色调时，`[hour_color_0]` 至 `[hour_color_5]` 按绿、靛蓝、藤紫、樱粉、琥珀、墨色的顺序保存各色板。可选主题插件不参与随机轮换。插件通过 `options` 声明双击绑定，选项存于 `finput_settings.json` 的 `ThemeOptions[插件 ID][选项键]`。运行包 `active_theme.fpack` 用 `theme.double_click_left` 和 `theme.double_click_right` 指明绑定的选项键。候选窗调用 `--theme-gesture <插件 ID> left|right` 后，设置程序核对当前主题和按键，更新选项和运行包。色板变化时同步更新 `appearance.ini` 的深浅色值、渐变和光效色调。`[app_input_modes]` 段每行保存一条 `zh`、`ja` 或 `en` 到程序文件名的对应关系，例如 `en=WindowsTerminal.exe`，按文件名忽略大小写匹配。`[immersive]` 段保存沉浸式编辑开关（`enabled`，默认 `1`）、信纸字体（`font`，默认 `Noto Serif SC`）与字号（`font_size`，单位 pt，有效值 14–40，默认 22） |
| `profile/active_theme.fpack` | `ThemeManager.WriteActivePack` | TIP 组件（AppContainer 中经 `UiTheme` 读取）、`voice_overlay.hpp`、`FinputTheme.dll` | 当前激活主题与叠加特效的紧凑二进制打包（`FPTK` v1），内含色板、样式、插件选项、`.fshader` 着色器源码、沙箱化 `overlay.lua` 脚本、PNG 贴图及整点随机子包；总上限 1 MB |
| `profile/finput-index-v2.sha256` | `IndexCache.Deploy` | `IndexCache.Deploy` | 三行：需要全量部署的输入摘要、`finput_options.yaml` 摘要、构建产物摘要 |
| `profile/deployment.pending` | `Profile.Save` | `IndexCache.Deploy`、`SettingsWindow` | 存在时表示还有一次部署没有成功 |
| `profile/finput_deleted_words.log` | `finput_words.lua` | `Profile.Load`、`Profile.Save` | 每行是「版本号、语言、读音、词」，以制表符分隔 |
| `profile/finput_words.userdb` | `finput_words.lua` | `finput_words.lua` | 学习到的词，见下 |
| `profile/lua/finput_user_custom.lua` | 用户（可选） | `finput_user.lua`、`finput_associate.lua`、`finput_memory.lua` | 单文件用户 Lua 扩展（`snippets`、`commands`、`app_themes`、`app_options`、`punct`/`app_punct`、`blocklist`、`pangu`、`config`、`prefixes`、`on_key`、`on_commit`、`on_segment`、`on_translate`、`on_filter`、`filter_stream`），经 `pcall` 隔离加载，不存在时零开销跳过，升级与默认卸载时保留 |
| `data/lua/finput_kana.lua`（源码 `lua/finput_kana.lua`） | 手工维护 | `finput_japanese.lua`、`tools/BuildJapaneseDictionary.cs` | 假名与罗马字的对应表，运行时加载，构建词典时按数据文件解析 |
| `data/finput-zh-v1.safetensors` | `Prepare-ChineseModel.ps1` | `zh_lm.hpp` | 中文 6×256 字级神经模型，用于整句搜索和上下文评分（int8 量化） |
| `data/finput-zh-rerank-v1.safetensors` | `Prepare-ChineseModel.ps1` | `zh_lm.hpp` | 中文 8×448 字级神经模型，用于精排入围候选（int8 量化） |
| `data/finput-ja-s9.bin` | `Prepare-JapaneseReranker.ps1` | `ja_lm.cpp` | 日文候选重排使用的 Shuntelligence S9 权重 |
| `voice/active.txt` | `VoiceAssets` | `voice_asr.hpp` | 当前语音资源版本 ID，由 32 个小写十六进制字符和末尾换行组成；没有该文件表示未启用任何语音资源版本 |
| `voice/packages/<ID>/version.txt` | `VoiceAssets` | `voice_asr.hpp` | 运行库版本，后接换行；引擎在加载该目录的资源和 DLL 时保持文件打开，避免正在使用的版本被清理 |

`finput_ja_lm.lua` 通过 `FINPUT_JA_LM_HOST` 加载 `FinputEngine.exe` 导出的 `luaopen_finput_ja_lm`。进程在后台加载 S9 权重，并用 `finput-ja-v1.bin` 中的 Mozc 词条和连接成本为已有候选计算路径得分（`score`）；`score` 在复用同一重打分词格时还零额外前向传播返回全局最优路径文字与成本 `(costs, best_text, best_cost)`，当最优路径明显优于首选且未进入首阶段候选时注入带闪电标记的整句候选。该模块还导出 `lattice_ready()` 与 `sentence()`，让 `finput_sentence.lua` 直接复用同一份只读 `finput-ja-v1.bin` 内存映射进行整句解码（不可用时回退至 Lua 读取文件）。

`engine.hpp` 在初始化 `FinputEngine.exe` 时设置环境变量 `FINPUT_ZH_LM_HOST` 指向当前可执行文件的 ASCII 相对路径（如 `.\FinputEngine.exe`），供 `finput_zh_lm.lua` 和 `finput_zh_index.lua` 通过 `package.loadlib` 加载 `luaopen_finput_zh_lm`。该模块导出 `ready()`、`score(context, candidates)`、`rerank_ready()`、`rerank(context, candidates)`、`decode(context, num_syllables, edges, options)`、`decode_mixed(context, num_syllables, edges, options)`、`index_has(...)` 与 `index_exact(...)`：`decode` / `decode_mixed` 使用 6×256 模型并在 C++ 中维护跨按键复用的 KV-cache 前缀树，在多切分拼音词图上执行增量神经束搜索并附带句末完整性惩罚；`rerank` 使用 8×448 模型在共享前缀 KV-cache 上对入围候选批量精排。测试可通过设置 `FINPUT_ZH_LM_SYNC=1` 让模型同步加载。

`finput_words.userdb` 的键是 `finput_zh/` 或 `finput_ja/` 加上读音（包含中日文英母语混输的大写读音，如 `FNSTnohandesu`、`woshiFNSTdepanjie`），值是以换行分隔的词：以制表符 `\t` 开头的词来自分段组词（显示新词圆点并进入设置词库管理），以换页符 `\f` 开头的词来自多次连续提交自动拼接的短语（按学习词处理、不显示新词圆点，但在日文查表时绕过旧模型过滤）。旧版中文记录未区分分段组词和直接选词，未带前缀的历史记录按普通选词学习处理。在键后面再加「斜杠和词」、值为 `deleted` 的条目是墓碑，表示 librime 自带学习库中该词的词频已经恢复。中文简拼通过反查汉字读音确定音节边界，索引只存在内存中，不写入独立的简拼学习记录。
