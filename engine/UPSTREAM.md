# Upstream provenance

This directory was `vendor/MetasequoiaImeEngine`, a submodule of
<https://github.com/metasequoiaime/MSIME-Engine>. It is now a component of this repository, vendored
in-tree at `engine/` alongside `server/`, `ui/`, `windows/` and `installer/`.

| | |
| --- | --- |
| Upstream repository | `metasequoiaime/MSIME-Engine` |
| Imported commit | `c810d201f549b337ae0c4a65a9d694103f1c1754` |
| Engine version at import | 0.9.0 (`version.txt`) |

That commit is the one `product-lock.json` pinned before the import, so this is a relocation and not
an engine upgrade. The engine's remaining nested third-party sources and their commits are:

| Path | Upstream | Commit |
| --- | --- | --- |
| `utfcpp/` | `nemtrif/utfcpp` | `2d8e20b22dcb3e9b3c4f52103182ebda949c6089` |
| `voice/third_party/miniaudio/` | `mackron/miniaudio` | `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` |

`voice/third_party/sherpa-onnx/` is the C API header (`sherpa-onnx/c-api/c-api.h`) of
`k2-fsa/sherpa-onnx` v1.13.8 (commit `11afbd009a7f8c08f4bcf2fc1b265d0df4670fbf`), copied unmodified
with its Apache-2.0 `LICENSE`. The Server's on-device recognition compiles against it and loads the
matching prebuilt runtime at run time; see `server/src/voice-input/local_asr_catalog.h`.

The engine's own nested submodules were expanded in place at the commits it pinned, then the
Windows product specialization removed the parts it does not use. Removed during specialization:
Google Pinyin decoder sources (`googlepinyinime-rev/`), n-gram language model and collocation code
(`ngram/`), neural sentence rescoring (`neural/`), the Google pinyin table, unrelated dictionary
build corpora, non-Windows host examples, cloud speech recognition adapters and the original
standalone Windows voice host. `voice/third_party/miniaudio`, `voice/third_party/sherpa-onnx` and
`utfcpp/` remain third-party and keep their own licences.

`contracts/` is this project's authoritative interface and message definition. `engine/` is
first-party code: changes are reviewed, formatted and tested like any other directory of this
repository (`scripts/format.sh` covers it), not merged from upstream. Upstream is history, not a
remote to track.
