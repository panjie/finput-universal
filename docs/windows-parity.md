# Windows 输入算法一致性审计

2026-12-31，参考 Windows 仓库 `2cf0e2cf18a4b64ee5de753a8eaec2bbb5306787`。本次在 Linux 上分别加载 Windows 和 Linux 两套 Lua，固定使用同一个 Linux 原生引擎、librime、词典、配置和模型。这样可以定位脚本造成的差异。Windows 原生二进制、TSF 和应用输入框没有运行。

## 纠错交互

Windows 的 `tests/engine/chinese.cpp::checkCorrection` 要求保留正常首选，首屏只增加一个有标记的纠错项，其余候选顺序不变。Linux 提交 `9288276` 曾允许部分换位和漏键修复直接成为首选，违反了这一约定。现已将 [中文纠错脚本](../resources/lua/finput_zh_correction.lua) 恢复到 Windows 版本。

- [回归测试](../tests/quality/ranking.cpp) 对比开关两种状态的完整候选列表，验证纠错标记、正确读音及选中后的提交文本。覆盖 `najiazhong` 的「哪几种／哪幾種」和 `shuruaf` 的「输入法」，另有四个不应加纠错项的用例。
- 开启重排时，开发集 `rg-34` 到 `rg-40` 的目标名次按原版恢复为 3、2、2、3、3、3、3。原有十条错拼目标全部进入前五。验证集的 36 条换位或漏键中，目标进入前五的有 11 条。该指标统计目标文本，可能来自正常输入路径，不能直接当作纠错触发率。
- `ranking.py` 新增错拼目标前五统计，保留首选和前 30 以便复查历史记录。原版默认每页 5 项，Linux 默认 7 项，前五是统一的比较范围。Linux 原有分页与表情默认值未调整，回放统一隐藏表情、关闭学习。

## 对照结果

开发集 2,109 条逐条比较实际首选文本和目标在前 30 的名次。关闭重排时两项均完全一致。下表为开启重排的差异，计数列之间可能重叠。

| 语料 | 数量 | 首选文本不同 | 目标名次改善 | 目标降位或丢失 |
|---|---:|---:|---:|---:|
| 排序及中文精选 | 109 | 0 | 0 | 0 |
| 中文 | 1000 | 2 | 38 | 0 |
| 日文 | 1000 | 9 | 27 | 0 |

保留以下 Linux 差异，不再扩大算法调整范围。

- `finput_zh_lm.lua` 扩充混拼匹配及整句备选。中文新增 38 条前 30 命中。`mn-06` 首选由「请稍等一些」变为「请稍等一下」。`mn-127` 两版都未找到「把我拉进工作群吧」，错误首选也有变化。
- `finput_ja_lm.lua` 在部分读音上放宽次选筛选，恢复 20 条整句目标。`finput_japanese.lua`、`finput_punctuation.lua` 与排序模块一起在拼接标点前对首个文节重排，7 条目标升至首选，其中 1 条原先未进前 30。另 2 条首选变化属于语料允许的写法。

## 源码、数据与平台边界

- 两份方案、四个词库构建器、共享词表和日文表达、S9 头文件、中文基础与重排权重和日文 S9 权重通过校验。三份权重的 SHA-256 与 Windows 准备脚本一致。`finput-ja-v1.bin` 和编译后的 Rime 索引由 Linux 构建，两组回放共用，未与 Windows 安装产物逐字节比较。
- 逐项查看 `native/zh_lm.hpp`、`native/ja_lm.cpp` 和 `core/model/` 的差异，主要涉及文件映射、缓存内存分配、路径、Lua 接口、加载与释放。未发现评分公式或解码参数改写。此项为源码审查，浮点输出和运行时延迟仍需双平台实测。
- 两边均有 35 个 Lua 模块。其他适配包括资源路径、Lua 5.5 循环变量、模型动态加载和 Linux 删除词条计数。Windows 前端可传 16 个右文字符，Linux 快照最多取 6 个，当前共享 `finput_context.following` 最多使用 6 个。语料回放不能验证应用是否正确提供光标上下文。
- Windows 按小写进程文件名（例如 `code.exe`）的 UTF-16 码元生成应用学习 ID。Linux 之前哈希去掉扩展名的 `code`，导致 Windows 导入的应用规则和已迁移的应用学习项无法匹配。现在 Linux 同时提供 Windows 兼容 ID 与旧 Linux ID。Lua 应用规则按文件名归一化，可使用路径、裸程序名、.desktop 或 .exe。学习时按各自时间衰减后合并两个标识的分数，保留原有 6 分上限，选词后只保存兼容 ID。Linux 对 ASCII 程序名大小写不敏感，并按 UTF-16 码元处理非 ASCII 字符。依赖 Windows 系统区域设置的非 ASCII 大小写转换可能需要显式映射。桌面 ID 与 Windows 程序文件名不同的平台应用也需显式映射。
- 本次没有评估跨平台长期学习、输入时延或应用最终接收文本。后续实机复核应固定设置和初始用户词库，记录系统版 librime、模型摘要、上下文和逐键候选，分别比较默认选择、选中纠错项和重新启动后的学习结果。

## 复现

需要完整资源构建及包含上述提交的本地 Windows Git 仓库。运行以下命令不会切换 Windows 工作树。

```bash
cmake --build build/desktop --parallel 4
ctest --test-dir build/desktop -R '^(ranking|sentences|learning|segmentation)$' --output-on-failure
python tests/quality/windows_parity.py ../finput --jobs 4
```

脚本用 `git show` 读取固定版本，将参考 Lua 写入临时目录，只对两处 Lua 5.5 只读循环变量做兼容处理。每个分片独立使用空配置和临时用户目录。差异明细保存在 `build/desktop/parity-<语料>-<模式>.tsv`，0 表示前 30 未命中。脚本报告差异，不把有意保留的差异视为测试失败。只回放开发集，未读取新盲测集的答案。

## 跨平台学习记录回放

`python tests/quality/windows_parity.py ../finput --learning-only` 用本机 Lua 对照固定 Windows 提交和当前构建中的 finput_memory.lua。使用相同配置和模拟时间，连续 90 天交替读写两种实现生成的记录，比较序列化结果和 0、4、14、30、60、180 天后的分值、排序权重及过期判定。另检查旧 Linux 应用记录衰减和迁移后的 Windows 可读性。完整一致性命令也包含此检查。它验证 Lua 层的记录兼容性，Windows 原生应用和真实跨设备词库仍需单独验收。
