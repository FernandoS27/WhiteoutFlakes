<#
.SYNOPSIS
The key map and the workspace tour (MAINTAINABILITY_REDESIGN_PLAN.md section 3.3):
what every hotkey does in each state below, and what each workspace switch
tells the model, as text files to compare between two viewers.

.DESCRIPTION
A state is a `--ui-shot` one: a panel, the arguments its row gives it (a
pointer, a held drag, a key pressed first), the model it needs and its
environment, and optionally the workspace the map is taken in
(`--key-map-workspace`). For each, the viewer runs every hotkey from that
state (`--key-map`, harness/key_map_check.h) and writes a line a key. A run
that cannot put the state back exits 4 and names the key to resume at; this
script starts the viewer again from there, so every line is of a key pressed
in the state itself.

Writes <Out>/<id>.txt for each state and <Out>/key-map.txt, all of them in
the table's order. With -Tour, the tour instead (`--workspace-tour`,
harness/workspace_tour_check.h) on each of its models: <Out>/tour-<id>.txt
and <Out>/tour.txt.

The settings file is copied beside the viewer as WhiteoutFlakes.ini, and
checked unchanged after the run: the harness saves whatever a key changes
into a copy beside its own output.

.PARAMETER Exe
The viewer.

.PARAMETER Settings
The settings file every run starts from (build-mr/gates/gate.ini).

.PARAMETER Out
The folder the files are written to.

.PARAMETER Model
The main model ($MAIN): the one the shot rows' coordinates are measured on.

.PARAMETER Root
NAME=path for the $NAME roots the rows' models name: CORPUS, SC2. SAMPLES is
resources/samples unless given.

.PARAMETER Filter
Only the states whose id starts with one of these (or is it, written =id).

.PARAMETER Jobs
Viewers at once.

.EXAMPLE
scripts/key-map.ps1 -Exe build-mr/baseline/g3/WhiteoutFlakes.exe -Settings build-mr/gates/gate.ini `
  -Out build-mr/gates/keys/g3 -Model C:/Corpus/Conversions/kaelthas.mdx `
  -Root CORPUS=C:/Corpus,SC2=build-mr/gates/models/sc2 -Jobs 6
