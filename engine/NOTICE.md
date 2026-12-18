# 来源与许可

本目录由 `metasequoiaime/MSIME-Engine` 内嵌而来，来源与裁剪范围见 [UPSTREAM.md](UPSTREAM.md)。下述声明保留原样：仓库根 `LICENSE` 不覆盖也不重新授权其中的第三方代码与数据。

- 输入引擎本体：仓库根 `LICENSE`；`utfcpp/` 保留上游 Boost Software License 1.0（见目录下的 `LICENSE`）。
- 语音：`voice/LICENSE`；`voice/third_party/miniaudio` 保留其上游许可，`voice/third_party/sherpa-onnx` 保留 Apache-2.0 许可。`silero_vad.onnx` 取自 snakers4/silero-vad v6.2（MIT），随本机语音模型在用户要求时下载。

词库数据不在本目录内。它由 `product-lock.json` 钉住的发布产物在构建时下载，其来源与许可随该发布一同分发。
