param([Parameter(Mandatory)][string]$ToolchainDirectory)
$ErrorActionPreference = 'Stop'
$compiler = Join-Path $ToolchainDirectory 'x86_64-w64-mingw32-clang++.exe'
$work = Join-Path ([IO.Path]::GetTempPath()) ("abl-tests-" + [guid]::NewGuid().ToString('N'))
$bin = Join-Path $work 'settings.exe'
$profile = Join-Path $work 'profile'
New-Item -ItemType Directory -Path $profile -Force | Out-Null
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    & $compiler -std=c++17 -Wall -Wextra -static tests/settings.cpp ui/native/settings.cpp -o $bin
    if ($LASTEXITCODE) { throw 'Compiling the settings tests failed.' }
    & $bin $profile
    if ($LASTEXITCODE) { throw 'Settings tests failed.' }
    dotnet run --project tests/Views -c Release -- "$PWD/build/screenshots"
    if ($LASTEXITCODE) { throw 'Windows view tests failed.' }
}
finally {
    Pop-Location
    Remove-Item -LiteralPath $work -Recurse -Force
}
