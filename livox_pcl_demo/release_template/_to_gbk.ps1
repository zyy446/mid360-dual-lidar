# release_template\diagnose.bat 必须是 GBK (CP936) 编码才能在 zh-CN Windows 上
# 被 cmd.exe 正确解析。如果你用编辑器以 UTF-8 编辑了它，运行本脚本把它转回 GBK。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File _to_gbk.ps1

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
$target = Join-Path $scriptDir 'diagnose.bat'
if (-not (Test-Path -LiteralPath $target)) {
    Write-Error "Not found: $target"
    exit 1
}

$utf8NoBom = [Text.UTF8Encoding]::new($false)
$gbk = [Text.Encoding]::GetEncoding(936)

$bytes = [IO.File]::ReadAllBytes($target)
# Strip BOM if present
if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
    $text = $utf8NoBom.GetString($bytes, 3, $bytes.Length - 3)
} else {
    $text = $utf8NoBom.GetString($bytes)
}
$text = [Regex]::Replace($text, "`r`n|`r|`n", "`r`n")
[IO.File]::WriteAllBytes($target, $gbk.GetBytes($text))
Write-Host "converted to GBK (CP936, CRLF): $target"
