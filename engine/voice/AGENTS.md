# AGENTS.md — engine/voice/

公共语音模块的构建与接口约定见 [README.md](README.md)。这里只保留录音适配、声音活动检测、WAV 编码和编译宿主所需的 sherpa-onnx C API 头文件。

`voice/src/` 是可移植代码，公开头文件在 `voice/include/msime/voice/`；`voice/third_party/` 是上游副本，保留其格式与许可。修改后运行 `ctest`（开启 `MSIME_VOICE_CAPTURE` 时会覆盖 WavWriter 与 VadSegmenter）。不要恢复已移除的网络上传或合并服务代码。
