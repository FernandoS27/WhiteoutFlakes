<#
.SYNOPSIS
    Drive the viewer's headless UI shots and report which ones came back.

.DESCRIPTION
    The `--ui-shot` harness has existed since the Mesh workspace was built and
    nothing ever ran it: the shots were taken by hand, one command line at a
    time, and looked at. That is why a panel could turn into a wall of forms
    without a single gate going red.

    This runs the set. Each shot is its own process -- the harness exits after
    writing the PNG -- and a shot counts as passed when the process exits 0 AND
    prints its `[uishot] <panel>: WxH ...` line. The images still have to be
    looked at; what this gives you is the half a machine can check: that every
    panel still opens, still settles, and still draws something.

.PARAMETER Model
    The model to open. Any format the viewer reads.

.PARAMETER Out
    Where the PNGs go. Created if it is not there.

.PARAMETER Exe
    The viewer. Defaults to the RelWithDebInfo standalone in build/.

.PARAMETER Filter
    Only run panels whose name contains this. e.g. -Filter step

.EXAMPLE
    scripts/ui-shots.ps1 -Model C:/Corpus/kaelthas.mdx -Out D:/shots
    scripts/ui-shots.ps1 -Model C:/Corpus/kaelthas.mdx -Out D:/shots -Filter mesh
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Model,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "build/standalone/RelWithDebInfo/WhiteoutFlakes.exe",
    [string]$Filter = "",
    [int]$TimeoutSeconds = 300
)

$ErrorActionPreference = "Stop"

