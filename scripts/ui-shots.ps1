<#
.SYNOPSIS
    Drive the viewer's headless UI shots and report which ones came back.

.DESCRIPTION
    The `--ui-shot` harness has existed since the Mesh workspace was built and
    nothing ever ran it: the shots were taken by hand, one command line at a
    time, and looked at. That is why a panel could turn into a wall of forms
    without a single gate going red.

    This runs the set. Each shot is its own process -- the harness exits after
    writing the PNG -- and a shot counts as passed when it prints its
    `[uishot] <panel>: WxH ...` line and writes its PNG. The images still have
    to be looked at; what this gives you is the half a machine can check: that
    every panel still opens, still settles, and still draws something.

    With -Digest it is also the gate a refactor stands on
    (MAINTAINABILITY_REDESIGN_PLAN.md §3.2): for each instance the SHA-256 of
    its picture and of its window list, in one file that
    `scripts/shot-digest.py compare` holds against another.

    The instances are the viewer's (tools/editor/harness/shots/shot_table.h):
    each scenario file ends with the names its code takes, and what each runs
    with -- its arguments, the model it opens (`$NAME` is a -Root, `$MAIN` the
    -Model), the WDX_* variables its scenario reads, an id when one panel has
    several instances, and why two runs of one viewer may not agree on it
    (digested but not compared). `--ui-shot-list` prints them and this runs
    what it prints. The guide's captures (guide/shots.json) are instances too,
    named `guide-<name>`.

.PARAMETER Model
    The main model, `$MAIN`: what a row that names none opens.

.PARAMETER Out
    Where the PNGs go. Created if it is not there. -Digest takes its place.

.PARAMETER Exe
    The viewer. Defaults to the standalone in build/.

.PARAMETER Table
    The viewer whose `--ui-shot-list` gives the instances; -Exe by default. One
    built before the list was (MAINTAINABILITY_REDESIGN_PLAN.md M1) has none:
    to run an older viewer, name a later one here.

.PARAMETER Filter
    Only run instances whose name contains one of these, or is one written
    after `=`. e.g. -Filter step, or -Filter =edit-mesh,=edit-uv

.PARAMETER Lang
    The catalog the shots are taken in (de, ja...); empty keeps the settings'.

.PARAMETER Width
    The window's width in pixels (1280). The Physics shots assert what fits:
    at any width, Selection, Create and Transform stay open
    (EDIT_MODE_PHYSICS_REDESIGN.md §10), so the first group the ribbon folds
    is Tune, Test or Tools, or none.

.PARAMETER Interface
    `carbon` or `light` takes every shot under that interface.

.PARAMETER Scale
    Takes every shot at this display scale (`--ui-shot-scale`); 0 keeps 1.

.PARAMETER Root
    NAME=path, what `$NAME` in a row's model, arguments or environment stands
    for. SAMPLES is resources/samples and WALKS scripts/shot-walks unless
    given. A row that names a root not given is skipped, and says so.

.PARAMETER Digest
    A folder: the PNGs, the window lists, the logs and `digest.tsv`. Needs
    -Exe and -Settings, so that a digest always says which viewer it is of and
    was taken beside a known settings file.

.PARAMETER Settings
    The settings file copied beside the viewer as WhiteoutFlakes.ini before
    the run and hashed after each shot: a shot that writes it is named, and
    the file is put back. Refused when the viewer already has another one.

.PARAMETER Jobs
    Viewers run at once. Each shot is its own process and they do not meet,
    except through the settings file, which none may write.

.PARAMETER List
    Print the instances, their models, arguments and environment, and run none.

