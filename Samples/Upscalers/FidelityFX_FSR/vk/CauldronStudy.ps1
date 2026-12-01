# Shared staging, recovery and case reuse for the Vulkan studies.
function Save-CauldronJson($Path, $Value) {
    $pending = "$Path.tmp"
    $Value | ConvertTo-Json -Depth 40 -Compress | Set-Content -LiteralPath $pending -Encoding utf8
    Move-Item -LiteralPath $pending -Destination $Path -Force
}

function Restore-CauldronFiles($Study) {
    if (!(Test-Path -LiteralPath $Study.Recovery)) { return }
    $saved = Get-Content -LiteralPath $Study.Recovery -Raw | ConvertFrom-Json
    [IO.File]::WriteAllBytes($Study.Dll, [Convert]::FromBase64String($saved.dll))
    [IO.File]::WriteAllBytes($Study.Config, [Convert]::FromBase64String($saved.config))
    Remove-Item -LiteralPath $Study.Recovery
}

function Open-CauldronStudy($BinaryDir, [switch]$LockOnly) {
    $bin = (Resolve-Path -LiteralPath $BinaryDir).Path
    $study = @{
        BinaryDir = $bin
        Recovery = Join-Path $bin '.cauldron-study-recovery.json'
        Dll = Join-Path $bin 'CauldronFidelityFXShadowVulkan.dll'
        Config = Join-Path $bin 'configs/fsrapiconfig.json'
        Lock = [IO.File]::Open((Join-Path $bin '.cauldron-study.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    }
    try {
        $exe = Join-Path $bin 'FidelityFX_FSR.exe'
        if (Get-Process FidelityFX_FSR -ErrorAction SilentlyContinue | Where-Object { !$_.Path -or $_.Path -eq $exe }) {
            throw 'Cauldron is still running from this runtime. Wait for it to exit before resuming.'
        }
        Restore-CauldronFiles $study
        if (!$LockOnly) {
            Save-CauldronJson $study.Recovery @{
                dll = [Convert]::ToBase64String([IO.File]::ReadAllBytes($study.Dll))
                config = [Convert]::ToBase64String([IO.File]::ReadAllBytes($study.Config))
            }
        }
        return $study
    } catch {
        $study.Lock.Dispose()
        throw
    }
}

function Close-CauldronStudy($Study) {
    try { Restore-CauldronFiles $Study } finally { $Study.Lock.Dispose() }
}

function Get-CauldronKey($Value) {
    $bytes = [Text.Encoding]::UTF8.GetBytes(($Value | ConvertTo-Json -Depth 40 -Compress))
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes))
}

function Get-CauldronInputs($Study, $Scenes, $CacheScope, $ExtraInputs) {
    $bin = $Study.BinaryDir
    $files = @(
        Get-ChildItem -LiteralPath $bin -File | Where-Object { $_.Extension -in '.dll','.exe' -and $_.FullName -ne $Study.Dll }
        Get-ChildItem -LiteralPath "$bin/configs","$bin/shaders" -File -Recurse
        Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.ps1' -File
        $config = Get-Content -LiteralPath $Study.Config -Raw | ConvertFrom-Json -AsHashtable
        $content = $config['FidelityFX FSR FFXAPI'].Content
        foreach ($asset in @($content.DiffuseIBL, $content.SpecularIBL)) {
            if ($asset) { Get-Item -LiteralPath (Join-Path $bin $asset) }
        }
        foreach ($scene in $Scenes) {
            $file = Get-Item -LiteralPath $scene
            $file
            if ($file.Extension -ne '.gltf') { throw 'Resume supports glTF scenes with local buffer and image dependencies.' }
            $gltf = Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json
            foreach ($uri in @($gltf.buffers.uri) + @($gltf.images.uri)) {
                if (!$uri -or $uri.StartsWith('data:')) { continue }
                if ([uri]::IsWellFormedUriString($uri, 'Absolute')) { throw "Non-local glTF dependency: $uri" }
                Get-Item -LiteralPath (Join-Path $file.DirectoryName ([uri]::UnescapeDataString($uri)))
            }
        }
        foreach ($inputPath in $ExtraInputs) {
            $item = Get-Item -LiteralPath $inputPath
            if ($item.PSIsContainer) { Get-ChildItem -LiteralPath $item.FullName -File -Recurse } else { $item }
        }
    )
    $hashes = @(foreach ($path in ($files.FullName | Sort-Object -Unique)) {
        "$path=$((Get-FileHash -LiteralPath $path).Hash)"
    })
    $gpu = @(Get-CimInstance Win32_VideoController | Sort-Object PNPDeviceID |
        Select-Object Name, PNPDeviceID, DriverVersion)
    if (!$gpu) { throw 'Cannot fingerprint the display adapters for result reuse.' }
    Get-CauldronKey @($CacheScope, $gpu, $hashes)
}

function Get-CauldronEvidence($Directory, [bool]$Capture) {
    $results = @(Get-ChildItem -LiteralPath $Directory -Filter '*perf*.json' -File)
    $images = @(Get-ChildItem -LiteralPath $Directory -Filter '*.png' -File)
    $settings = Join-Path $Directory 'settings.json'
    if ($results.Count -ne 1 -or $images.Count -ne [int]$Capture -or !(Test-Path -LiteralPath $settings)) { return }
    foreach ($path in @($settings) + $results.FullName + $images.FullName) {
        if ($path) { (Get-FileHash -LiteralPath $path).Hash }
    }
}

function Invoke-CauldronCase($Study, $Common, $Arguments, $Bridge, $BridgeHash, $Provenance,
                             $InputKey, [int]$Retries, [bool]$Compact) {
    $directory = $Arguments.Output
    $marker = Join-Path $directory 'workflow-case.json'
    $key = $null
    if ($InputKey) {
        $bound = [ordered]@{}
        foreach ($name in (@($Common.Keys) + @($Arguments.Keys) | Sort-Object)) {
            if ($name -ne 'Output') {
                $bound[$name] = if ($Arguments.ContainsKey($name)) { $Arguments[$name] } else { $Common[$name] }
            }
        }
        $key = Get-CauldronKey @($InputKey, $BridgeHash, $bound)
        if (Test-Path -LiteralPath $marker) {
            $old = Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json -ErrorAction SilentlyContinue
            $evidence = @(Get-CauldronEvidence $directory $Common.Capture)
            if ($old.key -eq $key -and $evidence -and ($old.evidence -join ',') -eq ($evidence -join ',')) {
                "reused $(Split-Path -Leaf $directory)"
                return
            }
        }
    }
    for ($attempt = 0; $attempt -le $Retries; ++$attempt) {
        if (Test-Path -LiteralPath $directory) {
            if (!$key -and !$attempt) { throw "Output already exists: $directory" }
            Rename-Item -LiteralPath $directory -NewName "$(Split-Path -Leaf $directory).previous-$([guid]::NewGuid().ToString('N'))"
        }
        Copy-Item -LiteralPath $Bridge -Destination $Study.Dll -Force
        try {
            $result = & "$PSScriptRoot/Run-RtBenchmark.ps1" @Arguments @Common
        } catch {
            if ($attempt -eq $Retries -or $_.Exception.Message -notmatch '^Cauldron benchmark (exited|timed out)') { throw }
            "retry $(Split-Path -Leaf $directory) $($_.Exception.Message)"
            continue
        }
        Save-CauldronJson (Join-Path $directory $Provenance.name) $Provenance.data
        if ($key) {
            $evidence = @(Get-CauldronEvidence $directory $Common.Capture)
            if (!$evidence) { throw "Missing benchmark evidence: $directory" }
            Save-CauldronJson $marker @{ key = $key; evidence = $evidence }
        }
        if ($Compact) { "ran $(Split-Path -Leaf $directory)" } else { Split-Path -Leaf $directory; $result }
        return
    }
}
