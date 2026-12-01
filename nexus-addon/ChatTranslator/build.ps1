param([switch]$Test, [switch]$Preview, [switch]$Live, [switch]$Desktop, [string]$Endpoint, [string]$MSBuildPath)
$ErrorActionPreference = 'Stop'

$sdkDir = Join-Path $PSScriptRoot 'build/sdk'
$sdk = Join-Path $sdkDir 'Nexus.h'
$existing = Join-Path $PSScriptRoot '../RotationAssistant/build/sdk/Nexus.h'
$sdkSource = 'https://raw.githubusercontent.com/RaidcoreGG/Nexus-API/9b2c53df86c00db6495642bfcff2d0611bd957ef'
New-Item -ItemType Directory -Path $sdkDir -Force | Out-Null
if (-not (Test-Path -LiteralPath $sdk)) {
    if (Test-Path -LiteralPath $existing) {
        Copy-Item -LiteralPath $existing -Destination $sdk
    } else {
        Invoke-WebRequest -Uri "$sdkSource/Nexus.h" -OutFile $sdk
    }
}
if ((Get-FileHash -LiteralPath $sdk).Hash -ne 'E2F01E724309EA1E8F6F2B9D672E1EB801C5C582977A38152C87B9375B1FBEC3') {
    throw 'Nexus SDK hash mismatch.'
}
$sdkLicense = Join-Path $sdkDir 'LICENSE'
if (-not (Test-Path -LiteralPath $sdkLicense)) {
    if (Test-Path -LiteralPath "$existing.LICENSE") {
        Copy-Item -LiteralPath "$existing.LICENSE" -Destination $sdkLicense
    } else {
        Invoke-WebRequest -Uri "$sdkSource/LICENSE" -OutFile $sdkLicense
    }
}
$imguiLicense = Join-Path $PSScriptRoot '../RotationAssistant/vendor/imgui/LICENSE.txt'
@(
    'Nexus API'
    (Get-Content -LiteralPath $sdkLicense -Raw).TrimEnd()
    ''
    'Dear ImGui'
    (Get-Content -LiteralPath $imguiLicense -Raw).TrimEnd()
) | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'build/THIRD-PARTY-NOTICES.txt') -Encoding utf8

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$msbuild = $MSBuildPath
if (-not $msbuild) {
    $msbuild = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $msbuild) { throw 'MSBuild with C++ tools not found. Supply -MSBuildPath for an unregistered installation.' }
$project = Join-Path $PSScriptRoot 'ChatTranslator.vcxproj'
& $msbuild $project /p:Configuration=Release /p:Platform=x64 /p:CaptureBridge=true /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw 'Chat capture bridge build failed.' }
& $msbuild $project /p:Configuration=Release /p:Platform=x64 /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw 'Chat Translator build failed.' }
if ($Test -or $Preview -or $Live -or $Desktop) {
    & $msbuild $project /p:Configuration=Release /p:Platform=x64 /p:CaptureBridge=true /p:TestCapture=true /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'Chat Translator fixture bridge build failed.' }
    & $msbuild $project /p:Configuration=Release /p:Platform=x64 /p:TestCapture=true /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'Chat Translator fixture build failed.' }
    & $msbuild $project /p:Configuration=Release /p:Platform=x64 /p:TestHost=true /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'Chat Translator test host build failed.' }
    $hostPath = Join-Path $PSScriptRoot 'build/ChatTranslatorTests.exe'
    $dll = Join-Path $PSScriptRoot 'build/CoSChatTranslator.dll'
    $fixture = Join-Path $PSScriptRoot 'build/ChatTranslatorFixture.dll'
    if ($Test -or $Preview) {
        $testArgs = @($hostPath, $dll, $fixture)
        if ($Preview) { $testArgs += Join-Path $PSScriptRoot 'build/chat-preview.bmp' }
        & node (Join-Path $PSScriptRoot 'tests/loopback.mjs') @testArgs
        if ($LASTEXITCODE -ne 0) { throw 'Chat Translator tests failed.' }
    }
    if ($Desktop) {
        $desktopArgs = @('--desktop', $fixture)
        if ($Endpoint) { $desktopArgs += $Endpoint }
        & $hostPath @desktopArgs
        if ($LASTEXITCODE -ne 0) { throw 'Chat Translator desktop preview failed.' }
    } elseif ($Live) {
        & $hostPath '--live' $fixture (Join-Path $PSScriptRoot 'build/chat-live.bmp')
        if ($LASTEXITCODE -ne 0) { throw 'Live AI translation test failed.' }
    }
}