.EXAMPLE
    scripts/ui-shots.ps1 -Model C:/Corpus/kaelthas.mdx -Out D:/shots
    scripts/ui-shots.ps1 -Model C:/Corpus/kaelthas.mdx -Out D:/shots -Filter mesh
    scripts/ui-shots.ps1 -Model C:/Corpus/kaelthas.mdx -Exe build-mr/standalone/WhiteoutFlakes.exe `
        -Settings build-mr/gates/gate.ini -Digest build-mr/gates/shots/g0 -Jobs 6 -Root CORPUS=C:/Corpus
#>
[CmdletBinding()]
param(
    [string]$Model = "",
    [string]$Out = "",
    [string]$Exe = "build/standalone/WhiteoutFlakes.exe",
    [string]$Table = "",
    [string[]]$Filter = @(),
    [string]$Lang = "",
    [int]$Width = 1280,
    [string]$Interface = "",
    [double]$Scale = 0,
    [string[]]$Root = @(),
    [string]$Digest = "",
    [string]$Settings = "",
    [int]$Jobs = 1,
    [switch]$List,
    [int]$TimeoutSeconds = 300
)

$ErrorActionPreference = "Stop"

# The instances: the viewer's table (tools/editor/harness/shots/), a JSON object a
# line from `--ui-shot-list`.
if ($Table -eq "") { $Table = $Exe }
if (-not (Test-Path $Table)) { throw "No viewer at $Table to list the shots - build WhiteoutFlakesStandalone first." }
$listed = [System.IO.Path]::GetTempFileName()
try {
    $p = Start-Process -FilePath (Resolve-Path $Table).Path -ArgumentList "--ui-shot-list" -NoNewWindow -Wait `
                       -PassThru -RedirectStandardOutput $listed -RedirectStandardError ($listed + ".err")
    $shots = @(foreach ($l in [System.IO.File]::ReadAllLines($listed, [System.Text.Encoding]::UTF8)) {
        if (-not $l.StartsWith("{")) { continue }
        $o = $l | ConvertFrom-Json
        $vars = @{}
        foreach ($e in $o.env.PSObject.Properties) { $vars[$e.Name] = $e.Value }
        @{ id = $o.id; panel = $o.panel; args = @($o.args); env = $vars; byEye = $o.byEye
           model = $(if (@($o.model).Count -gt 0) { @($o.model) } else { $null }) }
    })
} finally {
    Remove-Item $listed, ($listed + ".err") -ErrorAction SilentlyContinue
}
if ($shots.Count -eq 0) { throw "$Table listed no shots (exit $($p.ExitCode)): one built before the list was has none; name a later viewer with -Table." }

