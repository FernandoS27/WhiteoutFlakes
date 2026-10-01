# Runs the interchange oracles (FBX_OBJ_DESIGN §11) over one model file: 3ds Max
# (Autodesk's own FBX reader) and Blender, each importing it headless and
# dumping what it made of it beside the file.
#
#   scripts/interchange-oracle.ps1 -Model out.fbx [-Frames 0,10,20] [-NoMax] [-NoBlender]
#
# Neither tool is vendored or required: each is skipped with a note when its
# install is not where the parameters say.
param(
    [Parameter(Mandatory)] [string]$Model,
    [string]$Frames = '',
    [string]$MaxBatch = 'D:\Programs\Autodesk\3ds Max 2027\3dsmaxbatch.exe',
    [string]$Blender = 'C:\Program Files\Blender Foundation\Blender 5.2\blender.exe',
    [switch]$NoMax,
    [switch]$NoBlender
)
$ErrorActionPreference = 'Continue'
$model = (Resolve-Path $Model).Path
$base = [IO.Path]::ChangeExtension($model, $null).TrimEnd('.')

if (-not $NoMax) {
    if (Test-Path $MaxBatch) {
        $env:WDX_ORACLE_IN = $model
        $env:WDX_ORACLE_OUT = "$base.max.txt"
        $env:WDX_ORACLE_FRAMES = $Frames
        if (Test-Path $env:WDX_ORACLE_OUT) { Remove-Item $env:WDX_ORACLE_OUT }
        & $MaxBatch (Join-Path $PSScriptRoot 'oracle\max_dump.ms') 2>&1 | Out-Null
        if (Test-Path $env:WDX_ORACLE_OUT) { "max: $env:WDX_ORACLE_OUT" } else { "max: NO DUMP for $model" }
    } else {
        "max: skipped ($MaxBatch not found)"
    }
}
if (-not $NoBlender) {
    if (Test-Path $Blender) {
        $frameArgs = if ($Frames) { $Frames -split ',' } else { @() }
        & $Blender -b --factory-startup --python (Join-Path $PSScriptRoot 'oracle\blender_dump.py') -- $model "$base.blender.json" @frameArgs 2>&1 |
            Select-String '\[oracle\]' | ForEach-Object { "blender: $($_.Line)" }
    } else {
        "blender: skipped ($Blender not found)"
    }
}
