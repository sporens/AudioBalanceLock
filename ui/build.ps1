param(
    [ValidateSet('arm64', 'x64', 'x86')]
    [string] $Architecture = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant(),
    [string] $OutputDirectory,
    [switch] $FrameworkDependent,
    [string] $ToolchainDirectory,
    [ValidatePattern('^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')]
    [string] $ReleaseVersion,
    [switch] $DisableReleaseUpdates
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
if (!$OutputDirectory) {
    $release = if ($FrameworkDependent) { "xaml-compact-$Architecture" } else { "xaml-single-$Architecture" }
    $OutputDirectory = Join-Path $repo "releases\$release"
}

$toolchain = if ($ToolchainDirectory) {
    (Resolve-Path -LiteralPath $ToolchainDirectory).Path
} else {
    Join-Path $repo '.tools\llvm-mingw-20261117-ucrt-aarch64\bin'
}
$target = @{arm64 = 'aarch64'; x64 = 'x86_64'; x86 = 'i686'}[$Architecture]
$nativeBuild = Join-Path $PSScriptRoot "obj\native-$Architecture"
$resource = Join-Path $nativeBuild 'app-icon.res'
$nativeDll = Join-Path $nativeBuild 'AudioBalanceNative.dll'
[void](New-Item -ItemType Directory -Path $nativeBuild -Force)

Push-Location $repo
try {
    & "$toolchain\llvm-rc.exe" /FO $resource app.rc
    if ($LASTEXITCODE) { throw 'Compiling the app resources failed.' }

    $nativeArgs = @(
        '-std=c++17', '-Wall', '-Wextra', '-Os', '-shared', '-static', '-s',
        '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00',
        'ui/native/main.cpp', 'ui/native/audio_monitor.cpp', 'ui/native/settings.cpp', 'ui/native/window_balance.cpp',
        $resource, '-o', $nativeDll,
        '-lole32', '-lshell32', '-luuid', '-ladvapi32', '-lgdi32', '-ldwmapi', '-lcomctl32'
    )
    & "$toolchain\$target-w64-mingw32-clang++.exe" @nativeArgs
    if ($LASTEXITCODE) { throw 'Building the native tray library failed.' }

    $selfContained = (-not $FrameworkDependent).ToString().ToLowerInvariant()
    $edition = if ($FrameworkDependent) { 'Compact' } else { 'SelfContained' }
    $publishArgs = @(
        'publish', "$PSScriptRoot\AudioBalanceLock.csproj", '-c', 'Release',
        '-r', "win-$Architecture", '--self-contained', $selfContained,
        '-p:PublishSingleFile=true', '-p:IncludeNativeLibrariesForSelfExtract=true',
        "-p:EnableCompressionInSingleFile=$selfContained", '-p:DebugType=embedded',
        "-p:NativeTrayPath=$nativeDll", "-p:AudioBalanceBuildEdition=$edition", '-o', $OutputDirectory
    )
    if ($ReleaseVersion) {
        $publishArgs += "-p:Version=$ReleaseVersion", '-p:AudioBalanceReleaseBuild=true'
    }
    if ($DisableReleaseUpdates) { $publishArgs += '-p:EnableReleaseUpdates=false' }
    dotnet @publishArgs
    if ($LASTEXITCODE) { throw 'Publishing the XAML application failed.' }
}
finally {
    Pop-Location
}