# The guide's captures, with the guide's arguments (scripts/guide.py `_capture`):
# its pictures are taken at 1600x900, and a crop of another capture is no shot.
$guideFile = Join-Path $PSScriptRoot "../guide/shots.json"
if (Test-Path $guideFile) {
    $guide = [System.IO.File]::ReadAllText((Resolve-Path $guideFile).Path, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
    foreach ($p in $guide.PSObject.Properties) {
        $g = $p.Value
        if (-not $g.panel) { continue }
        $a = @("--ui-shot-width", $(if ($g.width) { $g.width } else { 1600 }),
               "--ui-shot-height", $(if ($g.height) { $g.height } else { 900 }))
        if ($g.scene) { $a += "--ui-shot-scene" }
        foreach ($flag in "pointer", "drag") { if ($g.$flag) { $a += @("--ui-shot-$flag") + @($g.$flag) } }
        if ($g.drop) { $a += "--ui-shot-drop" }
        foreach ($flag in "key", "hold", "button", "interface", "theme", "hand") {
            if ($g.$flag) { $a += @("--ui-shot-$flag", $g.$flag) }
        }
        if ($g.args) { $a += @($g.args) }
        $models = @()
        if ($g.model) { $models += $g.model }
        if ($g.models) { $models += @($g.models) }
        $vars = @{}
        if ($g.env) { foreach ($e in $g.env.PSObject.Properties) { $vars[$e.Name] = $e.Value } }
        $shots += @{ id = "guide-" + $p.Name; panel = $g.panel; args = $a; model = $models; env = $vars }
    }
}

$roots = @{ SAMPLES = (Resolve-Path (Join-Path $PSScriptRoot "../resources/samples")).Path
            WALKS = "$PSScriptRoot/shot-walks" }
foreach ($r in $Root) {
    $eq = $r.IndexOf("=")
    if ($eq -lt 1) { throw "-Root wants NAME=path, not $r" }
    $roots[$r.Substring(0, $eq)] = $r.Substring($eq + 1)
}
if ($Model -ne "") {
    if (-not (Test-Path $Model)) { throw "No model at $Model" }
    $roots["MAIN"] = (Resolve-Path $Model).Path
}

# Each row made whole: its name, its models with the roots put in, its argv.
$instances = @()
$seen = @{}
foreach ($s in $shots) {
    $id = if ($s.id) { $s.id } else { $s.panel }
    if ($seen.ContainsKey($id)) { throw "Two instances are named $id" }
    $seen[$id] = $true
    $missing = @()
    $put = {
        param([string]$text)
        foreach ($k in $roots.Keys) { $text = $text.Replace('$' + $k, $roots[$k]) }
        if ($text -match '\$([A-Z]+)') { $script:missingRoot = $Matches[1] }
        $text
    }
    $script:missingRoot = $null
    $models = @(if ($null -ne $s.model) { @($s.model) } else { @('$MAIN') }) | ForEach-Object { & $put $_ }
    if ($script:missingRoot) { $missing += $script:missingRoot }
    $script:missingRoot = $null
    $vars = @{}
    if ($s.env) { foreach ($k in $s.env.Keys) { $vars[$k] = & $put ([string]$s.env[$k]) } }
    $argv = @(if ($null -ne $s.args) { $s.args | ForEach-Object { & $put ([string]$_) } })
    if ($script:missingRoot) { $missing += $script:missingRoot }
    $instances += [pscustomobject]@{
        id = $id; panel = $s.panel; models = @($models | Where-Object { $_ -ne "" }); args = $argv
        env = $vars; byEye = $s.byEye; missing = ($missing | Select-Object -Unique) -join ","
    }
}
$run = @($instances | Where-Object {
    $id = $_.id
    $Filter.Count -eq 0 -or @($Filter | Where-Object {
        if ($_.StartsWith("=")) { $id -eq $_.Substring(1) } else { $id -like "*$_*" } }).Count -gt 0 })

if ($List) {
    foreach ($i in $run) {
        $e = ($i.env.Keys | Sort-Object | ForEach-Object { "$_=$($i.env[$_])" }) -join " "
        Write-Output ("{0}`t{1}`t{2}`t{3}`t{4}{5}" -f $i.id, $i.panel, ($i.models -join "|"), ($i.args -join " "), $e,
                      $(if ($i.byEye) { "`tby-eye: " + $i.byEye } else { "" }))
    }
    exit 0
}

if ($Digest -ne "") {
    if (-not $PSBoundParameters.ContainsKey("Exe")) { throw "-Digest needs -Exe: a digest says which viewer it is of." }
    if ($Settings -eq "") { throw "-Digest needs -Settings: a digest is taken beside a known settings file." }
    $Out = $Digest
}
if ($Out -eq "") { throw "Give -Out (or -Digest)." }
if (-not (Test-Path $Exe)) { throw "No viewer at $Exe - build WhiteoutFlakesStandalone first." }
if (-not (Test-Path $Out)) { New-Item -ItemType Directory -Force $Out | Out-Null }
# Start-Process resolves a relative path against its own working directory, not
# the shell's, so everything is made absolute before a child sees it.
$Exe = (Resolve-Path $Exe).Path
$Out = (Resolve-Path $Out).Path

# The settings file: the viewer reads WhiteoutFlakes.ini beside itself and writes
# it back when a frame finds the settings changed, under --ui-shot as well.
$iniBeside = Join-Path (Split-Path -Parent $Exe) "WhiteoutFlakes.ini"
$iniHash = $null
if ($Settings -ne "") {
    $Settings = (Resolve-Path $Settings).Path
    $want = (Get-FileHash $Settings -Algorithm SHA256).Hash
    if ((Test-Path $iniBeside) -and (Get-FileHash $iniBeside -Algorithm SHA256).Hash -ne $want) {
        throw "$iniBeside is not $Settings - move it away or run another viewer; it is not overwritten."
    }
    Copy-Item $Settings $iniBeside -Force
    $iniHash = $want
}

# The captions the Physics ribbon may fold from, in the shot's language: read
# from its catalog, since the harness logs the caption as drawn.
$catalog = @{}
$code = if ($Lang -ne "") { $Lang } else { "en" }
$ini = Join-Path $PSScriptRoot ("../resources/lang/" + $code + ".ini")
if (Test-Path $ini) {
    foreach ($l in [System.IO.File]::ReadAllLines($ini, [System.Text.Encoding]::UTF8)) {
        $eq = $l.IndexOf("=")
        if ($eq -gt 0) { $catalog[$l.Substring(0, $eq)] = $l.Substring($eq + 1) }
    }
}
$physicsMayFold = @("(none)") + (@("ribbon.group.physics_tune", "ribbon.group.physics_test", "ribbon.group.tools") |
    ForEach-Object { $catalog[$_] })

# A WDX_* variable from the calling shell would reach every shot; each row sets
# its own, so the shell's are put aside for the run and given back after it.
$shellEnv = @{}
foreach ($v in Get-ChildItem Env: | Where-Object { $_.Name -like "WDX_*" }) {
    $shellEnv[$v.Name] = $v.Value
    Remove-Item "Env:$($v.Name)"
}

function Quote([string]$a) { if ($a -match '[\s"]') { '"' + $a.Replace('"', '\"') + '"' } else { $a } }

function Start-Shot($i) {
    $png = Join-Path $Out ($i.id + ".png")
    $rects = Join-Path $Out ($i.id + ".json")
    foreach ($stale in $png, $rects) { if (Test-Path $stale) { Remove-Item $stale } }
    $argv = @($i.models) + @("--ui-shot", $png, "--ui-shot-panel", $i.panel, "--ui-shot-width", $Width,
                             "--ui-shot-rects", $rects)
    if ($Lang -ne "") { $argv += @("--ui-shot-lang", $Lang) }
    if ($Interface -ne "") { $argv += @("--ui-shot-interface", $Interface) }
    if ($Scale -gt 0) { $argv += @("--ui-shot-scale", [string]$Scale) }
    $argv += $i.args
    $log = Join-Path $Out ($i.id + ".log")
    foreach ($k in $i.env.Keys) { Set-Item "Env:$k" $i.env[$k] }
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList ($argv | ForEach-Object { Quote ([string]$_) }) -NoNewWindow `
                           -PassThru -RedirectStandardOutput $log -RedirectStandardError ($log + ".err")
    } finally {
        foreach ($k in $i.env.Keys) { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
    }
    # Touching the handle now is what lets ExitCode be read later: Windows
    # PowerShell hands back an empty one for a process started this way otherwise.
    $null = $p.Handle
    [pscustomobject]@{ shot = $i; proc = $p; png = $png; rects = $rects; log = $log; started = Get-Date }
}

function Finish-Shot($r) {
    $i = $r.shot
    $code = $r.proc.ExitCode
    $text = if (Test-Path $r.log) { Get-Content $r.log -Raw -Encoding UTF8 } else { "" }
    if ($null -eq $text) { $text = "" }
    $line = ($text -split "`n" | Where-Object { $_ -match "^\[uishot\] $([regex]::Escape($i.panel)): \d+x\d+ after" } |
             Select-Object -First 1)
    $why = $null
    if (-not $line) {
        # Exit 2 is the harness's "no such panel, or not available for this model".
        $why = "no [uishot] line (exit $code) - the panel never drew"
    } elseif (-not (Test-Path $r.png)) {
        $why = "no PNG written"
    } elseif (($i.panel -like "edit-physics*" -or $i.panel -eq "edit-workshop-fracture-made") -and
              ($text -match "\[uishot\] ribbon: first collapsed = (.*)") -and
              ($physicsMayFold -notcontains $Matches[1].Trim())) {
        $why = "the ribbon folds from " + $Matches[1].Trim()
    }
    [pscustomobject]@{ shot = $i; why = $why; code = $code; line = $line; png = $r.png; rects = $r.rects }
}

