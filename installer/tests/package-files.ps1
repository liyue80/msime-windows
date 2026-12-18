$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('msime-package-' + [Guid]::NewGuid())
function Write-Fixture([string]$Relative, [string]$Text = 'fixture') {
    $path = Join-Path $fixture $Relative
    New-Item -ItemType Directory -Force -Path (Split-Path $path) | Out-Null
    [IO.File]::WriteAllText($path, $Text)
}
try {
    $installer = Join-Path $fixture 'installer'
    New-Item -ItemType Directory -Force -Path $installer | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '../Prepare-PackageFiles.ps1') $installer
    Copy-Item (Join-Path $PSScriptRoot '../msime_setup.iss') $installer
    Copy-Item (Join-Path $PSScriptRoot '../default_config') $installer -Recurse
    foreach ($file in @(
        'server/build-release/bin/Release/MetasequoiaImeServer.exe',
        'server/build-release/bin/Release/MetasequoiaImeServer.pdb',
        'server/build-release/bin/Release/MetasequoiaImeDictionaryReplay.exe',
        'server/build-release/bin/Release/MetasequoiaImeDictionaryReplay.pdb',
        'server/build-release/bin/Release/MetasequoiaImeDictionaryBuild.exe',
        'server/build-release/bin/Release/MetasequoiaImeDictionaryBuild.pdb',
        'server/build-release/bin/Release/MetasequoiaImeServerTests.exe',
        'server/build-release/bin/Release/MetasequoiaImeServerTests.pdb',
        'windows/build32-release/Release/MetasequoiaImeTsf.dll',
        'windows/build32-release/Release/MetasequoiaImeTsf.pdb',
        'windows/build64-release/Release/MetasequoiaImeTsf.dll',
        'windows/build64-release/Release/MetasequoiaImeTsf.pdb',
        'THIRD_PARTY_NOTICES.txt',
        'LICENSE',
        'server/assets/config/config.toml',
        'server/src/resource/MetasequoiaIME.ico',
        'windows/image/msime.ico',
        'windows/image/profile-icons/logo-v2.ico',
        'windows/image/profile-icons/logo-v2.svg',
        'server/assets/settings/sidebar/about.svg'
    )) { Write-Fixture $file }
    Write-Fixture 'MetasequoiaImeDict/out/dictionary-manifest.json' '{"manifest_version":1}'
    Copy-Item (Join-Path $PSScriptRoot '../../scripts/pack-dictionary-source.py') (New-Item -ItemType Directory -Force -Path (Join-Path $fixture 'scripts'))
    python -c @'
import sqlite3, sys
from pathlib import Path
out = Path(sys.argv[1])
with sqlite3.connect(out / "msime.db") as db:
    db.execute("CREATE TABLE tbl_1_n(key TEXT, jp TEXT, value TEXT, weight INTEGER DEFAULT 0)")
    db.execute("INSERT INTO tbl_1_n VALUES ('ni', 'n', '你', 100)")
with sqlite3.connect(out / "others.db") as db:
    db.execute("CREATE TABLE emoji(emoji TEXT NOT NULL, category TEXT NOT NULL)")
