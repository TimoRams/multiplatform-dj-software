param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$VcpkgBin,
    [Parameter(Mandatory = $true)][string]$QmlDir,
    [Parameter(Mandatory = $true)][string]$Output,
    [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64'
)

$ErrorActionPreference = 'Stop'
$Executable = (Resolve-Path $Executable).Path
$VcpkgBin = (Resolve-Path $VcpkgBin).Path
$QmlDir = (Resolve-Path $QmlDir).Path
$QtBin = Join-Path $env:QT_ROOT_DIR 'bin'
if (-not (Test-Path $QtBin -PathType Container)) {
    throw "Qt binary directory was not found: $QtBin"
}
$Output = [IO.Path]::GetFullPath($Output)
$stage = Join-Path ([IO.Path]::GetDirectoryName($Output)) "BrockDJ-Windows-$Architecture"
$machine = if ($Architecture -eq 'arm64') { 'AA64' } else { '8664' }
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage | Out-Null
$stagedExe = Join-Path $stage 'BrockDJ.exe'
Copy-Item $Executable $stagedExe
Copy-Item (Join-Path $repoRoot 'NOTICE') (Join-Path $stage 'NOTICE')
Copy-Item (Join-Path $repoRoot 'assets/licenses/libdjinterop.txt') (Join-Path $stage 'libdjinterop.txt')
$beatModel = Join-Path (Split-Path -Parent $Executable) 'models/beat_this'
$beatModelStage = Join-Path $stage 'models/beat_this'
New-Item -ItemType Directory -Force $beatModelStage | Out-Null
foreach ($artifact in @('beat_this_small0.onnx', 'manifest.json', 'LICENSE')) {
    $source = Join-Path $beatModel $artifact
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Missing required Beat This resource: $artifact"
    }
    Copy-Item -LiteralPath $source -Destination $beatModelStage
}
if (Test-Path (Join-Path (Split-Path -Parent $Executable) 'onnxruntime.dll')) {
    # Stage the dynamically loaded provider DLL as well as the imported runtime.
    Copy-Item -Path (Join-Path (Split-Path -Parent $Executable) 'onnxruntime*.dll') -Destination $stage
    $runtimeNotices = Join-Path $stage 'onnxruntime'
    New-Item -ItemType Directory -Force $runtimeNotices | Out-Null
    $ortNotices = Join-Path (Split-Path -Parent (Split-Path -Parent $Executable)) 'onnxruntime/notices'
    Copy-Item (Join-Path $ortNotices 'LICENSE') $runtimeNotices
    Copy-Item (Join-Path $ortNotices 'ThirdPartyNotices.txt') $runtimeNotices
}

$ffmpegStage = Join-Path $stage 'ffmpeg'
New-Item -ItemType Directory -Force $ffmpegStage | Out-Null
$ffmpegPort = Join-Path $env:VCPKG_ROOT 'ports/ffmpeg'
Copy-Item -Recurse -LiteralPath $ffmpegPort -Destination (Join-Path $ffmpegStage 'vcpkg-port')
Copy-Item -LiteralPath (Join-Path $repoRoot 'vcpkg.json') -Destination $ffmpegStage
$ffmpegLicense = Join-Path (Split-Path -Parent $VcpkgBin) 'share/ffmpeg/copyright'
Copy-Item -LiteralPath $ffmpegLicense -Destination $ffmpegStage
$vcpkgShare = Join-Path (Split-Path -Parent $VcpkgBin) 'share'
foreach ($dependency in @('sqlcipher', 'openssl')) {
    $componentLicense = Join-Path $vcpkgShare "$dependency/copyright"
    if (Test-Path -LiteralPath $componentLicense -PathType Leaf) {
        Copy-Item -LiteralPath $componentLicense -Destination (Join-Path $stage "$dependency-LICENSE.txt")
    }
}
$ffmpegPin = Join-Path $repoRoot 'scripts/ci/ffmpeg-source.sha256'
Copy-Item -LiteralPath $ffmpegPin -Destination $ffmpegStage
$ffmpegHash, $ffmpegArchive = (Get-Content -LiteralPath $ffmpegPin -Raw).Trim() -split '\s+'
$ffmpegSource = Join-Path $ffmpegStage $ffmpegArchive
Invoke-WebRequest -Uri "https://ffmpeg.org/releases/$ffmpegArchive" -OutFile $ffmpegSource
if ((Get-FileHash -LiteralPath $ffmpegSource -Algorithm SHA256).Hash -ne $ffmpegHash) {
    throw "FFmpeg source archive checksum mismatch: $ffmpegArchive"
}