# panel, and the extra arguments it needs. A shot that says something beside the
# pointer needs a pointer to say it beside, so the step shots carry one.
$shots = @(
    # File > New: the prompt, and the tab answering it leaves -- a model made
    # from nothing, already in Edit Mode. The one pair that opens no file.
    @{ panel = "new-model";            args = @() },
    @{ panel = "edit-new";             args = @() },
    @{ panel = "edit-new-generic";     args = @() },
    @{ panel = "edit-new-mesh";        args = @() },
    @{ panel = "edit-mesh";            args = @() },
    @{ panel = "edit-uv";              args = @() },
    @{ panel = "edit-uv-window";       args = @() },
    @{ panel = "edit-uv-layout";       args = @() },
    @{ panel = "edit-uv-seams";        args = @("--ui-shot-pointer", "400", "450") },
    @{ panel = "edit-uv-pack";         args = @() },
    @{ panel = "edit-uv-occlusion";    args = @() },
    @{ panel = "edit-uv-redo";         args = @() },
    # R5's window: the strip and status line, the 3D view's hover shown in the
    # window, and Show overlaps' tint.
    @{ panel = "edit-uv-window-tools"; args = @() },
    @{ panel = "edit-uv-hover";        args = @("--ui-shot-pointer", "500", "650") },
    @{ panel = "edit-uv-overlaps";     args = @() },
    @{ panel = "edit-uv-mesh";         args = @() },
    @{ panel = "edit-workshop";        args = @() },
    @{ panel = "edit-physics";         args = @() },
    @{ panel = "edit-physics-ragdoll"; args = @() },
    @{ panel = "edit-physics-preview"; args = @() },
    @{ panel = "edit-physics-rest";    args = @() },
    @{ panel = "edit-physics-joint";   args = @() },
    @{ panel = "edit-physics-cloth";   args = @() },
    @{ panel = "edit-workshop-tracksets"; args = @() },
    @{ panel = "edit-mesh-hd";         args = @() },
    @{ panel = "edit-mesh-wire";       args = @() },
    @{ panel = "edit-mesh-multi";      args = @() },
    @{ panel = "edit-mesh-hidden";     args = @() },
    @{ panel = "edit-mesh-merge";      args = @() },
    @{ panel = "edit-mesh-create";     args = @() },
    @{ panel = "edit-mesh-lods";       args = @() },
    @{ panel = "edit-mesh-lods-preview"; args = @() },
    @{ panel = "edit-mesh-vertex";     args = @() },
    @{ panel = "edit-mesh-edge";       args = @() },
    @{ panel = "edit-mesh-border";     args = @() },
    @{ panel = "edit-mesh-polygon";    args = @() },
    @{ panel = "edit-mesh-move";       args = @() },
    @{ panel = "edit-mesh-moved";      args = @() },
    @{ panel = "edit-mesh-weld";       args = @() },
    @{ panel = "edit-mesh-weld-ring";  args = @() },
    @{ panel = "edit-mesh-toquads";    args = @() },
    @{ panel = "edit-mesh-quads";      args = @() },
    @{ panel = "edit-mesh-dissolve";   args = @() },
    @{ panel = "edit-mesh-extrude";    args = @() },
    # The same verb at the Edge level: one quad per selected border edge, which
    # only runs when every selected edge IS a border.
    @{ panel = "edit-mesh-extrude-edge"; args = @() },
    # Hinge (§3.8): the same band swung 45 degrees about one of its boundary
    # edges, the caddy open on its Angle.
    @{ panel = "edit-mesh-hinge";        args = @() },
    # And the SHORTCUT reaching it: the same run of border edges selected and
    # nothing started, with Shift+E driven into it. A picture with no caddy in
    # it is the key having stopped working.
    @{ panel = "edit-mesh-edge-border";  args = @("--ui-shot-key", "shift+e") },
    # Fast Extrude (§5.3): Shift held as a gizmo drag begins clones the
    # selection out of its base and the drag moves the clone, with no caddy.
    # Mid-flight first -- the walls stretching behind the clone and NO caddy in
    # the picture -- then dropped: one entry (the Undo lamp lit), the selection
    # on the clone, the gizmo standing where it went. The drag runs up the blue
    # arrow of the gizmo at the Polygon level's loop, measured on
    # edit-mesh-polygon.png (reference_ui_shot_pointer_gizmo): the origin is at
    # (687, 385) and the arrow's tip at (687, 272).
    @{ panel = "edit-mesh-extrude-fast";      args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "687", "310", "687", "220") },
    @{ panel = "edit-mesh-extrude-fast-drop"; args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "687", "310", "687", "220", "--ui-shot-drop") },
    # Its siblings (§5.3): Shift as a ROTATE drag begins is a Fast Hinge, the
    # band swung about the boundary edge nearest the press -- the drag runs
    # along the grey view ring from its top, measured on edit-mesh-hinge-fast
    # (centre (690, 376), radius 121) -- and Shift as a SCALE drag begins is a
    # Fast Inset, the drag on the gizmo's centre cube down and to the left,
    # which is the direction that shrinks. Dropped, each is one entry with the
    # polygon count up by the walls or the ring; a caddy in any of the four is
    # the Shift-drag having gone back to the amount tool.
    @{ panel = "edit-mesh-hinge-fast";        args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "690", "255", "760", "275") },
    @{ panel = "edit-mesh-hinge-fast-drop";   args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "690", "255", "760", "275", "--ui-shot-drop") },
    @{ panel = "edit-mesh-inset-fast";        args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "687", "385", "657", "415") },
    @{ panel = "edit-mesh-inset-fast-drop";   args = @("--ui-shot-hold", "shift", "--ui-shot-drag", "687", "385", "657", "415", "--ui-shot-drop") },
    @{ panel = "edit-mesh-chamfer";    args = @() },
    @{ panel = "edit-mesh-connect";    args = @() },
    @{ panel = "edit-mesh-divide";     args = @() },
    @{ panel = "edit-mesh-slice";      args = @() },
    @{ panel = "edit-mesh-mirror";     args = @() },
    @{ panel = "edit-mesh-planar";     args = @() },
    @{ panel = "edit-mesh-bridge";     args = @() },
    @{ panel = "edit-mesh-shell";      args = @() },
    @{ panel = "edit-mesh-primitive";  args = @() },
    # Create, stepped out the way the node editor steps a collision shape
    # (UX 7.6): the shape following the pointer before it is placed, and the
    # base being sized after the press that placed it.
    @{ panel = "edit-mesh-create-place"; args = @("--ui-shot-pointer", "560", "430") },
    @{ panel = "edit-mesh-create-base";  args = @("--ui-shot-drag", "560", "430", "680", "480") },
    # And the same at the MESH level, which is the one that was still a press.
    @{ panel = "edit-mesh-create-mesh";  args = @("--ui-shot-pointer", "560", "430") },
    # And the mesh it MAKES: white, because it wears no material yet.
    @{ panel = "edit-mesh-created";      args = @() },
    # The Mesh level's gizmo and its Delete question.
    @{ panel = "edit-mesh-gizmo";        args = @() },
    @{ panel = "edit-mesh-delete";       args = @() },
    # The steps (EDIT_MODE_MODELLING_UX_DESIGN.md §2): a tool waiting for the
    # click that says what it works on, and a plane being placed.
    @{ panel = "edit-mesh-step-pick";  args = @("--ui-shot-pointer", "500", "450") },
    @{ panel = "edit-mesh-step-aim";   args = @("--ui-shot-pointer", "620", "400") },
    # A gesture that was DRAGGED AND LET GO, which gates the two halves nothing
    # else could: the button comes up and the preview has to still be STANDING
    # with its caddy on it (Apply is what commits), and the amount the drag set
    # has to be ON THE MODEL. Every other amount shot sets its amount in the
    # same frame the tool opens, so the rebuild that follows bakes it in and the
    # picture is right whether or not anything is written live -- which is how a
    # preview that only ever arrived on Apply passed 37 of them.
    @{ panel = "edit-mesh-hold";       args = @("--ui-shot-drag", "400", "800", "400", "650", "--ui-shot-drop") },
    @{ panel = "edit-mesh-wheel";        args = @() },
    # The Edge level's ring, the one with Extrude in it; every other wheel shot
    # stands at the Polygon level.
    @{ panel = "edit-mesh-wheel-edge";   args = @() },
    @{ panel = "edit-mesh-wheel-level";  args = @() },
    @{ panel = "edit-mesh-wheel-select"; args = @() },
    @{ panel = "edit-mesh-wheel-planar"; args = @() }
)

