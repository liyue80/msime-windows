# 界面归属

| 界面 | 渲染方式 | 归属 |
| --- | --- | --- |
| 候选窗、悬浮工具栏 | msimeui 原生 Direct2D / DirectWrite | Server 进程内 `src/window/` 的 presenter |
| 设置窗口 | msimeui 原生 Direct2D / DirectWrite | 独立进程 `MetasequoiaImeSettings.exe` 的 `src/settings/native/` |
| 表情面板、语音输入 | 各自的原生应用或 presenter | 共享动作和配置由 Server 管理，面板不拥有输入会话 |

Direct2D 是唯一渲染后端。

候选后台线程把输出文本、辅助信息、来源标记和固定位置结果一次解析为 `CandidateViewItem`，原生渲染器把这些值当作纯文本绘制。鼠标点击进入 `EnqueueCandidateUiAction` 队列，沿用焦点归属检查和动作策略。鼠标范围与数字键选词分开。新的业务行为属于共享动作、会话或视图模型，不放在 presenter 中。

## 设置窗口

`MetasequoiaImeSettings.exe` 用 msimeui 在 `src/settings/native/` 中绘制窗口。窗口通过 `engine/contracts/webview/` 定义的消息契约通信（目录名沿用历史名称）：它接收 `configSnapshot` 和各类响应消息，并通过 `settings_app.cpp` 中的 `HandleClientMessage` 发送 `configUpdate` 和请求消息，使配置路径只在一处映射。窗口图片资源位于 `server/assets/settings/`，安装到 `<数据目录>\assets\settings\`。

msimeui 只提供通用控件和渲染，不读取 Server 配置、管道会话、词库或全局输入状态。

## 外观

候选窗、悬浮工具栏和设置窗口固定使用内置 Fluent 外观，明暗跟随 Windows 应用主题；`server/src/skin/candidate_skin_catalog.cpp` 仅解析编进程序的 Fluent 清单。