#>
param(
    [string]$Exe = "",
    [string]$Settings = "",
    [string]$Out = "",
    [string]$Model = "",
    [string[]]$Root = @(),
    [string[]]$Filter = @(),
    [int]$Jobs = 4,
    [int]$TimeoutSeconds = 900,
    [switch]$Tour,
    [switch]$List
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot

# ---- The states ------------------------------------------------------------
# `ws` enters that workspace once the panel's state is set. The fixtures of
# section 3.3: each workspace as entered, with nothing and with something selected;
# Mesh, UV and Normals at each element level; each Workshop tool; a tool in
# hand of each of Mesh's kinds; Physics in each mode; Skin in each tool;
# Reposing open; the pointer over the UV and texture-animation canvases; the
# curve window and the animation manager; a drag in flight; a popup asking;
# an edit to undo and one to redo.
# Then the same workspaces again on a StarCraft II model, whose arms differ.
$states = @(
    @{ id = "preview";          panel = "edit-nodes"; ws = "preview" },
    @{ id = "nodes";            panel = "edit-nodes" },
    @{ id = "nodes-selected";   panel = "edit-nodes-selected" },
    @{ id = "materials";        panel = "edit-materials" },
    @{ id = "animations";       panel = "edit-anim" },
    @{ id = "animations-empty"; panel = "edit-nodes"; ws = "animations" },
    @{ id = "mesh";             panel = "edit-mesh" },
    @{ id = "mesh-empty";       panel = "edit-nodes"; ws = "mesh" },
    @{ id = "mesh-vertex";      panel = "edit-mesh-vertex" },
    @{ id = "mesh-edge";        panel = "edit-mesh-edge" },
    @{ id = "mesh-border";      panel = "edit-mesh-border" },
    @{ id = "mesh-polygon";     panel = "edit-mesh-polygon" },
    @{ id = "mesh-tool-preview"; panel = "edit-mesh-extrude" },
    @{ id = "mesh-tool-plane";  panel = "edit-mesh-slice" },
    @{ id = "mesh-tool-click";  panel = "edit-mesh-connect" },
    @{ id = "mesh-tool-create"; panel = "edit-mesh-create-place"; args = @("--ui-shot-pointer", "560", "430") },
    @{ id = "mesh-lattice";     panel = "edit-mesh-lattice" },
    @{ id = "mesh-moving";      panel = "edit-mesh-move" },
    @{ id = "mesh-drag-held";   panel = "edit-mesh-hinge-fast"; args = @("--ui-shot-drag", "479", "496", "479", "420") },
    @{ id = "skin";             panel = "edit-skin" },
    @{ id = "skin-empty";       panel = "edit-nodes"; ws = "skin" },
    @{ id = "skin-paint";       panel = "edit-skin"; args = @("--ui-shot-key", "b") },
    @{ id = "skin-envelopes";   panel = "edit-skin-envelope" },
    @{ id = "skin-pose";        panel = "edit-skin"; args = @("--ui-shot-key", "t") },
    @{ id = "profiles";         panel = "edit-profiles" },
    @{ id = "uv";               panel = "edit-uv" },
    @{ id = "uv-empty";         panel = "edit-nodes"; ws = "uv" },
    @{ id = "uv-vertex";        panel = "edit-uv"; args = @("--ui-shot-key", "1") },
    @{ id = "uv-edge";          panel = "edit-uv"; args = @("--ui-shot-key", "2") },
    @{ id = "uv-face";          panel = "edit-uv"; args = @("--ui-shot-key", "3") },
    @{ id = "uv-island";        panel = "edit-uv"; args = @("--ui-shot-key", "4") },
    @{ id = "uv-canvas";        panel = "edit-uv-hover"; args = @("--ui-shot-pointer", "500", "650") },
    @{ id = "normals";          panel = "edit-normals" },
    @{ id = "normals-vertex";   panel = "edit-normals"; args = @("--ui-shot-key", "1") },
    @{ id = "normals-edge";     panel = "edit-normals"; args = @("--ui-shot-key", "2") },
    @{ id = "normals-polygon";  panel = "edit-normals"; args = @("--ui-shot-key", "4") },
    @{ id = "normals-picked";   panel = "edit-normals"; args = @("--ui-shot-drag", "640", "450", "640", "450", "--ui-shot-drop") },
    @{ id = "physics";          panel = "edit-physics" },
    @{ id = "physics-cloth";    panel = "edit-physics-mode-cloth" },
    @{ id = "physics-test";     panel = "edit-physics-mode-test" },
    @{ id = "physics-simulate"; panel = "edit-physics-simulate" },
    @{ id = "physics-body";     panel = "edit-physics-body" },
    @{ id = "effects";          panel = "edit-effects"; model = '$CORPUS/MDL/Guldan/Guldan.mdx' },
    @{ id = "tvanim-canvas";    panel = "edit-tvanim"; args = @("--ui-shot-pointer", "365", "410") },
    @{ id = "curves";           panel = "edit-curves" },
    @{ id = "animation-manager"; panel = "edit-anim-dialog" },
    @{ id = "repose";           panel = "edit-nodes-repose"; model = '$CORPUS/MDL/Dark Soldier/DarkSoldier_Hero.mdx' },
    @{ id = "journal-undo";     panel = "edit-mesh-moved" },
    @{ id = "journal-redo";     panel = "edit-skin-undone" },
    @{ id = "asking-delete";    panel = "edit-materials-delete" },
    @{ id = "asking-unsaved";   panel = "edit-unsaved" },
    @{ id = "workshop";         panel = "edit-workshop" },
    @{ id = "workshop-transfer"; panel = "edit-workshop-transfer"; env = @{ WDX_WORKSHOP_DONOR = '$CORPUS/Conversions/monk.mdx' } },
    @{ id = "workshop-tracksets"; panel = "edit-workshop-tracksets" },
    @{ id = "workshop-stages";  panel = "edit-workshop-stages" },
    @{ id = "workshop-layers";  panel = "edit-workshop-layers" },
    @{ id = "workshop-reduce";  panel = "edit-workshop-reduce" },
    @{ id = "workshop-rescale"; panel = "edit-workshop-rescale" },
    @{ id = "workshop-merge";   panel = "edit-workshop-merge-placed" },
    @{ id = "workshop-portrait"; panel = "edit-workshop-portrait" },
    @{ id = "workshop-fracture"; panel = "edit-workshop-fracture" },
    @{ id = "workshop-extents"; panel = "edit-workshop-extents" },
    @{ id = "workshop-soft";    panel = "edit-workshop-soft"; model = '$SAMPLES/WaterElementalDE.wem' },
    @{ id = "workshop-reduce-bones"; panel = "edit-workshop-reduce-bones" },
    @{ id = "sc2-nodes";        panel = "edit-nodes"; model = '$SC2/marinetychus.m3' },
    @{ id = "sc2-mesh";         panel = "edit-nodes"; ws = "mesh"; model = '$SC2/marinetychus.m3' },
    @{ id = "sc2-physics";      panel = "edit-nodes"; ws = "physics"; model = '$SC2/marinetychus.m3' },
    @{ id = "sc2-effects";      panel = "edit-effects-sc2-shape"; model = '$SC2/marinetychus.m3' },
    @{ id = "sc2-animations";   panel = "edit-nodes"; ws = "animations"; model = '$SC2/marinetychus.m3' }
)
# The tour's models: a Warcraft III sample with a cloth made on it, and a StarCraft II
# model, whose Physics holds its own bodies (section 3.3 "The models").
$tours = @(
    @{ id = "wc3"; panel = "edit-physics-cloth-made"; model = '$SAMPLES/two_handed_obsidian_knight.wem' },
    @{ id = "sc2"; panel = "edit-nodes"; model = '$SC2/marinetychus.m3' }
)

$rows = if ($Tour) { $tours } else { $states }
if ($Filter.Count -gt 0) {
    $rows = @($rows | Where-Object {
        $id = $_.id
        @($Filter | Where-Object { if ($_.StartsWith("=")) { $id -eq $_.Substring(1) } else { $id.StartsWith($_) } }).Count -gt 0
    })
}
if ($List) {
    $rows | ForEach-Object { "{0,-24} {1}{2}" -f $_.id, $_.panel, $(if ($_.ws) { " in " + $_.ws } else { "" }) }
    return
}

if (-not $Exe -or -not $Settings -or -not $Out) { throw "-Exe, -Settings and -Out are needed for a run" }

# ---- Paths -----------------------------------------------------------------
$roots = @{ SAMPLES = (Join-Path $repo "resources/samples"); MAIN = $Model }
foreach ($r in $Root) {
    foreach ($pair in ($r -split ",")) {
        $eq = $pair.IndexOf("=")
        if ($eq -gt 0) { $roots[$pair.Substring(0, $eq)] = $pair.Substring($eq + 1) }
    }
}
function Expand-Root([string]$text) {
    foreach ($k in $roots.Keys) { $text = $text.Replace('$' + $k, $roots[$k]) }
    return $text
}
$Exe = (Resolve-Path $Exe).Path
$exeDir = Split-Path -Parent $Exe
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path

# ---- The settings file -----------------------------------------------------
$ini = Join-Path $exeDir "WhiteoutFlakes.ini"
$want = (Get-FileHash $Settings).Hash
if ((Test-Path $ini) -and (Get-FileHash $ini).Hash -ne $want) {
    throw "$ini exists and is not $Settings; move it aside first"
}
Copy-Item $Settings $ini -Force

# The shell's own WDX_* variables would reach every run.
$setAside = @{}
Get-ChildItem env: | Where-Object { $_.Name -like "WDX_*" } | ForEach-Object {
    $setAside[$_.Name] = $_.Value
    Remove-Item "env:$($_.Name)"
}

# ---- The runs --------------------------------------------------------------
# A slot holds one state's current viewer; a state that exits 4 starts again
# in its slot from the key it names.
function Quote([string]$a) { if ($a -match '[\s"]') { '"' + $a.Replace('"', '\"') + '"' } else { $a } }

function Start-Run($row, [int]$from) {
    $file = if ($Tour) { Join-Path $Out "tour-$($row.id).txt" } else { Join-Path $Out "$($row.id).txt" }
    $model = if ($row.ContainsKey("model")) { Expand-Root $row.model } else { $Model }
    $argv = @()
    if ($model) { $argv += $model }
    $argv += @("--ui-shot-panel", $row.panel)
    if ($Tour) {
        $argv += @("--workspace-tour", $file)
    } else {
        $argv += @("--key-map", $file, "--key-map-from", "$from")
        if ($row.ws) { $argv += @("--key-map-workspace", $row.ws) }
    }
    if ($row.args) { $argv += $row.args }
    $log = Join-Path $Out "$($row.id).log"
    $env_ = @{}
    if ($row.env) { foreach ($k in $row.env.Keys) { $env_[$k] = Expand-Root $row.env[$k] } }
    foreach ($k in $env_.Keys) { Set-Item "env:$k" $env_[$k] }
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList ($argv | ForEach-Object { Quote ([string]$_) }) -PassThru -NoNewWindow `
            -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    } finally {
        foreach ($k in $env_.Keys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
    }
    # Touching the handle now is what lets ExitCode be read later (as in
    # ui-shots.ps1).
    $null = $p.Handle
    return @{ row = $row; from = $from; process = $p; started = Get-Date; log = $log; runs = 1 }
}

$started = Get-Date
$queue = [System.Collections.Generic.Queue[object]]::new()
foreach ($r in $rows) { $queue.Enqueue($r) }
$running = @()
$results = @{}
try {
    while ($queue.Count -gt 0 -or $running.Count -gt 0) {
        while ($running.Count -lt $Jobs -and $queue.Count -gt 0) {
            $running += , (Start-Run $queue.Dequeue() 0)
        }
        Start-Sleep -Milliseconds 200
        $still = @()
        foreach ($slot in $running) {
            $p = $slot.process
            if (-not $p.HasExited) {
                if (((Get-Date) - $slot.started).TotalSeconds -gt $TimeoutSeconds) {
                    Stop-Process -Id $p.Id -Force
                    $results[$slot.row.id] = "timed out"
                    continue
                }
                $still += , $slot
                continue
            }
            $p.WaitForExit()
            $code = $p.ExitCode
            $text = Get-Content $slot.log -Raw -ErrorAction SilentlyContinue
            if (-not $Tour -and $code -eq 4 -and $text -match '\[keymap\] resume (\d+)') {
                $next = [int]$Matches[1]
                if ($next -le $slot.from) { $next = $slot.from + 1 }
                $again = Start-Run $slot.row $next
                $again.runs = $slot.runs + 1
                $still += , $again
                continue
            }
            $results[$slot.row.id] = if ($code -eq 0) { "ok, $($slot.runs) run(s)" } else { "exit $code" }
            Write-Host ("{0,-24} {1}" -f $slot.row.id, $results[$slot.row.id])
        }
        $running = $still
    }
} finally {
    foreach ($slot in $running) { if (-not $slot.process.HasExited) { Stop-Process -Id $slot.process.Id -Force } }
    foreach ($k in $setAside.Keys) { Set-Item "env:$k" $setAside[$k] }
}

# ---- Joined, and checked ---------------------------------------------------
$joined = Join-Path $Out $(if ($Tour) { "tour.txt" } else { "key-map.txt" })
$lines = [System.Collections.Generic.List[string]]::new()
foreach ($r in $rows) {
    $file = if ($Tour) { Join-Path $Out "tour-$($r.id).txt" } else { Join-Path $Out "$($r.id).txt" }
    # The header names the state, and a failure; how many viewers it took is
    # the run's, not the map's.
    $lines.Add($(if ($results[$r.id] -like "ok*") { "## $($r.id)" } else { "## $($r.id): $($results[$r.id])" }))
    if (Test-Path $file) { foreach ($l in [System.IO.File]::ReadAllLines($file)) { $lines.Add($l) } }
    Remove-Item "$file.ini" -ErrorAction SilentlyContinue
}
[System.IO.File]::WriteAllLines($joined, $lines)
$bad = @($rows | Where-Object { -not ($results[$_.id] -like "ok*") })
foreach ($r in $bad) { Write-Host "FAIL $($r.id): $($results[$r.id]) (see $Out/$($r.id).log)" }
if ((Get-FileHash $ini).Hash -ne $want) { Write-Host "FAIL the settings file beside the viewer was written" }
Write-Host ("{0} state(s), {1} failed, {2:N0} s -> {3}" -f $rows.Count, $bad.Count, ((Get-Date) - $started).TotalSeconds, $joined)
if ($bad.Count -gt 0) { exit 1 }
