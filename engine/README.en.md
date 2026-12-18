# Input engine (engine/)

[中文 README](README.md) · [Website](https://msime.app)

The C++ conversion engine behind Metasequoia IME for Windows: Chinese full-pinyin input sessions, candidate lookup, shared contracts and the voice module.

This directory originated as a submodule of `metasequoiaime/MSIME-Engine` and is now a first-party component alongside `server/`, `ui/`, `windows/` and `installer/`. Provenance and trimming notes are in [UPSTREAM.md](UPSTREAM.md).

| Directory | Purpose |
| --- | --- |
| `core/`, `quanpin/`, `schemes/` | Input sessions, full-pinyin lookup and input schemes |
| `contracts/` | Authoritative IPC wire format, dictionary format, punctuation policy and settings-window message schema |
| `providers/`, `user_dictionary/` | Candidate providers and user dictionary |
| `neural/`, `ngram/` | Neural sentence and collocation ranking |
| `voice/` | Recording, audio encoding, recognition and text cleanup; builds independently |
| `googlepinyinime-rev/`, `ngram/kenlm/`, `utfcpp/`, `voice/third_party/` | Vendored third-party code |

Integration goes through `<metasequoia/session.h>`. See [runtime architecture](docs/runtime-architecture.md).

## Build

The product build pulls this directory in from `server/CMakeLists.txt`. Dependencies are CMake 3.25+, a C++17 compiler, Boost, fmt, spdlog and SQLite3.

```powershell
vcpkg install --triplet x64-windows
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure --timeout 20
```

With `BUILD_TESTING` enabled, ctest runs the segmentation contract, candidate consistency, public session API, data path, neural model format and protocol contract checks. `tests/CMakeLists.txt` is a separate development entry point linking the same engine target.

Formatting is driven by `scripts/format.sh` at the repository root.

## Contracts and data

The IPC wire format, opcodes, voice framing and settings-window messages live in `contracts/` and are included by both `server/` and `windows/`. Dictionary table naming is defined by `contracts/dictionary/format.json` and shared with `scripts/dictionary_product.py`.

The dictionaries are not stored here: `msime.db` and `others.db` are downloaded at build time from the product-locked dictionary input. Per-source licensing is tracked in [NOTICE.md](NOTICE.md).

## Licence

GPL-3.0. Vendored `googlepinyinime-rev`, `ngram/kenlm` (LGPL-2.1-or-later), `utfcpp` and `voice/third_party/miniaudio` retain their upstream licences.
