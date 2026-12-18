# Metasequoia IME for Windows

[中文 README](README.md) · [Website](https://msime.app) · [Docs](https://msime.app/docs/) · [Privacy](PRIVACY.md) · [Code signing policy](docs/code-signing-policy.md)

<!-- badges:start -->
[![CI](https://img.shields.io/github/actions/workflow/status/metasequoiaime/MSIME-Windows/ci.yml?branch=develop&label=CI)](https://github.com/metasequoiaime/MSIME-Windows/actions/workflows/ci.yml)
[![CodeQL](https://img.shields.io/github/actions/workflow/status/metasequoiaime/MSIME-Windows/codeql.yml?branch=develop&label=CodeQL)](https://github.com/metasequoiaime/MSIME-Windows/actions/workflows/codeql.yml)
[![Release](https://img.shields.io/github/v/release/metasequoiaime/MSIME-Windows?include_prereleases&label=release)](https://github.com/metasequoiaime/MSIME-Windows/releases)
[![Downloads](https://img.shields.io/github/downloads/metasequoiaime/MSIME-Windows/total?label=downloads)](https://github.com/metasequoiaime/MSIME-Windows/releases)
[![License](https://img.shields.io/github/license/metasequoiaime/MSIME-Windows)](LICENSE)
[![Stars](https://img.shields.io/github/stars/metasequoiaime/MSIME-Windows?style=flat)](https://github.com/metasequoiaime/MSIME-Windows/stargazers)
<!-- badges:end -->

A free and open-source Chinese input method for Windows 10 and 11, built on TSF with no legacy IMM32 path.

This repository is the whole Windows product: the TSF text service DLL, the resident server, the conversion engine, a self-written native GUI framework (all windows, including settings, are drawn with Direct2D) and the installer. The engine was imported from [MSIME-Engine](https://github.com/metasequoiaime/MSIME-Engine) and specialized for Windows; it now lives in `engine/` as a first-party component, so a plain clone builds the product. See [`engine/UPSTREAM.md`](engine/UPSTREAM.md).

**This is a public beta.** Expect rough edges and read the release notes before upgrading.

## Install

Download the installer from [Releases](https://github.com/metasequoiaime/MSIME-Windows/releases) or the [download page](https://msime.app/download/), run it, then switch with `Win + Space`.

Releases are code signed: up to v0.9.3 with the project's Certum Open Source Developer certificate, and from now on through SignPath in CI (see the [code signing policy](docs/code-signing-policy.md)). An installer whose name ends in `-unsigned` was built without a signing certificate; SmartScreen will block it and uiAccess is unavailable, which means the candidate window cannot float above elevated applications. Either way, verify the download with the SHA256 published on the download page.

You need the **Microsoft Visual C++ 2015–2022 Redistributable (x64)**. The server and settings app are 64-bit; the x86 redistributable is a separate package and does not substitute for it. If you cannot switch to the IME, the server keeps exiting, or the settings window closes immediately, install that first.

## What it does

- Chinese full-pinyin input with autocorrect, fuzzy pinyin and letter words
- Fixed built-in Fluent appearance that follows the Windows app theme, floating toolbar and standalone emoji panel
- Dictionary management and local user-data backup and restore
- On-device voice input with streaming recognition; optional models are downloaded only when requested
- User dictionary learning, candidate frequency adjustment and fixed candidate positions
## Privacy

An input method sees every keystroke, so the boundaries are stated explicitly in [PRIVACY.md](PRIVACY.md): what data is stored locally and what the only network access (model downloads) does.

The input method does not upload typed text, candidates, recordings, dictionaries or learned data anywhere. The only network access is user-requested download of on-device speech recognition models; links open in your browser only when you click them. There is no cloud candidate, AI suggestion, online speech recognition, synchronization, telemetry, analytics or crash reporting. Local data lives under `%LOCALAPPDATA%\metasequoiaime\`.

## Building and contributing

[CONTRIBUTING.md](CONTRIBUTING.md) has the environment, the build order and what to run before opening a pull request. Contributions do not have to be code — dictionary entries, documentation, icons and compatibility testing all count, and the [recruiting page](https://github.com/metasequoiaime/.github/blob/main/RECRUITING.md) lists them by area.

Note that most issues, documentation and code comments are in Chinese. English pull requests and issues are welcome.

## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

What is signed, who the committers, reviewers and approvers are, the build and release process and the current status are in the [code signing policy](docs/code-signing-policy.md). The privacy policy is [PRIVACY.md](PRIVACY.md).

## Licence

GPL-3.0. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Support the project

If Metasequoia IME helps you, feel free to buy me a roasted sweet potato, roasted corn, roasted chestnuts or roasted ginkgo nuts.

<img src="docs/images/sponsor-wechat.jpg" width="300" alt="WeChat appreciation code for 苏小凡 Channel">
