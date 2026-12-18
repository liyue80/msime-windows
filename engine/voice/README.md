# Shared VoiceInput（水杉公共语音模块）

VoiceInput 是引擎的一部分。宿主链接这个 C++17 公共库即可获得录音、声音活动检测和 WAV 编码，不需要复制识别代码或链接键盘引擎。

| Target | Responsibility | Dependencies |
|---|---|---|
| `MetasequoiaIme::Voice` | 单声道 PCM/WAV 编码和按音量分段的声音活动检测 | 标准线程库 |
| `MetasequoiaIme::VoiceCapture` | 按实例打开麦克风并转换为单声道 16 kHz 浮点 PCM | vendored miniaudio |

本产品在 `server/` 中使用本机离线识别；识别运行库与模型由宿主按需下载。公共库不下载模型，不访问网络。`third_party/sherpa-onnx/` 只保留编译宿主所需的 C API 头文件和 Apache-2.0 许可。

## 构建

miniaudio 已随仓库提供，普通检出即可。Windows 使用 `voice/vcpkg.json`，依赖为空。宿主构建需要选择与依赖一致的 MSVC 运行库。

```powershell
cmake -S voice -B build-voice -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>'
cmake --build build-voice --config Release --parallel
ctest --test-dir build-voice -C Release --output-on-failure
```

设置 `MSIME_VOICE_CAPTURE=OFF` 可在宿主自行提供 PCM 时不构建录音适配器。根引擎默认关闭 `METASEQUOIA_IME_BUILD_VOICE`。

## 约束

输入 PCM 必须是有限的单声道 16 kHz 浮点采样，单次最多 60 秒；WAV 编码会把采样裁剪到 `[-1, 1]` 并拒绝 RIFF 大小溢出。宿主负责麦克风权限、快捷键和上屏；库不模拟按键。宿主需要串行化录音的开始、停止和销毁，回调内不停止设备；`stop()` 幂等且等待回调结束，回调异常由 `callback_failed()` 报告。声音活动检测的调用方按需调用 `take_audio()` 取走音频块。

原项目 GPL-3.0 许可与第三方声明继续保留；历史来源见 [UPSTREAM.md](../UPSTREAM.md)。公共 API 和接入方式以本文件为准。
