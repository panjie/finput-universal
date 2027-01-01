# Arch Linux 打包与 AUR 发布

当前提供两套 x86_64 Arch 打包方案，安装前缀均为 `/usr`，包含 Fcitx5 插件、中日英注册文件、命令行引擎、Qt 设置与候选窗以及完整词库与四项语言模型。桌面输入法组和 Omarchy 顶栏由用户单独配置。

## AUR（`fcitx5-finput-git`）

AUR 包定义位于 [packaging/arch/aur/](../packaging/arch/aur/)：

- [PKGBUILD](../packaging/arch/aur/PKGBUILD)：跟踪 `main` 最新提交（`fcitx5-finput-git`，`provides`/`conflicts` 声明 `fcitx5-finput`），在 `source=()` 中直接列出 [sources.json](../tools/sources.json) 锁定的 9 项上游词库与模型文件及 SHA-256，`makepkg` 下载校验后通过 `dotnet-sdk` 离线现场构建完整资源，无需二次分发第三方模型。
- [fcitx5-finput.install](../packaging/arch/aur/fcitx5-finput.install)：安装/升级后的 Fcitx5 配置提示。
- [.SRCINFO](../packaging/arch/aur/.SRCINFO)：通过 `./scripts/update-aur.sh` 自动重新生成，并核对全部 9 项 URL 与 SHA-256 与 `tools/sources.json` 一致。

### 首次发布到 AUR

发布到官方 AUR 需要一个 [AUR 账号](https://aur.archlinux.org/register) 并已在账号设置中上传本机 SSH 公钥（建议配置 `~/.ssh/config` 指定 `Host aur.archlinux.org` 使用对应的密钥）。

```bash
# 1. 更新并校验 .SRCINFO
./scripts/update-aur.sh

# 2. 克隆尚未存在的 AUR 仓库（首次 push 会自动创建包）
git clone ssh://aur@aur.archlinux.org/fcitx5-finput-git.git /tmp/aur-fcitx5-finput-git

# 3. 同步文件并推送
cp packaging/arch/aur/{PKGBUILD,.SRCINFO,fcitx5-finput.install} /tmp/aur-fcitx5-finput-git/
cd /tmp/aur-fcitx5-finput-git
git add PKGBUILD .SRCINFO fcitx5-finput.install
git commit -m "Initial import of fcitx5-finput-git"
git push -u origin master
```

发布后，Arch Linux 用户可直接通过 AUR 助手安装：

```bash
yay -S fcitx5-finput-git
# 或
paru -S fcitx5-finput-git
```

当 `tools/sources.json`、依赖项或打包脚本有变化时，更新 [packaging/arch/aur/PKGBUILD](../packaging/arch/aur/PKGBUILD) 后运行 `./scripts/update-aur.sh` 并同步推送到 AUR 仓库即可。

## 本地离线打包（`fcitx5-finput`）

## 构建

在安装有 Arch 构建工具、Git 和 [项目依赖](../packaging/arch/PKGBUILD) 的机器上准备[完整资源](full-data.md)，以普通用户在仓库根目录运行以下命令。

```bash
./scripts/package-arch.sh build/full-input
```

脚本读取当前 Git 提交和指定目录的 11 个资源文件，写入独立的 `build/arch.*` 目录。未提交的源码不会进入包。脚本将本地归档的 SHA-256 填入 PKGBUILD，并使用提交计数作为本地 pkgrel。makepkg 在隔离的构建目录中编译、运行 CTest，最后打印包路径。此版本编号适用于同一条连续的本地分支。不要直接发布包含第三方模型和词典的本地包，分发前需复核各资源许可。

## 验证安装和升级

将构建输出的绝对路径传给验证脚本。第二个参数可指定旧包，省略时检查同版本重装。

```bash
./packaging/arch/verify.sh "$new_package" "$old_package"
```

脚本在临时根目录和独立 pacman 数据库中运行。它使用 fakeroot，跳过签名、依赖解析和安装脚本，仅用于本机自行生成的包。它调用包内程序，使用宿主共享库，检查四项模型和中日文学习记录，卸载后逐文件比较配置与学习目录。此过程不覆盖系统钩子或真实桌面会话。

## 系统安装

在没有同名用户级插件的环境中使用 `sudo pacman -U "$new_package"` 安装或升级。重启 Fcitx5 后，将 Finput 中文、日文和英文加入输入法组。需要回退时安装保留的旧包。使用 `sudo pacman -R fcitx5-finput` 卸载，个人数据位于 XDG 用户目录。已有 `~/.local/opt/finput` 安装的桌面可继续使用[用户级更新与回退](linux-desktop.md#finput-独立候选窗)，避免两份插件抢占同一个输入法名称。

## 自动构建和发布检查

[Linux 工作流](../.github/workflows/linux.yml) 在针对仓库的 PR、main 推送、v 开头的标签和手动触发时，在 Arch 容器中验证 AUR 元数据、构建完整资源、运行 makepkg 与 CTest，并在临时根目录重装和卸载软件包。标签构建上传 Arch 安装包、Linux tar.gz 及 SHA-256。另有 [Ubuntu 和 Fedora 打包检查](linux-packages.md)。[Windows 工作流](../.github/workflows/windows.yml) 支持手动和 v 标签触发，上传安装器及校验文件。两者都不会自动创建公开 Release 或推送 AUR。
