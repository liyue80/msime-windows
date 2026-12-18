$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# 安装器在覆盖安装时按白名单清理数据目录，换数据目录时按另一份清单搬文件。
# 用户词库、配置和本机语音模型必须同时出现在两份清单里；旧统计、同步、皮肤和 AI 配置必须被清理，
# 不能留在保留名单中。
$issPath = Join-Path $PSScriptRoot '../msime_setup.iss'
$iss = [IO.File]::ReadAllText((Resolve-Path $issPath))

$required = @(
    'msime_user.db', 'msime_user.db-wal', 'msime_user.db-shm', 'msime_user.db-journal',
    'config.toml', 'config.base.toml'
)
$preservedDirectories = @('models')

function Get-PascalBody([string]$Text, [string]$Signature) {
    $start = [regex]::Match($Text, [regex]::Escape($Signature) + '\s*\(')
    if (-not $start.Success) { throw "msime_setup.iss is missing: $Signature" }
    $end = [regex]::Match($Text.Substring($start.Index), '(?m)^end;\s*$')
    if (-not $end.Success) { throw "msime_setup.iss has an unterminated body: $Signature" }
    return $Text.Substring($start.Index, $end.Index)
}

function Get-PreservedItems([string]$Text) {
    $pending = [Collections.Generic.Stack[string]]::new()
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $items = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $pending.Push('function IsPreservedAppDataItem')
    while ($pending.Count -gt 0) {
        $name = $pending.Pop()
        if (-not $seen.Add($name)) { continue }
        $body = Get-PascalBody $Text $name
        foreach ($call in [regex]::Matches($body, '\b(Is[A-Za-z0-9]+)\s*\(\s*FileName\s*\)')) {
            $pending.Push("function $($call.Groups[1].Value)")
        }
        foreach ($literal in [regex]::Matches($body, "CompareText\(\s*FileName\s*,\s*'([^']+)'")) {
            [void]$items.Add($literal.Groups[1].Value)
        }
    }
    return $items
}

function Get-MigratedFiles([string]$Text) {
    $body = Get-PascalBody $Text 'function MigrateUserDataDir'
    $files = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($literal in [regex]::Matches($body, "'([^']*)'")) {
        $value = $literal.Groups[1].Value
        if ($value.Contains('"')) { continue }
        foreach ($token in ($value -split '\s+')) {
            if ($token -match '^[\w.\-]+\.[A-Za-z0-9\-]+$') { [void]$files.Add($token) }
        }
    }
    return $files
}

$preserved = Get-PreservedItems $iss
$migrated = Get-MigratedFiles $iss

foreach ($name in $required) {
    if (-not $preserved.Contains($name)) { throw "覆盖安装会删除用户数据：$name 不在保留名单里" }
    if (-not $migrated.Contains($name)) { throw "换数据目录会丢失用户数据：$name 不在迁移清单里" }
}
foreach ($directory in $preservedDirectories) {
    if (-not $preserved.Contains($directory)) { throw "覆盖安装会删除目录：$directory" }
    if ($iss -notmatch ("'" + [regex]::Escape($directory) + "'")) { throw "迁移清单缺少目录：$directory" }
}
foreach ($name in $preserved) {
    if ($preservedDirectories -contains $name) { continue }
    if (-not $migrated.Contains($name)) { throw "清单不同步：$name 覆盖安装时保留，换数据目录时却不会被搬走" }
}
foreach ($name in $migrated) {
    if ($preservedDirectories -contains $name) { continue }
    if (-not $preserved.Contains($name)) { throw "清单不同步：$name 换数据目录时会搬走，覆盖安装时却会被删掉" }
}
foreach ($retired in @('stats.db', 'stats.db-wal', 'stats.db-shm', 'stats.db-journal', 'sync_state.json',
        'ai_providers.json', 'skins', 'helpcodes', 'radical', 'shuangpin', 'custom_translations.txt', 'english.db',
        'dict_japanese.dat')) {
    if ($preserved.Contains($retired)) { throw "已移除功能的数据仍被保留：$retired" }
}
foreach ($retired in @('stats.db', 'sync_state.json', 'ai_providers.json', 'skins')) {
    $retiredBody = Get-PascalBody $iss 'function IsRetiredAppDataItem'
    if ($retiredBody -notmatch ("'" + [regex]::Escape($retired) + "'")) {
        throw "升级清理名单缺少旧功能数据：$retired"
    }
}
Write-Host "Installer user-data preservation lists are in sync ($($preserved.Count) preserved, $($migrated.Count) migrated)"
