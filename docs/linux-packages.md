# Ubuntu 和 Fedora 安装包

| 目标系统 | 软件包示例 | Fcitx5 插件目录 |
| --- | --- | --- |
| Ubuntu 26.04 amd64 | `fcitx5-finput_0.1.0-1_amd64.deb` | `/usr/lib/x86_64-linux-gnu/fcitx5` |
| Fedora 44 x86_64 | `fcitx5-finput-0.1.0-1.fc44.x86_64.rpm` | `/usr/lib64/fcitx5` |

这两个包分别在目标发行版上编译，包含中日文词库、索引、四项模型、Fcitx5 插件、设置和候选窗。离线听写模型需另行安装。其他发行版或更早版本的系统库可能不满足依赖。

## 安装和升级

在安装包及对应的 `SHA256SUMS` 所在目录运行 `sha256sum -c SHA256SUMS`，再选择适用的命令。

```bash
# Ubuntu
sudo apt install ./fcitx5-finput_0.1.0-1_amd64.deb

# Fedora
sudo dnf install ./fcitx5-finput-0.1.0-1.fc44.x86_64.rpm
```

将桌面输入法框架设为 Fcitx5，重新登录或重启 Fcitx5，在输入法组中添加 Finput 中文、日文和英文。运行 `finput-engine --models` 应显示 `zh=1 zh_rerank=1 ja_lattice=1 ja_s9=1`。这两个发行版上的 Fcitx5 版本与项目原生 Wayland 定位接口的目标版本 5.1.24 不同，原生定位回退到 ClassicUI。

升级时用相同命令指定新包。系统安装由包管理器维护，避免和用户目录下的同名插件混用。卸载使用 `sudo apt remove fcitx5-finput` 或 `sudo dnf remove fcitx5-finput`，个人学习数据保留在 `~/.local/share/finput`。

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

工作流不自动创建公开 Release。公开分发前请核对 [第三方资源许可](../resources/THIRD-PARTY-NOTICES)，将两个安装包和合并后的 SHA256SUMS 加入发布附件。