$started = Get-Date
Write-Host ("Running {0} shot(s), {1} at a time{2}" -f $run.Count, $Jobs,
            $(if ($Model -ne "") { ", main model " + (Split-Path -Leaf $Model) } else { "" }))
$results = @()
$queue = New-Object System.Collections.Queue
foreach ($i in $run) { $queue.Enqueue($i) }
$running = @()
try {
    while ($queue.Count -gt 0 -or $running.Count -gt 0) {
        while ($queue.Count -gt 0 -and $running.Count -lt [Math]::Max(1, $Jobs)) {
            $i = $queue.Dequeue()
            if ($i.missing) {
                $results += [pscustomobject]@{ shot = $i; why = "skipped: no -Root " + $i.missing; code = $null }
                Write-Host ("  {0,-40} SKIP  no -Root {1}" -f $i.id, $i.missing) -ForegroundColor DarkYellow
                continue
            }
            $running += Start-Shot $i
        }
        $done = @($running | Where-Object { $_.proc.HasExited -or ((Get-Date) - $_.started).TotalSeconds -gt $TimeoutSeconds })
        if ($done.Count -eq 0) { Start-Sleep -Milliseconds 100; continue }
        $running = @($running | Where-Object { $done -notcontains $_ })
        foreach ($r in $done) {
            if (-not $r.proc.HasExited) {
                try { $r.proc.Kill() } catch {}
                $res = [pscustomobject]@{ shot = $r.shot; why = "timed out after ${TimeoutSeconds}s"; code = $null }
            } else {
                $r.proc.WaitForExit()
                $res = Finish-Shot $r
            }
            # A shot that wrote the settings file is named and the file put back:
            # the shots after it would read what it wrote.
            if ($iniHash -and (-not (Test-Path $iniBeside) -or (Get-FileHash $iniBeside -Algorithm SHA256).Hash -ne $iniHash)) {
                $who = if ($Jobs -le 1) { $r.shot.id } else { $r.shot.id + " (or a shot beside it; run -Jobs 1 to know)" }
                if (-not $res.why) { $res.why = "wrote the settings file: " + $who }
                Copy-Item $Settings $iniBeside -Force
            }
            $results += $res
            if ($res.why) {
                Write-Host ("  {0,-40} FAIL  {1}" -f $r.shot.id, $res.why) -ForegroundColor Red
            } else {
                Write-Host ("  {0,-40} ok  {1}" -f $r.shot.id, (($res.line -split "->")[0]).Trim()) -ForegroundColor DarkGray
            }
        }
    }
} finally {
    foreach ($r in $running) { try { $r.proc.Kill() } catch {} }
    foreach ($k in $shellEnv.Keys) { Set-Item "Env:$k" $shellEnv[$k] }
}