$windeployqt = Join-Path $env:QT_ROOT_DIR 'bin\windeployqt.exe'
if (-not (Test-Path $windeployqt)) {
    $windeployqt = (Get-Command windeployqt.exe -ErrorAction Stop).Source
}
$sqliteSource = Join-Path $env:QT_ROOT_DIR 'plugins\sqldrivers\qsqlite.dll'
$offscreenSource = Join-Path $env:QT_ROOT_DIR 'plugins\platforms\qoffscreen.dll'
foreach ($requiredPlugin in @($sqliteSource, $offscreenSource)) {
    if (-not (Test-Path $requiredPlugin -PathType Leaf)) {
        throw "required Qt runtime plugin was not found: $requiredPlugin"
    }
}

# Only SQLite is used by BrockDJ. Do not pull unrelated vendor SDKs into the
# package; explicitly include the headless platform used by the ZIP smoke.
& $windeployqt --release --qmldir $QmlDir --no-compiler-runtime --no-translations `
    --verbose 1 --skip-plugin-types sqldrivers --include-plugins qoffscreen $stagedExe
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

$sqlDriverDirectory = Join-Path $stage 'sqldrivers'
New-Item -ItemType Directory -Force $sqlDriverDirectory | Out-Null
Copy-Item -LiteralPath $sqliteSource -Destination (Join-Path $sqlDriverDirectory 'qsqlite.dll')
foreach ($driver in (Get-ChildItem -LiteralPath $sqlDriverDirectory -File -Filter '*.dll')) {
    if ($driver.Name -ne 'qsqlite.dll') {
        throw "unexpected SQL driver in Windows stage: $($driver.FullName)"
    }
}
foreach ($plugin in @('sqldrivers\qsqlite.dll', 'platforms\qwindows.dll', 'platforms\qoffscreen.dll')) {
    if (-not (Test-Path (Join-Path $stage $plugin) -PathType Leaf)) {
        throw "required Qt runtime plugin is missing from the Windows stage: $plugin"
    }
}

$stageFiles = [System.Collections.Generic.Dictionary[string, string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase
)
$pending = [System.Collections.Generic.Queue[string]]::new()
$visited = @{}
$crtDirectories = @()
if ($env:VCToolsRedistDir) {
    $targetRedist = Join-Path $env:VCToolsRedistDir $Architecture
    if (Test-Path $targetRedist -PathType Container) {
        $crtDirectories = @(Get-ChildItem -Path $targetRedist -Directory -Filter 'Microsoft.VC*.CRT' |
            Select-Object -ExpandProperty FullName)
    }
}

function Add-PeFilesToQueue {
    foreach ($file in (Get-ChildItem -Path $stage -Recurse -File)) {
        if ($file.Extension -notin @('.dll', '.exe')) { continue }
        if (-not $stageFiles.ContainsKey($file.Name) -or
            [IO.Path]::GetDirectoryName($file.FullName) -eq $stage) {
            [void]($stageFiles[$file.Name] = $file.FullName)
        }
        $pending.Enqueue($file.FullName)
    }
}

function Get-Dependencies([string]$Path) {
    $outputLines = & dumpbin.exe /nologo /dependents $Path
    if ($LASTEXITCODE -ne 0) { throw "dumpbin failed for $Path" }
    foreach ($line in $outputLines) {
        if ($line -match '^\s+([A-Za-z0-9_.+-]+\.dll)\s*$') { $Matches[1] }
    }
}

function Add-DependencyToStage([string]$Name, [string]$FromPath) {
    if ($stageFiles.ContainsKey($Name)) {
        $existing = $stageFiles[$Name]
        if ([IO.Path]::GetDirectoryName($existing) -ne $stage) {
            $destination = Join-Path $stage $Name
            if (-not (Test-Path $destination)) {
                Copy-Item $existing $destination
                [void]($stageFiles[$Name] = $destination)
                $pending.Enqueue($destination)
            } else {
                [void]($stageFiles[$Name] = $destination)
            }
        }
        return $true
    }

    $lowerName = $Name.ToLowerInvariant()
    $requiresAppLocalRuntime = $lowerName -match '^(vcruntime|msvcp|concrt).+\.dll$'
    $sourceDirectories = @((Split-Path -Parent $Executable), $VcpkgBin, $QtBin)
    if ($requiresAppLocalRuntime) {
        $sourceDirectories += $crtDirectories
    }
    foreach ($sourceDirectory in $sourceDirectories) {
        $source = Join-Path $sourceDirectory $Name
        if (Test-Path $source -PathType Leaf) {
            $destination = Join-Path $stage $Name
            Copy-Item $source $destination
            [void]($stageFiles[$Name] = $destination)
            $pending.Enqueue($destination)
            return $true
        }
    }

    if ($lowerName.StartsWith('api-ms-win-') -or
        $lowerName.StartsWith('ext-ms-win-')) {
        return $true
    }

    $systemDll = Join-Path $env:SystemRoot "System32\$Name"
    if (-not $requiresAppLocalRuntime -and (Test-Path $systemDll -PathType Leaf)) {
        return $true
    }

    # These providers are loaded only for optional NVIDIA acceleration. Their
    # NVIDIA libraries are installed separately by users who enable it.
    $provider = Split-Path -Leaf $FromPath
    if (($provider -eq 'onnxruntime_providers_cuda.dll' -and
            $lowerName -in @('cublas64_13.dll', 'cublaslt64_13.dll')) -or
        ($provider -eq 'onnxruntime_providers_tensorrt.dll' -and
            $lowerName -in @('cublas64_13.dll', 'nvinfer_10.dll', 'nvonnxparser_10.dll', 'cudnn64_9.dll'))) {
        return $true
    }

    throw "unresolved non-system runtime dependency '$Name' required by '$FromPath'"
}

Add-PeFilesToQueue
while ($pending.Count -gt 0) {
    $Path = $pending.Dequeue()
    $key = [IO.Path]::GetFullPath($Path).ToLowerInvariant()
    if ($visited.ContainsKey($key)) { continue }
    [void]($visited[$key] = $true)

    $headers = & dumpbin.exe /nologo /headers $Path
    if ($LASTEXITCODE -ne 0) { throw "dumpbin failed for $Path" }
    if (-not ($headers | Select-String -Quiet "^\s*$machine machine\b")) {
        throw "packaged PE file is not ${Architecture}: $Path"
    }

    foreach ($name in (Get-Dependencies $Path)) {
        if (-not (Add-DependencyToStage $name $Path)) {
            throw "failed to stage runtime dependency '$name' required by '$Path'"
        }
    }
}

if (Test-Path $Output) { Remove-Item -Force $Output }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $Output -CompressionLevel Optimal
if (-not (Test-Path $Output) -or (Get-Item $Output).Length -eq 0) {
    throw "Windows ZIP was not created: $Output"
}

# Verify and launch the executable from the exact archive users will download.
$tempRoot = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [IO.Path]::GetTempPath() }
$verificationDir = Join-Path $tempRoot "brockdj-windows-$Architecture-package-smoke"
if (Test-Path $verificationDir) { Remove-Item -Recurse -Force $verificationDir }
Expand-Archive -Path $Output -DestinationPath $verificationDir
$packagedExe = Join-Path $verificationDir 'BrockDJ.exe'
if (-not (Test-Path $packagedExe)) { throw 'BrockDJ.exe is missing from the Windows ZIP' }
$env:PATH = "$verificationDir;$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\Wbem"
$env:QT_PLUGIN_PATH = ''
$env:QT_QPA_PLATFORM_PLUGIN_PATH = ''
$env:QML_IMPORT_PATH = ''
$env:QML2_IMPORT_PATH = ''
$env:QT_ROOT_DIR = ''
$env:QTDIR = ''
$env:QT_QPA_PLATFORM = 'offscreen'
$env:BROCKDJ_CI_M4A_FIXTURES = Join-Path $repoRoot 'tests/audio/fixtures/m4a'
& $packagedExe --ci-smoke-test
if ($LASTEXITCODE -ne 0) { throw "packaged BrockDJ smoke test failed with exit code $LASTEXITCODE" }
$env:BROCKDJ_BEAT_THIS_SMALL_PATH = ''
& $packagedExe --beat-this-smoke
if ($LASTEXITCODE -ne 0) { throw "packaged Beat This CPU smoke test failed with exit code $LASTEXITCODE" }
$env:BROCKDJ_LINKSEG_FIXTURES = Join-Path $repoRoot 'tests/analysis/fixtures/linkseg'
& $packagedExe --linkseg-smoke
if ($LASTEXITCODE -ne 0) { throw "packaged LinkSeg CPU smoke test failed with exit code $LASTEXITCODE" }
