# engine/tests

本目录是引擎测试与评测工具的源码目录。根 `engine/CMakeLists.txt` 在 `BUILD_TESTING=ON` 时把以下目标登记到 CTest：

| 目标 | 用途 |
|---|---|
| `test_segmentation_contract` | 全拼切分契约 |
| `test_candidate_consistency` | 候选查询与一致性 |
| `test_retained_contracts` | 通信协议契约（`windows_ipc_contract`） |
| `test_punctuation_contract` | 标点策略契约 |
| `test_platform_api` | 公开会话接口 |
| `test_data_path` | 运行时数据路径 |
| `test_legacy_journal_replay` | 旧用户词库日志回放 |

`eval_quanpin_autocorrect` 是全拼纠错离线评测工具，不是测试，不进入 CTest。它依赖真实的 `msime.db`，用 `--db` 和 `--resource` 指定数据与资源目录；输出 Markdown / CSV 报告供人工对照基线。固定种子保证逐档样本一致。参数和报告说明见 `src/eval_quanpin_autocorrect.cpp` 文件头注释。

`engine/tests/CMakeLists.txt` 是独立开发入口，链接与产品构建相同的 `MetasequoiaIme::Engine` 目标。
