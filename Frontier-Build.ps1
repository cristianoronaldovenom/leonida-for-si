#requires -Version 5.1
[CmdletBinding()]
param(
    [switch]$Initialize,
    [switch]$Validate,
    [switch]$ValidateOnly,
    [switch]$GpuSmoke
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($ValidateOnly -and ($Validate -or $GpuSmoke)) { throw 'ValidateOnly is separate from Validate and GpuSmoke.' }
$root = $PSScriptRoot
$relative = 'upstream/VIctory-NVIDIA'
$source = Join-Path $root $relative
$target = Join-Path $root 'frontier-build'
$receiptName = if ($ValidateOnly) { 'validation-receipt.json' } else { 'build-receipt.json' }
$oldReceipt = Join-Path $target $receiptName
if (Test-Path -LiteralPath $oldReceipt) { Remove-Item -LiteralPath $oldReceipt -Force }
function Invoke-Checked {
    param([string]$Program, [string[]]$Arguments)
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw ('{0} failed with exit code {1}' -f $Program, $LASTEXITCODE) }
}
function Find-RequiredTool([string]$Name) {
    $tool = Get-Command $Name -CommandType Application -ErrorAction Stop | Select-Object -First 1
    return $tool.Source
}
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT -or -not [Environment]::Is64BitOperatingSystem) {
    throw 'Frontier builds are supported only on 64-bit Windows.'
}
$architecture = $env:PROCESSOR_ARCHITECTURE
if ($architecture -ne 'AMD64' -or $env:PROCESSOR_ARCHITEW6432 -eq 'ARM64') {
    throw 'Use a native x64 Windows PowerShell session; ARM64 is not qualified.'
}
$git = Find-RequiredTool 'git.exe'
$parentCommit = @(Invoke-Checked $git @('-C', $root, 'rev-parse', 'HEAD'))[0]
# Check parent tracked files independently of the initialized submodule.
# The pinned submodule is checked explicitly below, including untracked files.
$tracked = @(Invoke-Checked $git @('-C', $root, 'status', '--porcelain', '--untracked-files=no', '--ignore-submodules=all'))
if ($tracked.Count -ne 0) { throw ('Tracked parent source changed: ' + ($tracked -join '; ')) }
$rustup = Find-RequiredTool 'rustup.exe'
$cargo = Find-RequiredTool 'cargo.exe'
$entry = @(Invoke-Checked $git @('-C', $root, 'ls-tree', 'HEAD', '--', $relative))
if ($entry.Count -ne 1 -or $entry[0] -notmatch '^160000 commit ([0-9a-f]{40})\s') {
    throw 'Cannot identify the committed upstream Git submodule pin.'
}
$pin = $Matches[1]
if ($Initialize -and -not (Test-Path -LiteralPath (Join-Path $source 'Cargo.toml') -PathType Leaf)) {
    Invoke-Checked $git @('-C', $root, 'submodule', 'update', '--init', '--', $relative)
}
if (-not (Test-Path -LiteralPath (Join-Path $source 'Cargo.toml') -PathType Leaf)) {
    throw 'Upstream source is absent. Run this script with -Initialize, or initialize the Git submodule first.'
}
$actual = @(Invoke-Checked $git @('-C', $source, 'rev-parse', 'HEAD'))
if ($actual.Count -ne 1 -or $actual[0] -ne $pin) { throw 'Upstream checkout differs from the committed revision. Refusing an ambiguous build.' }
$dirty = @(Invoke-Checked $git @('-C', $source, 'status', '--porcelain', '--untracked-files=normal'))
if ($dirty.Count -ne 0) { throw 'Upstream source has uncommitted changes. Preserve them separately before building Frontier.' }
$manifest = Join-Path $source 'rust-toolchain.toml'
$channel = Select-String -LiteralPath $manifest -Pattern '^\s*channel\s*=\s*"([0-9.]+)"\s*$' | Select-Object -First 1
if ($null -eq $channel) { throw 'Cannot read pinned Rust toolchain version.' }
$version = $channel.Matches[0].Groups[1].Value
$triple = 'x86_64-pc-windows-msvc'
$toolchain = $version + '-' + $triple
$overlay = Join-Path $root 'frontier-patches/shader-cache-prefix.patch'
if (-not (Test-Path -LiteralPath $overlay -PathType Leaf)) { throw 'Missing Frontier engine overlay.' }
$lintPatch = Join-Path $root 'frontier-patches/upstream-lint-fixes.patch'
$worktree = Join-Path $target ('source-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $target | Out-Null
Invoke-Checked $git @('-C', $source, 'worktree', 'add', '--detach', $worktree, $pin)
try {
    # Git for Windows can check patches out with CRLF. Apply canonical LF bytes.
    $patchDirectory = Join-Path $target ('patches-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $patchDirectory | Out-Null
    $utf8 = New-Object System.Text.UTF8Encoding($false, $true)
    $lf = [string][char]10
    $crlf = [string][char]13 + $lf
    $normalizedOverlay = Join-Path $patchDirectory 'shader-cache-prefix.patch'
    $normalizedLint = Join-Path $patchDirectory 'upstream-lint-fixes.patch'
    [IO.File]::WriteAllText($normalizedOverlay, [IO.File]::ReadAllText($overlay).Replace($crlf, $lf), $utf8)
    [IO.File]::WriteAllText($normalizedLint, [IO.File]::ReadAllText($lintPatch).Replace($crlf, $lf), $utf8)
    $overlayHash = (Get-FileHash -LiteralPath $normalizedOverlay -Algorithm SHA256).Hash
    $lintPatchHash = (Get-FileHash -LiteralPath $normalizedLint -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedOverlay)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedOverlay)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedLint)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedLint)
    $renderPatch = Join-Path $root 'frontier-patches/render-queue.patch'
    $normalizedRender = Join-Path $patchDirectory 'render-queue.patch'
    [IO.File]::WriteAllText($normalizedRender, [IO.File]::ReadAllText($renderPatch).Replace($crlf, $lf), $utf8)
    $renderPatchHash = (Get-FileHash -LiteralPath $normalizedRender -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedRender)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedRender)
    $memoryPatch = Join-Path $root 'frontier-patches/recycler-pressure.patch'
    $normalizedMemory = Join-Path $patchDirectory 'recycler-pressure.patch'
    [IO.File]::WriteAllText($normalizedMemory, [IO.File]::ReadAllText($memoryPatch).Replace($crlf, $lf), $utf8)
    $memoryPatchHash = (Get-FileHash -LiteralPath $normalizedMemory -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedMemory)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedMemory)
    $measurementPatch = Join-Path $root 'frontier-patches/present-outcomes.patch'
    $normalizedMeasurement = Join-Path $patchDirectory 'present-outcomes.patch'
    [IO.File]::WriteAllText($normalizedMeasurement, [IO.File]::ReadAllText($measurementPatch).Replace($crlf, $lf), $utf8)
    $measurementPatchHash = (Get-FileHash -LiteralPath $normalizedMeasurement -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedMeasurement)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedMeasurement)
    $copyPressurePatch = Join-Path $root 'frontier-patches/copy-queue-pressure.patch'
    $normalizedCopyPressure = Join-Path $patchDirectory 'copy-queue-pressure.patch'
    [IO.File]::WriteAllText($normalizedCopyPressure, [IO.File]::ReadAllText($copyPressurePatch).Replace($crlf, $lf), $utf8)
    $copyPressureHash = (Get-FileHash -LiteralPath $normalizedCopyPressure -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedCopyPressure)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedCopyPressure)
    $stabilityPatch = Join-Path $root 'frontier-patches/present-pipeline-stability.patch'
    $normalizedStability = Join-Path $patchDirectory 'present-pipeline-stability.patch'
    [IO.File]::WriteAllText($normalizedStability, [IO.File]::ReadAllText($stabilityPatch).Replace($crlf, $lf), $utf8)
    $stabilityHash = (Get-FileHash -LiteralPath $normalizedStability -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedStability)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedStability)
    $capacityPatch = Join-Path $root 'frontier-patches/worker-capacity-and-fence.patch'
    $normalizedCapacity = Join-Path $patchDirectory 'worker-capacity-and-fence.patch'
    [IO.File]::WriteAllText($normalizedCapacity, [IO.File]::ReadAllText($capacityPatch).Replace($crlf, $lf), $utf8)
    $capacityHash = (Get-FileHash -LiteralPath $normalizedCapacity -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedCapacity)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedCapacity)
    $texturePatch = Join-Path $root 'frontier-patches/texture-streaming-integrity.patch'
    $normalizedTexture = Join-Path $patchDirectory 'texture-streaming-integrity.patch'
    [IO.File]::WriteAllText($normalizedTexture, [IO.File]::ReadAllText($texturePatch).Replace($crlf, $lf), $utf8)
    $textureHash = (Get-FileHash -LiteralPath $normalizedTexture -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedTexture)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedTexture)
    $graphPatch = Join-Path $root 'frontier-patches/v2-graph-integration.patch'
    $normalizedGraph = Join-Path $patchDirectory 'v2-graph-integration.patch'
    [IO.File]::WriteAllText($normalizedGraph, [IO.File]::ReadAllText($graphPatch).Replace($crlf, $lf), $utf8)
    $graphPatchHash = (Get-FileHash -LiteralPath $normalizedGraph -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedGraph)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedGraph)
    $graphSource = Join-Path $root 'frontier-v2/graph.rs'
    $graphDestination = Join-Path $worktree 'crates/victory-gpu/src/host/frontier_graph.rs'
    [IO.File]::WriteAllText($graphDestination, [IO.File]::ReadAllText($graphSource).Replace($crlf, $lf), $utf8)
    $graphSourceHash = (Get-FileHash -LiteralPath $graphDestination -Algorithm SHA256).Hash
    $executionPatch = Join-Path $root 'frontier-patches/native-execution-budget.patch'
    $normalizedExecution = Join-Path $patchDirectory 'native-execution-budget.patch'
    [IO.File]::WriteAllText($normalizedExecution, [IO.File]::ReadAllText($executionPatch).Replace($crlf, $lf), $utf8)
    $executionHash = (Get-FileHash -LiteralPath $normalizedExecution -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedExecution)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedExecution)
    $testPatch = Join-Path $root 'frontier-patches/upstream-test-inventory.patch'
    $normalizedTests = Join-Path $patchDirectory 'upstream-test-inventory.patch'
    [IO.File]::WriteAllText($normalizedTests, [IO.File]::ReadAllText($testPatch).Replace($crlf, $lf), $utf8)
    $testHash = (Get-FileHash -LiteralPath $normalizedTests -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedTests)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedTests)
    $allocatorPatch = Join-Path $root 'frontier-patches/scratch-and-barrier-efficiency.patch'
    $normalizedAllocator = Join-Path $patchDirectory 'scratch-and-barrier-efficiency.patch'
    [IO.File]::WriteAllText($normalizedAllocator, [IO.File]::ReadAllText($allocatorPatch).Replace($crlf, $lf), $utf8)
    $allocatorHash = (Get-FileHash -LiteralPath $normalizedAllocator -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedAllocator)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedAllocator)
    $recordingPatch = Join-Path $root 'frontier-patches/command-recording-scheduler.patch'
    $normalizedRecording = Join-Path $patchDirectory 'command-recording-scheduler.patch'
    [IO.File]::WriteAllText($normalizedRecording, [IO.File]::ReadAllText($recordingPatch).Replace($crlf, $lf), $utf8)
    $recordingHash = (Get-FileHash -LiteralPath $normalizedRecording -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedRecording)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedRecording)
    $shaderFixturePatch = Join-Path $root 'frontier-patches/live-shader-barrier-fixture.patch'
    $normalizedShaderFixture = Join-Path $patchDirectory 'live-shader-barrier-fixture.patch'
    [IO.File]::WriteAllText($normalizedShaderFixture, [IO.File]::ReadAllText($shaderFixturePatch).Replace($crlf, $lf), $utf8)
    $shaderFixtureHash = (Get-FileHash -LiteralPath $normalizedShaderFixture -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedShaderFixture)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedShaderFixture)
    $queuesPatch = Join-Path $root 'frontier-patches/native-queue-qualification.patch'
    $normalizedQueues = Join-Path $patchDirectory 'native-queue-qualification.patch'
    [IO.File]::WriteAllText($normalizedQueues, [IO.File]::ReadAllText($queuesPatch).Replace($crlf, $lf), $utf8)
    $queuesPatchHash = (Get-FileHash -LiteralPath $normalizedQueues -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedQueues)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedQueues)
    $queueModule = Join-Path $worktree 'crates/victory-gpu/src/frontier_queues.rs'
    $queueExample = Join-Path $worktree 'crates/victory-gpu/examples/frontier_queue_smoke.rs'
    [IO.File]::WriteAllText($queueModule, [IO.File]::ReadAllText((Join-Path $root 'frontier-v2/native_queues.rs')).Replace($crlf, $lf), $utf8)
    [IO.File]::WriteAllText($queueExample, [IO.File]::ReadAllText((Join-Path $root 'frontier-v2/queue_smoke.rs')).Replace($crlf, $lf), $utf8)
    $queueModuleHash = (Get-FileHash -LiteralPath $queueModule -Algorithm SHA256).Hash
    $queueExampleHash = (Get-FileHash -LiteralPath $queueExample -Algorithm SHA256).Hash
    $backPoolPatch = Join-Path $root 'frontier-patches/backing-list-pool.patch'
    $normalizedBackPool = Join-Path $patchDirectory 'backing-list-pool.patch'
    [IO.File]::WriteAllText($normalizedBackPool, [IO.File]::ReadAllText($backPoolPatch).Replace($crlf, $lf), $utf8)
    $backPoolHash = (Get-FileHash -LiteralPath $normalizedBackPool -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedBackPool)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedBackPool)
    # Replace the upstream title-derived fixture, not the asset policy.
    # Do not copy its embedded bytes into this repository or into a diff file.
    $nativeFile = Join-Path $worktree 'crates/victory-shader/src/native.rs'
    $nativeText = [IO.File]::ReadAllText($nativeFile).Replace($crlf, $lf)
    $fixturePattern = '(?ms)^    /// One the title handed over[^\n]*\n    #\[test\]\n    fn loose_metadata_reads_version_0x403\(\) \{\n.*?^    \}\n'
    $fixtureRegex = [regex]::new($fixturePattern)
    if ($fixtureRegex.Matches($nativeText).Count -ne 1) { throw 'Expected exactly one upstream metadata fixture.' }
    $syntheticFixture = @'
    /// Synthetic metadata: independently constructed from the documented record schema.
    #[test]
    fn loose_metadata_reads_version_0x403() {
        let mut meta = vec![0u8; FSPX_RECORDS];
        meta[0..4].copy_from_slice(&0x403u32.to_le_bytes());
        meta[8..12].copy_from_slice(&16u32.to_le_bytes());
        meta[20..24].copy_from_slice(&[0x40, 0, 4, 0]);
        for kind in [1u8, 0, 3, 2] {
            meta.extend(record(0x41, kind, 3, u32::from(kind) * 4, u32::from(kind), 4, kind, kind));
        }
        meta.extend(record(0x43, 0, 0, 0, 0, 0, 0, 0));
        let size = (meta.len() - 0x14) as u32;
        meta[4..8].copy_from_slice(&size.to_le_bytes());
        let m = loose_metadata(&meta).unwrap();
        assert_eq!((m.version, m.code_dwords, m.used.len()), (0x403, 16, 4));
        assert_eq!(m.used.iter().map(|u| u.kind).collect::<Vec<_>>(),
            [ResourceType::Sampler, ResourceType::Srv, ResourceType::Uav, ResourceType::Cbv]);
        meta.push(0);
        assert!(loose_metadata(&meta).is_err());
    }