$failed = @($results | Where-Object { $_.why })
$seconds = [int]((Get-Date) - $started).TotalSeconds
if ($Digest -ne "") {
    # id, panel, picture, window list, exit code, and what is wrong or by eye.
    $rows = New-Object System.Collections.Generic.List[string]
    $rows.Add("# viewer`t" + $Exe + "`t" + (Get-FileHash $Exe -Algorithm SHA256).Hash)
    $rows.Add("# settings`t" + $Settings + "`t" + $iniHash)
    $rows.Add(("# taken`t{0:yyyy-MM-dd HH:mm}`t{1} s`tjobs {2}`twidth {3}`tinterface {4}`tscale {5}`tlang {6}" -f
               $started, $seconds, $Jobs, $Width, $(if ($Interface) { $Interface } else { "midnight" }),
               $(if ($Scale -gt 0) { $Scale } else { 1 }), $(if ($Lang) { $Lang } else { "-" })))
    foreach ($res in ($results | Sort-Object { $_.shot.id })) {
        $hash = { param($f) if ($f -and (Test-Path $f)) { (Get-FileHash $f -Algorithm SHA256).Hash } else { "-" } }
        $note = if ($res.why) { $res.why } elseif ($res.shot.byEye) { "by-eye: " + $res.shot.byEye } else { "" }
        $rows.Add(("{0}`t{1}`t{2}`t{3}`t{4}`t{5}" -f $res.shot.id, $res.shot.panel, (& $hash $res.png),
                   (& $hash $res.rects), $(if ($null -ne $res.code) { $res.code } else { "-" }), $note))
    }
    [System.IO.File]::WriteAllLines((Join-Path $Out "digest.tsv"), $rows, (New-Object System.Text.UTF8Encoding $false))
}

Write-Host ""
Write-Host ("{0} passed, {1} failed, in {2} s" -f ($results.Count - $failed.Count), $failed.Count, $seconds)
if ($failed.Count -gt 0) {
    foreach ($f in $failed) { Write-Host ("  {0}: {1}" -f $f.shot.id, $f.why) -ForegroundColor Red }
    exit 1
}
Write-Host "Images are in $Out - they still want looking at."
exit 0
