# 打完整测试包（installer\test.ps1）前把词库输入准备到位：
#   - MetasequoiaImeDict\out\ 下的词库：用 build-dictionary.py 从本仓同级的 msime-dictionary 构建，不下载 Release
# 词库构建是幂等的：源数据提交和构建脚本都没变、工作区干净时 --if-stale 直接跳过。
[CmdletBinding()]
param(
    # 忽略已有文件，强制重新构建词库。
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# 词库。本地测试包一律从 msime-dictionary 文本源数据构建（默认读本仓同级目录，可用环境变量
# MSIME_DICTIONARY 指定）；CI 与正式发布仍按 product-lock.json 取 dict-* release，不走这里。
$buildDictionary = Join-Path $PSScriptRoot 'build-dictionary.py'
if ($Force) { python $buildDictionary } else { python $buildDictionary --if-stale }
if ($LASTEXITCODE -ne 0) { throw "从 msime-dictionary 构建词库失败（$LASTEXITCODE）" }

Write-Host '全部就绪，可以运行 .\installer\test.ps1。'