'@ (Join-Path $fixture 'MetasequoiaImeDict/out')
    if ($LASTEXITCODE -ne 0) { throw 'Failed to create packaging fixture' }
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TargetVersion '2026.9.1' -IncludeSymbols
    foreach ($file in @('app_data/assets/settings/sidebar/about.svg',
                         'app_data/assets/settings/profile-icons/default.ico',
                         'app_data/config.default.toml',
                         'app_data/dictionary-manifest.json',
                         'dictionary_source/msime.dump', 'dictionary_source/others.dump',
                         'dictionary_source/dictionary-manifest.json',
                         'tsf_dll/32/MetasequoiaImeTsf.dll', 'tsf_dll/64/MetasequoiaImeTsf.dll',
                         'server_exe/MetasequoiaImeServer.exe',
                         'server_exe/MetasequoiaImeServer.pdb',
                         'server_exe/MetasequoiaImeDictionaryReplay.pdb',
                         'THIRD_PARTY_NOTICES.txt', 'LICENSE.txt', 'MetasequoiaImeTip.ico')) {
        if (-not (Test-Path (Join-Path $installer $file))) { throw "Missing packaged file: $file" }
    }
    foreach ($file in @('app_data/msime.db', 'app_data/others.db', 'app_data/pinyin.txt', 'app_data/dict_pinyin.dat',
                         'app_data/sentence-model.safetensors', 'app_data/chinese-ime-lm-NOTICE.md', 'app_data/sc.lm',
                         'app_data/skins', 'default_skins', 'bundled_skins', 'bundled_skins.manifest')) {
        if (Test-Path (Join-Path $installer $file)) { throw "Packaged removed file: $file" }
    }
    $config = Get-Content -LiteralPath (Join-Path $installer 'app_data/config.default.toml') -Raw
    foreach ($removed in @('cloud_candidates', 'sentence_wordlattice', '[association]', '[ai_assistant]', '[sync]',
            '[statistics]', '[appearance]', '[skin]', 'asr_provider', 'polish_provider')) {
        if ($config -match ([regex]::Escape($removed))) { throw "Default config still contains removed setting: $removed" }
    }
    $issText = [IO.File]::ReadAllText((Join-Path $installer 'msime_setup.iss'))
    foreach ($fragment in @('cloud_choice.iss', 'default_skins', 'bundled_skins', 'AdoptRetiredModel')) {
        if ($issText.Contains($fragment)) { throw "Installer script still references removed asset: $fragment" }
    }
    if ($issText -notmatch 'Source: "\{#MySourceRoot\}\\dictionary_source\\\*";\s*DestDir: "\{tmp\}\\dictionary_source"') {
        throw 'dictionary_source must be extracted to {tmp}\dictionary_source'
    }
    if ($issText -notmatch '(?s)BuildDictionaries;\s*ReplayUserDictionary;') {
        throw 'BuildDictionaries must run right before ReplayUserDictionary in ssPostInstall'
    }
    $shippedBody = [regex]::Match($issText, '(?s)function IsShippedAppDataItem\(.*?\r?\nend;').Value
    if (-not $shippedBody) { throw 'msime_setup.iss is missing IsShippedAppDataItem' }
    $shipped = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($literal in [regex]::Matches($shippedBody, "CompareText\(\s*FileName\s*,\s*'([^']+)'")) {
        [void]$shipped.Add($literal.Groups[1].Value)
    }
    foreach ($entry in Get-ChildItem -LiteralPath (Join-Path $installer 'app_data') -Force) {
        if (-not $shipped.Contains($entry.Name)) {
            throw "app_data\$($entry.Name) 不在 msime_setup.iss 的 IsShippedAppDataItem 名单里"
        }
    }
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TargetVersion '2026.9.1'
    $stagedSymbols = @(Get-ChildItem -LiteralPath (Join-Path $installer 'server_exe'), (Join-Path $installer 'tsf_dll') `
            -Recurse -File -Filter '*.pdb')
    if ($stagedSymbols.Count -gt 0) { throw "Packaged symbols without -IncludeSymbols: $($stagedSymbols.Name -join ', ')" }
    $database = Join-Path $installer 'app_data/msime.db'
    [IO.File]::WriteAllText($database, 'preserved user data')
    $legacyHtml = Join-Path $installer 'app_data/html/webview2/shared/runtime.js'
    New-Item -ItemType Directory -Force -Path (Split-Path $legacyHtml) | Out-Null
    [IO.File]::WriteAllText($legacyHtml, 'stale')
    & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TsfDirectory windows -ServerDirectory server -NoticesDirectory . -Light
    if ([IO.File]::ReadAllText($database) -ne 'preserved user data') { throw 'Light package replaced dictionary data' }
    if (-not (Test-Path (Join-Path $installer 'app_data/assets/settings/sidebar/about.svg'))) { throw 'Light package lost settings assets' }
    if (Test-Path (Join-Path $installer 'app_data/html')) { throw 'Light package kept the retired html directory' }
    Remove-Item (Join-Path $fixture 'server/assets/settings') -Recurse -Force
    $rejected = $false
    try { & (Join-Path $installer 'Prepare-PackageFiles.ps1') -RepoRoot $fixture -TsfDirectory windows -ServerDirectory server -NoticesDirectory . } catch { $rejected = $_.Exception.Message -match '设置窗口图片资源' }
    if (-not $rejected) { throw 'Missing settings assets were accepted' }
    if ([IO.File]::ReadAllText($database) -ne 'preserved user data') { throw 'Rejected package damaged previous staging' }
    Write-Host 'Full/light package contracts, provenance, exclusions and failure staging passed'
} finally {
    if (Test-Path $fixture) { Remove-Item $fixture -Recurse -Force }
}