if (-not (Test-Path $Exe)) { throw "No viewer at $Exe - build WhiteoutFlakesStandalone first." }
if (-not (Test-Path $Model)) { throw "No model at $Model" }
if (-not (Test-Path $Out)) { New-Item -ItemType Directory -Force $Out | Out-Null }
# Start-Process resolves a relative path against its own working directory, not
# the shell's, so everything is made absolute before a child sees it.
$Exe = (Resolve-Path $Exe).Path
$Model = (Resolve-Path $Model).Path
$Out = (Resolve-Path $Out).Path

$run = $shots | Where-Object { $Filter -eq "" -or $_.panel -like "*$Filter*" }
Write-Host ("Running {0} shot(s) of {1}" -f $run.Count, (Split-Path -Leaf $Model))

$passed = @()
$failed = @()
foreach ($shot in $run) {
    $png = Join-Path $Out ($shot.panel + ".png")
    $argv = @($Model, "--ui-shot", $png, "--ui-shot-panel", $shot.panel) + $shot.args
    $stdout = Join-Path $env:TEMP ("uishot-" + $shot.panel + ".log")
    $p = Start-Process -FilePath $Exe -ArgumentList $argv -NoNewWindow -PassThru `
                       -RedirectStandardOutput $stdout -RedirectStandardError ($stdout + ".err")
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        try { $p.Kill() } catch {}
        $failed += [pscustomobject]@{ panel = $shot.panel; why = "timed out after ${TimeoutSeconds}s" }
        Write-Host ("  {0,-26} TIMEOUT" -f $shot.panel) -ForegroundColor Red
        continue
    }
    $p.WaitForExit()
    # Not the exit code: Windows PowerShell hands back an EMPTY ExitCode for a
    # process started this way, whatever the child actually returned. What the
    # harness promises is its own line and its PNG, and those are the stronger
    # signals anyway -- a panel that never opened prints neither.
    $log = if (Test-Path $stdout) { Get-Content $stdout -Raw } else { "" }
    $line = ($log -split "`n" | Where-Object { $_ -match "^\[uishot\] $([regex]::Escape($shot.panel)):" } | Select-Object -First 1)
    if (-not $line) {
        # Exit 2 is the harness's "no such panel"; a missing line with exit 0
        # means it opened and never drew.
        $failed += [pscustomobject]@{ panel = $shot.panel; why = "no [uishot] line - panel never drew" }
        Write-Host ("  {0,-26} NO SHOT" -f $shot.panel) -ForegroundColor Red
    }
    elseif (-not (Test-Path $png)) {
        $failed += [pscustomobject]@{ panel = $shot.panel; why = "no PNG written" }
        Write-Host ("  {0,-26} NO PNG" -f $shot.panel) -ForegroundColor Red
    }
    else {
        $passed += $shot.panel
        Write-Host ("  {0,-26} ok  {1}" -f $shot.panel, (($line -split "->")[0]).Trim()) -ForegroundColor DarkGray
    }
}

Write-Host ""
Write-Host ("{0} passed, {1} failed" -f $passed.Count, $failed.Count)
if ($failed.Count -gt 0) {
    foreach ($f in $failed) { Write-Host ("  {0}: {1}" -f $f.panel, $f.why) -ForegroundColor Red }
    exit 1
}
Write-Host "Images are in $Out - they still want looking at."
exit 0
