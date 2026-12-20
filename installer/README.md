# Metasequoia IME Installer

本目录的脚本从仓库收集 Windows 产物、签名，并用 Inno Setup 打成安装包。它服务四条流程：

- **正式发布**：由 `.github/workflows/release.yml` 驱动，签名包内全部 EXE/DLL 和最终安装包，产物为 `MetasequoiaIME_Setup_v<版本>.exe`，并携带匹配的 PDB 符号。
- **Nightly**：由 `nightly.yml` 驱动，每周一、三、六从 `develop` 自动构建，用固定自签名证书签名，发布到预发布 `nightly` tag。
- **开发构建**：由 `dev-build.yml` 驱动，runner 现场生成自签名证书并签名，产物随 artifact 分发。
- **本地测试**：手工运行，用本机自签名证书验证安装流程。

## 通道与签名

| | 正式发布 | Nightly | Dev build |
|---|---|---|---|
| 下载位置 | Releases 的 Latest | Releases 的 `nightly` tag | Actions 运行产物 |
| 构建来源 | `main` | `develop` 的 HEAD | 特性分支或合入请求 |
| 证书 | 真实代码签名证书或 SignPath | 固定自签名证书（仓库 secret） | 每次运行现场生成 |
| 版本号 | `0.7.1` | `0.7.1-nightly.<日期>.<commit>` | `0.7.1-dev.<日期>.<commit>` |

版本号由 `Compile-Installer.ps1` 和 `Prepare-PackageFiles.ps1` 的 `-TargetVersion` 决定，默认 `0.0.1`；本地 `test.ps1` 默认从 `26.0.0` 起在 `Output` 中已有完整包和轻量包的最大本地版本上递增修订号，并保留 `-local` 后缀（`26.0.0-local`、`26.0.1-local`…，轻量包文件名带 `_light`）。仓库不包含正式签名证书、私钥、指纹、编译好的 EXE/DLL、词库或安装包；公钥 `nightly-signing.cer` 随仓库分发，供用户导入 nightly 通道的信任。

Dev build 的证书有效期 90 天；`sign-dev-build.ps1` 按本次运行在 `RUNNER_TEMP` 的指纹标记复用证书，不按 subject 猜证书。`import-dev-trust.ps1` 会在导入前检查证书到期时间。Nightly 的证书固定为仓库 secret，缺失时直接失败；`import-nightly-trust.ps1` 只需运行一次，后续 nightly 都可验证。Nightly 和 dev build 的版本带后缀，设置页不会提示升级。

## 打包输入

`Prepare-PackageFiles.ps1` 收集：

- `windows/build32-release/Release/MetasequoiaImeTsf.dll` 与 `windows/build64-release/Release/MetasequoiaImeTsf.dll`，以及同名 PDB（是否进包由 `-IncludeSymbols` 决定）；
- `server/build-release/bin/Release` 下的 Server 与辅助程序；
- 词库文本源：由 `scripts/pack-dictionary-source.py` 从 `MetasequoiaImeDict/out` 导出，安装时还原为 `msime.db` 与 `others.db`；
- 出厂配置 `default_config/config.default.toml`、设置窗口图片资源、图标、第三方声明和许可证。

安装包不携带模型文件或拼音解码词典；词库随完整包安装，本机语音模型在需要时下载。完整包和轻量包的区别是轻量包只刷新 Server、TSF 和设置窗口图片资源，不替换词库与出厂配置。

`Compile-Installer.ps1` 接受 `-Light`、`-TargetVersion` 和 `-IsccPath`；Inno Setup 的 `msime_setup.iss` 通过 `/D` 接收版本，不改写受版本控制的脚本。

## 数据目录

程序固定装在 `Program Files\metasequoiaime`（Server 带 `uiAccess=true`，只有受信任目录中的签名程序才生效）。用户数据目录可在向导中选择：

- 默认 `%LOCALAPPDATA%\metasequoiaime`，升级默认沿用上次位置；
- 位置写入 `HKLM\Software\Metasequoia\MetasequoiaIME` 的 `DataDir`；运行期按 `METASEQUOIA_IME_DATA_DIR` → 注册表值 → `%LOCALAPPDATA%\metasequoiaime` 解析；
- 升级时保留 `msime_user.db`（含 WAL/SHM）、`config.toml`、`config.base.toml` 和 `models\`（本机语音模型）；换目录时一起搬走；
- 覆盖安装和卸载会清理旧版留下的 `stats.db`、`sync_state.json`、`ai_providers.json`、`skins\` 以及已退役的整句模型目录/文件，不删除用户词库、配置和本机语音模型；
- 数据目录必须归输入法使用；如果用户选定的目录里已有其他文件或选了驱动器根目录，安装器改用其中的 `metasequoiaime` 子目录；连子目录也不空时拒绝。

静默安装用 `/DATADIR="D:\MetasequoiaIME"` 指定数据目录。

## 运行时依赖

安装包不携带 Visual C++ 运行库。`InitializeSetup` 在安装前检查 **x64 Visual C++ 2015–2022 可再发行组件包**（要求 14.40 以上），缺失或过旧时给出下载地址和说明，可继续安装但不阻断；静默安装会把状态写进安装日志。32 位 TSF DLL 使用静态 CRT，不检查 x86 运行库。

## 本地测试

需要 Windows 10/11、PowerShell 7、Inno Setup 6.6+、Windows SDK 的 `signtool.exe`，以及已完成的 `windows/`、`server/` Release 构建。先准备词库：

```powershell
python scripts/product_lock.py fetch-dictionaries --staging-root .
```

然后在管理员 PowerShell 中运行：

```powershell
cd installer
pwsh -File .\test.ps1
```

脚本依次构建 TSF 和 Server、准备打包文件、自签名包内二进制、编译安装包、自签名安装包并启动安装。默认版本从 `26.0.0` 起递增并保留 `-local` 后缀；只构建不安装加 `-NoInstall`；`-TargetVersion` 可覆盖版本。`test-light.ps1` 和 `test-symbols.ps1` 分别验证轻量包和带符号包。

`Sign-Installer-Local.ps1` 和 `Install.ps1` 只认 `Output\last-build.json` 记录的安装包；模式不符、包不存在或有更新的安装包时会报错。用 Inno Setup 图形界面编译的包用 `-InstallerPath` 指定。

## 回归检查

- `tests/package-files.ps1`：检查完整包、轻量包、排除项、词库文本源和安装器脚本名单。
- `tests/preserve-user-data.ps1`：检查升级保留清单与迁移清单同步，并确认旧统计、同步、AI 配置和皮肤会被清理。
- `tests/build-failures.ps1`：检查构建或 manifest 嵌入失败时停止后续打包与签名。

## SimplySign 真签名打包

本机使用 Certum SimplySign 的真实代码签名证书时，先启动 SimplySign Desktop 并连接虚拟卡，再运行 `package-simplysign.ps1`。正式发布由 CI 完成，本地脚本只用于发布前核对。签名范围见 [SignPath 配置](signpath/) 和 [代码签名策略](../docs/code-signing-policy.md)。
