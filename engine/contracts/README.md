# 跨进程契约

本目录是 Windows TSF 与 Server 之间协议定义的唯一来源。消费者直接包含这些头文件，不在任一侧复制常量。

| 文件 | 内容 |
| --- | --- |
| `windows_ipc.h` | 命名管道消息 opcode、负载结构、管道标志与能力位别名 |
| `ipc_negotiation.h` | 握手与能力协商 |
| `input_state_shortcuts.h` | 全角／半角、中英文标点快捷键定义与校验 |
| `key_chord.h` | 快捷键解析 |
| `punctuation/` | 中英文标点映射 |
| `voice_composition_pipe.h`、`voice_insert_receipt.h` | 语音输入分帧与回执 |
| `preedit_caret_map.h`、`uiless_page.h`、`enumeration_comma.h` | 预编辑、UI-less 候选页和顿号输入约定 |
| `dictionary/` | 词库格式与产品校验 |
| `assets/` | 运行时资源清单与生成头文件 |
| `webview/` | 设置窗口消息格式、schema 与校验工具；名称沿用历史目录名 |

`tests/` 中的 `retained_contracts` 和 `punctuation_contract` 验证当前协议常量与标点策略。
