# Linux 完整词库与模型

## 已有 Windows 版数据

直接指定已准备好的 data 目录即可，不需要 .NET SDK。至少要有 finput_zh_zi.dict.yaml、finput_zh_wanxiang.dict.yaml、finput_japanese.dict.yaml 和 finput-ja-v1.bin。若有三份权重、预测索引、日文符号表与补全分类，构建时会一并导入。三份权重必须匹配原版锁定的 SHA-256。不要直接复制 Windows 的 build 索引或正在写入的用户数据库。

```bash
./scripts/build.sh -DFINPUT_FULL_DATA=/absolute/path/to/Finput/data
FINPUT_DATA="$PWD/build/data" FINPUT_PROFILE="$PWD/build/check-profile" ./build/finput-cli --models
```

四项均为 1 表示中文基础模型、中文重排、日文整句词典和 S9 均已就绪。缺失任一项时检查命令返回 2，普通输入仍可回退。使用 `./scripts/build.sh -DFINPUT_FULL_DATA=` 切换回默认数据。CMake 会记住已选择的目录。

## 从固定来源构建

原版 C# 工具位于 tools/builders。需要 .NET SDK 8 或更新版本，Arch 的包名为 dotnet-sdk。仅安装运行时无法编译这些工具。构建脚本在临时目录创建无外部包依赖的项目，生成万象词库与拼音索引、Mozc 基础模型及合并词条、日文词库和符号表。源文件与 Mozc 基础模型均按 Windows 脚本锁定的摘要核验。

```bash
python tools/full.py --download
./scripts/build.sh -DFINPUT_FULL_DATA="$PWD/build/full-input"
```

## 浏览器下载与离线构建

可将下面的文件保存到同一目录，按表中名称保存或保留上游文件名。检查命令只导入和校验，不联网。SHA-256 见 [sources.json](../tools/sources.json)。默认缓存目录为 build/downloads。

```bash
python tools/full.py --import-dir "$HOME/Downloads" --check
python tools/full.py
./scripts/build.sh -DFINPUT_FULL_DATA="$PWD/build/full-input"
```

| 本地缓存文件 | 来源 |
| --- | --- |
| rime-wanxiang-base.zip | [下载](https://github.com/amzxyz/rime-wanxiang/releases/download/v18.2.4/rime-wanxiang-base.zip) |
| mozc.tar.gz | [下载](https://codeload.github.com/google/mozc/tar.gz/5e1d00b088100cc26b9538df061193c7b4bb9859) |
| kanjidic2.json.zip | [下载](https://github.com/scriptin/jmdict-simplified/releases/download/3.6.2%2B20261221203755/kanjidic2-en-3.6.2%2B20261221203755.json.zip) |
| mozc-symbol.tsv | [下载](https://raw.githubusercontent.com/google/mozc/5e1d00b088100cc26b9538df061193c7b4bb9859/src/data/symbol/symbol.tsv) |
| countries.json | [下载](https://raw.githubusercontent.com/mledoze/countries/b308798e6a52c231b192eec2fcefeb886a7e16bc/countries.json) |
| cedict.gz | [下载](https://github.com/oxalis-ink/cc-cedict/releases/download/1.0%2B20261007032622/cedict_1_0_ts_utf-8_mdbg.txt.gz) |
| finput-zh-v1.safetensors | [下载](https://github.com/metasequoiaime/chinese-ime-lm/releases/download/rerank-v2-safetensors/rerank-6x256.safetensors) |
| finput-zh-rerank-v1.safetensors | [下载](https://github.com/metasequoiaime/chinese-ime-lm/releases/download/rerank-v2-safetensors/rerank-8x448.safetensors) |
| finput-ja-s9.bin | [下载](https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases/download/shuntelligence-open-v1/shuntelligence-open-S9.bin) |

若已有 Windows 版词典，仅缺三份权重，可先将那四个必需文件复制到 build/full-input，再运行 `python tools/full.py --weights-only --import-dir "$HOME/Downloads"`。此路径也无需 SDK。已在 Arch Linux 上使用 .NET SDK 10.0.114 完成九项下载校验、词库编译、四项模型就绪检查及中日文整句输入验证。
