# Privacy

Metasequoia IME for Windows converts keystrokes, composition text and candidates locally, using the C++ engine and the SQLite dictionaries installed under `%LOCALAPPDATA%\metasequoiaime\`. Input, candidate generation, word learning and candidate frequency adjustment do not contact the network.

## Network access

The program only downloads data, and only when you ask for it:

- **Local speech recognition models.** On the settings page under 语音输入 → 本机语音识别, clicking 下载 downloads the selected model, the speech recognition runtime, and, when needed, the `silero_vad.onnx` voice activity model. The files come from the URLs shown by the page's browser download links (GitHub / Hugging Face). The download request carries no text you typed, no recording, and no account information. Models are stored under `%LOCALAPPDATA%\metasequoiaime\models\voice-asr\`. The page also shows browser download links for the same files; opening them uses your browser and is a normal browser request to that host.
- **Links you open.** The help, feedback, website and about pages open the linked address in your browser when you click it. The input method does not open those links or check for updates on its own.

The program does not upload recordings, recognized text, typed text, candidates, dictionaries, learned frequencies, settings, statistics or credentials anywhere. There is no cloud candidate, AI suggestion, online speech recognition, text polishing, data synchronization, telemetry, analytics or crash reporting feature. The source tree contains no code that sends user input or recordings to a server.

## Local data

Settings live in `%LOCALAPPDATA%\metasequoiaime\config.toml`. Learned word frequencies, user-created words, fixed candidate positions and remembered Traditional Chinese spellings live in `%LOCALAPPDATA%\metasequoiaime\msime_user.db` (with its `-wal` / `-shm` files while running). Local speech models live in `%LOCALAPPDATA%\metasequoiaime\models\`. Diagnostic logs are written to `%LOCALAPPDATA%\metasequoiaime\logs\`; they record process lifecycle, timing and error conditions, never typed content, candidates or recordings.

The settings page under 高级 can back up and restore local data to a ZIP file you choose. The backup contains configuration, dictionary text exports and, when you request it, the downloaded local speech models. The file stays where you save it; the program does not send it anywhere.

## Uninstall and upgrade

Uninstalling deletes `%LOCALAPPDATA%\metasequoiaime` and `%PROGRAMDATA%\metasequoiaime` in full, including the user dictionary, settings and downloaded local speech models. Back up `msime_user.db` first if you want to keep learned words. An in-place upgrade preserves `msime_user.db`, `config.toml`, `config.base.toml` and the `models` directory, and replaces the program files and dictionaries. Old data from removed features (`stats.db`, `sync_state.json`, `ai_providers.json`, `skins` and retired sentence-model directories) is removed during upgrade; those files are not used by the current version.

## General

Metasequoia IME does not sell or share personal data, and installing or using it does not create an account. If a future release adds a network-backed feature, this notice must be updated before that feature ships.

Security or privacy concerns should be reported privately as described in the organisation [SECURITY.md](https://github.com/metasequoiaime/.github/blob/main/SECURITY.md).
