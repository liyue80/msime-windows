# 水杉公共语音模块

VoiceInput 是引擎的一部分。公共 API、构建选项与接入方式见 [公共模块说明](README.md)。处理与录音分别由 `MetasequoiaIme::Voice`、`MetasequoiaIme::VoiceCapture` 提供，按需链接。

- 本产品的语音宿主是仓库里的 `server/`，使用本机离线识别，宿主按需下载运行库与模型。
- 本模块只保留录音、声音活动检测和 WAV 编码。
- 原项目 GPL-3.0 许可证与第三方声明继续保留。
