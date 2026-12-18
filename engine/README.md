# 输入引擎（engine/）

[English README](README.en.md)

水杉输入法 Windows 端的 C++ 转换引擎：中文全拼输入会话、候选查询、跨进程契约和语音模块。

本目录源自 `metasequoiaime/MSIME-Engine`，现在是本仓的一等组件，与 `server/`、`ui/`、`windows/` 和 `installer/` 平级。上游来源与裁剪记录见 [UPSTREAM.md](UPSTREAM.md)。

| 目录 | 职责 |
| --- | --- |
| `core/`、`quanpin/`、`schemes/` | 输入会话、全拼查询和输入方案 |
| `contracts/` | IPC 线格式、词库格式、标点策略和设置窗口消息契约 |
| `providers/`、`user_dictionary/` | 候选来源和用户词库 |
| `neural/`、`ngram/` | 神经整句与语法搭配排序 |
| `voice/` | 录音、音频编码、识别和文本润色，可独立构建 |
| `googlepinyinime-rev/`、`ngram/kenlm/`、`utfcpp/`、`voice/third_party/` | 上游第三方源码 |

集成入口是 `<metasequoia/session.h>`。架构说明见 [runtime architecture](docs/runtime-architecture.md)。

## 构建

正式构建由 `server/CMakeLists.txt` 引入本目录。需要 CMake 3.25+、C++17 编译器、Boost、fmt、spdlog 和 SQLite3。

```powershell
vcpkg install --triplet x64-windows
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure --timeout 20
```

打开 `BUILD_TESTING` 时运行切分契约、候选一致性、公开会话接口、数据路径、神经模型格式和协议契约测试。`tests/CMakeLists.txt` 是独立的开发入口，链接同一个引擎目标。

格式化由仓库根目录的 `scripts/format.sh` 驱动，使用本目录的 `.clang-format`。

## 契约与数据

IPC 线格式、opcode、语音分帧和设置窗口消息定义都在 `contracts/`，由 `server/` 与 `windows/` 共同引用。词库表名由 `contracts/dictionary/format.json` 定义，与仓库根目录的 `scripts/dictionary_product.py` 保持一致。

安装词库不会存进本目录：`msime.db` 和 `others.db` 从产品锁固定的词库输入取得，构建时下载。第三方许可记录在 [NOTICE.md](NOTICE.md)。

## 许可

GPL-3.0。`googlepinyinime-rev`、`ngram/kenlm`（LGPL-2.1-or-later）、`utfcpp` 和 `voice/third_party/miniaudio` 保留各自上游许可。
