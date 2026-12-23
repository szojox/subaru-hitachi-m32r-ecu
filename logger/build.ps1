# Builds Logger.exe with the compiler that comes with Windows. Nothing has to be installed.
$csc = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319\csc.exe"
& $csc /nologo /optimize+ /platform:x86 /codepage:65001 /out:"$PSScriptRoot\Logger.exe" "$PSScriptRoot\Logger.cs"
exit $LASTEXITCODE