'@
    $nativeText = $fixtureRegex.Replace($nativeText, $syntheticFixture.Replace($crlf, $lf) + $lf, 1)
    [IO.File]::WriteAllText($nativeFile, $nativeText, $utf8)
    $syntheticMetadataSourceHash = (Get-FileHash -LiteralPath $nativeFile -Algorithm SHA256).Hash
    $retirePatch = Join-Path $root 'frontier-patches/fence-indexed-uav-retirement.patch'
    $normalizedRetire = Join-Path $patchDirectory 'fence-indexed-uav-retirement.patch'
    [IO.File]::WriteAllText($normalizedRetire, [IO.File]::ReadAllText($retirePatch).Replace($crlf, $lf), $utf8)
    $retireHash = (Get-FileHash -LiteralPath $normalizedRetire -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedRetire)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedRetire)
    $fastSubmitPatch = Join-Path $root 'frontier-patches/ready-submit-and-mapping-preflight.patch'
    $normalizedFastSubmit = Join-Path $patchDirectory 'ready-submit-and-mapping-preflight.patch'
    [IO.File]::WriteAllText($normalizedFastSubmit, [IO.File]::ReadAllText($fastSubmitPatch).Replace($crlf, $lf), $utf8)
    $fastSubmitHash = (Get-FileHash -LiteralPath $normalizedFastSubmit -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedFastSubmit)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedFastSubmit)
    $descriptorPatch = Join-Path $root 'frontier-patches/descriptor-work-union.patch'
    $normalizedDescriptor = Join-Path $patchDirectory 'descriptor-work-union.patch'
    [IO.File]::WriteAllText($normalizedDescriptor, [IO.File]::ReadAllText($descriptorPatch).Replace($crlf, $lf), $utf8)
    $descriptorHash = (Get-FileHash -LiteralPath $normalizedDescriptor -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedDescriptor)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedDescriptor)
    $rangePatch = Join-Path $root 'frontier-patches/range-lock-and-remap-fastpath.patch'
    $normalizedRange = Join-Path $patchDirectory 'range-lock-and-remap-fastpath.patch'
    [IO.File]::WriteAllText($normalizedRange, [IO.File]::ReadAllText($rangePatch).Replace($crlf, $lf), $utf8)
    $rangeHash = (Get-FileHash -LiteralPath $normalizedRange -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedRange)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedRange)
    $mappingUnionPatch = Join-Path $root 'frontier-patches/windows-mapping-range-union.patch'
    $normalizedMappingUnion = Join-Path $patchDirectory 'windows-mapping-range-union.patch'
    [IO.File]::WriteAllText($normalizedMappingUnion, [IO.File]::ReadAllText($mappingUnionPatch).Replace($crlf, $lf), $utf8)
    $mappingUnionHash = (Get-FileHash -LiteralPath $normalizedMappingUnion -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedMappingUnion)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedMappingUnion)
    $adaptiveBudgetPatch = Join-Path $root 'frontier-patches/adaptive-device-memory.patch'
    $normalizedAdaptiveBudget = Join-Path $patchDirectory 'adaptive-device-memory.patch'
    [IO.File]::WriteAllText($normalizedAdaptiveBudget, [IO.File]::ReadAllText($adaptiveBudgetPatch).Replace($crlf, $lf), $utf8)
    $adaptiveBudgetHash = (Get-FileHash -LiteralPath $normalizedAdaptiveBudget -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedAdaptiveBudget)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedAdaptiveBudget)
    $pipelineTimingPatch = Join-Path $root 'frontier-patches/pipeline-timing-view.patch'
    $normalizedPipelineTiming = Join-Path $patchDirectory 'pipeline-timing-view.patch'
    [IO.File]::WriteAllText($normalizedPipelineTiming, [IO.File]::ReadAllText($pipelineTimingPatch).Replace($crlf, $lf), $utf8)
    $pipelineTimingHash = (Get-FileHash -LiteralPath $normalizedPipelineTiming -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedPipelineTiming)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedPipelineTiming)
    $sendPoolPatch = Join-Path $root 'frontier-patches/send-pool-production.patch'
    $normalizedSendPool = Join-Path $patchDirectory 'send-pool-production.patch'
    [IO.File]::WriteAllText($normalizedSendPool, [IO.File]::ReadAllText($sendPoolPatch).Replace($crlf, $lf), $utf8)
    $sendPoolHash = (Get-FileHash -LiteralPath $normalizedSendPool -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedSendPool)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedSendPool)
    $batchPatch = Join-Path $root 'frontier-patches/frame-worker-batching.patch'
    $normalizedBatch = Join-Path $patchDirectory 'frame-worker-batching.patch'
    [IO.File]::WriteAllText($normalizedBatch, [IO.File]::ReadAllText($batchPatch).Replace($crlf, $lf), $utf8)
    $batchHash = (Get-FileHash -LiteralPath $normalizedBatch -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedBatch)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedBatch)
    $presentRingPatch = Join-Path $root 'frontier-patches/present-slot-ring.patch'
    $normalizedPresentRing = Join-Path $patchDirectory 'present-slot-ring.patch'
    [IO.File]::WriteAllText($normalizedPresentRing, [IO.File]::ReadAllText($presentRingPatch).Replace($crlf, $lf), $utf8)
    $presentRingHash = (Get-FileHash -LiteralPath $normalizedPresentRing -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedPresentRing)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedPresentRing)
    $streamRegistryPatch = Join-Path $root 'frontier-patches/texture-stream-registry.patch'
    $normalizedStreamRegistry = Join-Path $patchDirectory 'texture-stream-registry.patch'
    [IO.File]::WriteAllText($normalizedStreamRegistry, [IO.File]::ReadAllText($streamRegistryPatch).Replace($crlf, $lf), $utf8)
    $streamRegistryHash = (Get-FileHash -LiteralPath $normalizedStreamRegistry -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedStreamRegistry)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedStreamRegistry)
    $pieceMergePatch = Join-Path $root 'frontier-patches/sparse-piece-merge.patch'
    $normalizedPieceMerge = Join-Path $patchDirectory 'sparse-piece-merge.patch'
    [IO.File]::WriteAllText($normalizedPieceMerge, [IO.File]::ReadAllText($pieceMergePatch).Replace($crlf, $lf), $utf8)
    $pieceMergeHash = (Get-FileHash -LiteralPath $normalizedPieceMerge -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedPieceMerge)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedPieceMerge)
    $uploadFastPatch = Join-Path $root 'frontier-patches/default-upload-fastpath.patch'
    $normalizedUploadFast = Join-Path $patchDirectory 'default-upload-fastpath.patch'
    [IO.File]::WriteAllText($normalizedUploadFast, [IO.File]::ReadAllText($uploadFastPatch).Replace($crlf, $lf), $utf8)
    $uploadFastHash = (Get-FileHash -LiteralPath $normalizedUploadFast -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedUploadFast)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedUploadFast)
    $earlyCopyPatch = Join-Path $root 'frontier-patches/early-copy-handoff.patch'
    $normalizedEarlyCopy = Join-Path $patchDirectory 'early-copy-handoff.patch'
    [IO.File]::WriteAllText($normalizedEarlyCopy, [IO.File]::ReadAllText($earlyCopyPatch).Replace($crlf, $lf), $utf8)
    $earlyCopyHash = (Get-FileHash -LiteralPath $normalizedEarlyCopy -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedEarlyCopy)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedEarlyCopy)
    $pipelineIsolationPatch = Join-Path $root 'frontier-patches/pipeline-isolation.patch'
    $normalizedPipelineIsolation = Join-Path $patchDirectory 'pipeline-isolation.patch'
    [IO.File]::WriteAllText($normalizedPipelineIsolation, [IO.File]::ReadAllText($pipelineIsolationPatch).Replace($crlf, $lf), $utf8)
    $pipelineIsolationHash = (Get-FileHash -LiteralPath $normalizedPipelineIsolation -Algorithm SHA256).Hash
    Invoke-Checked $git @('-C', $worktree, 'apply', '--check', '--', $normalizedPipelineIsolation)
    Invoke-Checked $git @('-C', $worktree, 'apply', '--', $normalizedPipelineIsolation)
    Invoke-Checked $git @('-C', $worktree, 'diff', '--check')
    Push-Location -LiteralPath $worktree
    try {
    if ($Initialize) {
        Invoke-Checked $rustup @('toolchain','install',$toolchain,'--profile','minimal','--component','clippy','--component','rustfmt')
    }
    Invoke-Checked $rustup @('run',$toolchain,'rustc','--version')
    $common = @('+' + $toolchain)
    $destination = @('--target', $triple, '--target-dir', $target)
    if ($Validate -or $ValidateOnly) {
        Invoke-Checked $cargo ($common + @('clippy','--workspace','--all-targets','--locked') + $destination + @('--','-D','warnings'))
        Invoke-Checked $cargo ($common + @('clippy','--workspace','--all-targets','--all-features','--locked') + $destination + @('--','-D','warnings'))
        Invoke-Checked $cargo ($common + @('run','--locked','-p','victory-gpu','--example','frontier_queue_smoke') + $destination + @('--','--warp'))
        Invoke-Checked $cargo ($common + @('test','--workspace','--locked') + $destination)
    }
    $binaryHash = $null
    if (-not $ValidateOnly) {
    Invoke-Checked $cargo ($common + @('build','--release','--locked','-p','victory') + $destination)
    $exe = Join-Path $target "$triple/release/victory.exe"
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Release binary not found.' }
    Invoke-Checked $exe @('--help')
    if ($GpuSmoke) {
        Invoke-Checked $cargo ($common + @('run','--release','--locked','-p','victory-gpu','--example','list_memory') + $destination + @('--','--smoke'))
        Invoke-Checked $cargo ($common + @('run','--release','--locked','-p','victory-gpu','--example','frontier_queue_smoke') + $destination)
    }
    $binaryHash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    }
    $receipt = [ordered]@{
        parentCommit = $parentCommit
        upstreamCommit = $pin
        sendPoolProductionPatchSha256 = $sendPoolHash
        frameWorkerBatchingPatchSha256 = $batchHash
        presentSlotRingPatchSha256 = $presentRingHash
        textureStreamRegistryPatchSha256 = $streamRegistryHash
        sparsePieceMergePatchSha256 = $pieceMergeHash
        defaultUploadFastpathPatchSha256 = $uploadFastHash
        earlyCopyHandoffPatchSha256 = $earlyCopyHash
        pipelineIsolationPatchSha256 = $pipelineIsolationHash
        engineOverlaySha256 = $overlayHash
        upstreamLintPatchSha256 = $lintPatchHash
        renderQueuePatchSha256 = $renderPatchHash
        recyclerPressurePatchSha256 = $memoryPatchHash
        presentOutcomesPatchSha256 = $measurementPatchHash
        copyQueuePressurePatchSha256 = $copyPressureHash
        presentPipelineStabilityPatchSha256 = $stabilityHash
        workerCapacityPatchSha256 = $capacityHash
        textureStreamingPatchSha256 = $textureHash
        v2GraphPatchSha256 = $graphPatchHash
        v2GraphSourceSha256 = $graphSourceHash
        nativeExecutionPatchSha256 = $executionHash
        upstreamTestInventoryPatchSha256 = $testHash
        scratchBarrierPatchSha256 = $allocatorHash
        commandRecordingPatchSha256 = $recordingHash
        shaderBarrierFixtureSha256 = $shaderFixtureHash
        nativeQueuePatchSha256 = $queuesPatchHash
        backingListPoolPatchSha256 = $backPoolHash
        nativeQueueModuleSha256 = $queueModuleHash
        syntheticMetadataSourceSha256 = $syntheticMetadataSourceHash
        uavRetirementPatchSha256 = $retireHash
        fastSubmitAndMappingPatchSha256 = $fastSubmitHash
        descriptorWorkPatchSha256 = $descriptorHash
        rangeLockPatchSha256 = $rangeHash
        mappingUnionPatchSha256 = $mappingUnionHash
        adaptiveDeviceMemoryPatchSha256 = $adaptiveBudgetHash
        pipelineTimingPatchSha256 = $pipelineTimingHash
        nativeQueueExampleSha256 = $queueExampleHash
        warpQueueQualificationPassed = [bool]($Validate -or $ValidateOnly)
        defaultAdapterQueueQualificationPassed = [bool]$GpuSmoke
        toolchain = $toolchain
        binarySha256 = $binaryHash
        workspaceValidationPassed = [bool]($Validate -or $ValidateOnly)
        cliSmokePassed = (-not $ValidateOnly)
        gpuSmokePassed = [bool]$GpuSmoke
        gameCompatibilityVerified = $false
    }
    $currentCommit = @(Invoke-Checked $git @('-C', $root, 'rev-parse', 'HEAD'))[0]
    $trackedAfter = @(Invoke-Checked $git @('-C', $root, 'status', '--porcelain', '--untracked-files=no', '--ignore-submodules=all'))
    $upstreamAfter = @(Invoke-Checked $git @('-C', $source, 'rev-parse', 'HEAD'))[0]
    $upstreamDirtyAfter = @(Invoke-Checked $git @('-C', $source, 'status', '--porcelain', '--untracked-files=normal'))
    if ($currentCommit -ne $parentCommit -or $trackedAfter.Count -ne 0 -or $upstreamAfter -ne $pin -or $upstreamDirtyAfter.Count -ne 0) {
        throw ('Source changed during qualification; no receipt published. Parent: ' + ($trackedAfter -join '; ') + ' Upstream: ' + ($upstreamDirtyAfter -join '; '))
    }
    $receiptTemp = Join-Path $target ($receiptName + '.' + [guid]::NewGuid().ToString('N') + '.tmp')
    try {
        $receipt | ConvertTo-Json | Set-Content -LiteralPath $receiptTemp -Encoding UTF8
        Move-Item -LiteralPath $receiptTemp -Destination (Join-Path $target $receiptName) -Force
    } finally {
        if (Test-Path -LiteralPath $receiptTemp) { Remove-Item -LiteralPath $receiptTemp -Force }
    }
    if ($ValidateOnly) { Write-Host 'Workspace validation passed.' } else { Write-Host ('Built: ' + $exe) }
    } finally { Pop-Location }
} finally {
    try {
        Invoke-Checked $git @('-C', $source, 'worktree', 'remove', '--force', $worktree)
    } finally {
        if ($null -ne (Get-Variable patchDirectory -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath $patchDirectory)) {
            Remove-Item -LiteralPath $patchDirectory -Recurse -Force
        }
    }
}
