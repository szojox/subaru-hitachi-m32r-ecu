# Builds the fake J2534 interface into out\. Then: python -X utf8 test.py <rom> [values|obd|dropout|choice]
$n = "$env:WINDIR\Microsoft.NET\Framework\v4.0.30319"; $w = "$PSScriptRoot\out"
New-Item -ItemType Directory -Force $w | Out-Null; Copy-Item "$PSScriptRoot\..\Logger.exe" $w -Force
& "$n\csc.exe" /nologo /platform:x86 /target:library /codepage:65001 /out:"$w\FakeCore.dll" "$PSScriptRoot\FakeCore.cs"
& "$n\ilasm.exe" /nologo /quiet /dll "/output=$w\FakeJ2534.dll" "$PSScriptRoot\FakeJ2534.il"
