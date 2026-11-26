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

.PARAMETER Lang
    The catalog the shots are taken in (de, ja...); empty keeps the settings'.

.PARAMETER Width
    The window's width in pixels (1280). The Physics shots assert what fits:
    at any width, Selection, Create and Transform stay open
    (EDIT_MODE_PHYSICS_REDESIGN.md §10), so the first group the ribbon folds
    is Tune, Test or Tools, or none.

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
    [string]$Lang = "",
    [int]$Width = 1280,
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
    @{ panel = "edit-new-sc2";         args = @() },
    @{ panel = "edit-new-mesh";        args = @() },
    @{ panel = "edit-new-sc2-mesh";    args = @() },
    @{ panel = "edit-mesh";            args = @() },
    @{ panel = "edit-normals";         args = @() },
    @{ panel = "edit-normals-groups";  args = @() },
    @{ panel = "edit-normals-lines";   args = @() },
    @{ panel = "edit-normals-check";   args = @() },
    @{ panel = "edit-normals-aim";     args = @() },
    @{ panel = "edit-normals-wheel";        args = @() },
    @{ panel = "edit-normals-wheel-level";  args = @() },
    @{ panel = "edit-normals-wheel-select"; args = @() },
    @{ panel = "edit-normals-wheel-view";   args = @() },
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
    @{ panel = "edit-uv-projector";    args = @() },
    @{ panel = "edit-uv-projector-cylinder"; args = @() },
    @{ panel = "edit-uv-window-left";  args = @() },
    @{ panel = "edit-uv-projector-left"; args = @() },
    @{ panel = "edit-uv-gizmo-all";    args = @() },
    @{ panel = "edit-uv-gizmo-move";   args = @() },
    @{ panel = "edit-uv-gizmo-rotate"; args = @() },
    @{ panel = "edit-uv-gizmo-scale";  args = @() },
    @{ panel = "edit-uv-gizmo-cursor"; args = @() },
    @{ panel = "edit-uv-adjust-project"; args = @() },
    @{ panel = "edit-uv-adjust-density"; args = @() },
    @{ panel = "edit-uv-mesh";         args = @() },
    # The TVAnim Editor: its Move arrow and its Rotate ring, measured on the
    # still of each shot at 1280 on Kael'thas; held, for the plate, the key
    # the drag writes and the track bar that shows it.
    @{ panel = "edit-tvanim";          args = @("--ui-shot-drag", "365", "410", "425", "410") },
    @{ panel = "edit-tvanim-turned";   args = @("--ui-shot-drag", "438", "296", "484", "400") },
    @{ panel = "edit-tvanim-empty";    args = @() },
    # The Animation group's drop-down, which at 1280 it shares with Tools.
    @{ panel = "edit-tvanim-ribbon";   args = @() },
    @{ panel = "edit-workshop";        args = @() },
    @{ panel = "edit-physics";         args = @() },
    # The four modes (EDIT_MODE_PHYSICS_MODES_REDESIGN.md §4); Simulate's are below.
    @{ panel = "edit-physics-mode-rig";   args = @() },
    @{ panel = "edit-physics-mode-cloth"; args = @() },
    @{ panel = "edit-physics-mode-test";  args = @() },
    @{ panel = "edit-physics-test-row";   args = @() },
    # Rig's tool in hand with a body picked, and the anchor a lone body offers.
    @{ panel = "edit-physics-rig-tool";   args = @() },
    @{ panel = "edit-physics-rig-anchor"; args = @() },
    @{ panel = "edit-physics-ragdoll"; args = @() },
    @{ panel = "edit-physics-preview"; args = @() },
    @{ panel = "edit-physics-rest";    args = @() },
    @{ panel = "edit-physics-joint";   args = @() },
    @{ panel = "edit-physics-cloth";   args = @() },
    @{ panel = "edit-physics-cloth-step-faces";   args = @() },
    @{ panel = "edit-physics-cloth-step-hang";    args = @() },
    @{ panel = "edit-physics-cloth-step-collide"; args = @() },
    @{ panel = "edit-physics-cloth-step-feel";    args = @() },
    @{ panel = "edit-physics-cloth-file";  args = @() },
    @{ panel = "edit-physics-list";    args = @() },
    @{ panel = "edit-physics-create-armed"; args = @("--ui-shot-pointer", "560", "430") },
    @{ panel = "edit-physics-create-drawing"; args = @("--ui-shot-drag", "560", "430", "620", "330") },
    @{ panel = "edit-physics-hull-handles"; args = @() },
    @{ panel = "edit-physics-force-field"; args = @() },
    @{ panel = "edit-physics-create-force"; args = @("--ui-shot-pointer", "560", "430") },
    @{ panel = "edit-physics-world-menu"; args = @() },
    @{ panel = "edit-physics-test-wind";  args = @() },
    @{ panel = "edit-physics-simulate";  args = @() },
    @{ panel = "edit-physics-simulate-clip"; args = @() },
    @{ panel = "edit-physics-simulate-keyed"; args = @() },
    @{ panel = "edit-physics-simulate-menu"; args = @() },
    @{ panel = "edit-physics-simulate-chooser"; args = @() },
    @{ panel = "edit-physics-simulate-baked"; args = @() },
    @{ panel = "edit-physics-constraint"; args = @() },
    @{ panel = "edit-physics-constraint-test"; args = @() },
    @{ panel = "edit-physics-ragdoll-planned"; args = @() },
    @{ panel = "edit-physics-body";        args = @() },
    @{ panel = "edit-physics-joint-arrows"; args = @() },
    @{ panel = "edit-physics-test-drop";   args = @() },
    @{ panel = "edit-physics-problems";    args = @() },
    @{ panel = "edit-physics-cloth-menu";  args = @() },
    # The knee's lower limit dot, measured on the still of this shot at 1280
    # on Kael'thas (694, 496), dragged along its arc; held, for the readout.
    @{ panel = "edit-physics-limit-readout"; args = @("--ui-shot-drag", "694", "496", "665", "488") },
    @{ panel = "edit-physics-wheel-test";  args = @() },
    @{ panel = "edit-physics-wheel-empty"; args = @() },
    @{ panel = "edit-physics-wheel-bone";  args = @() },
    @{ panel = "edit-physics-wheel-body";  args = @() },
    @{ panel = "edit-physics-wheel-joint"; args = @() },
    @{ panel = "edit-physics-wheel-cloth"; args = @() },
    @{ panel = "edit-physics-wheel-collider"; args = @() },
    @{ panel = "edit-workshop-tracksets"; args = @() },
    # The scene tools: the rescale previewed and applied, a merged group
    # selected under its gizmo, and that group placed beside the model.
    @{ panel = "edit-workshop-rescale";  args = @() },
    @{ panel = "edit-workshop-rescaled"; args = @() },
    @{ panel = "edit-workshop-extents";  args = @() },
    @{ panel = "edit-workshop-extents-recomputed"; args = @() },
    @{ panel = "edit-workshop-extents-options"; args = @() },
    @{ panel = "edit-workshop-merge";    args = @() },
    @{ panel = "edit-workshop-merge-placed"; args = @() },
    # The Merge Options window on each tab.
    @{ panel = "edit-workshop-merge-options";         args = @() },
    @{ panel = "edit-workshop-merge-options-anims";   args = @() },
    @{ panel = "edit-workshop-merge-options-vis";     args = @() },
    @{ panel = "edit-workshop-merge-options-summary"; args = @() },
    @{ panel = "edit-workshop-merge-options-emitter"; args = @() },
    @{ panel = "edit-workshop-merge-options-mesh";    args = @() },
    # The Portrait Maker's viewfinder, through the model's camera and a new one.
    @{ panel = "edit-workshop-portrait";     args = @() },
    @{ panel = "edit-workshop-portrait-new"; args = @() },
    @{ panel = "edit-workshop-portrait-unlit"; args = @() },
    @{ panel = "edit-workshop-portrait-second"; args = @() },
    @{ panel = "edit-workshop-portrait-other"; args = @() },
    # The Fracture's draft of the largest breakable mesh, and that pulled apart.
    @{ panel = "edit-workshop-fracture";          args = @() },
    @{ panel = "edit-workshop-fracture-exploded"; args = @() },
    @{ panel = "edit-workshop-fracture-static";   args = @() },
    @{ panel = "edit-workshop-fracture-blast";    args = @() },
    @{ panel = "edit-workshop-fracture-simulate"; args = @() },
    @{ panel = "edit-workshop-fracture-made";     args = @() },
    # The next round: bricks cut along planes, a collapse's release order, and
    # the filling in a material of its own packed into one square.
    @{ panel = "edit-workshop-fracture-slices";   args = @() },
    @{ panel = "edit-workshop-fracture-collapse"; args = @() },
    @{ panel = "edit-workshop-fracture-collapsed"; args = @() },
    @{ panel = "edit-workshop-fracture-filling";  args = @() },
    @{ panel = "edit-workshop-fracture-filling-cycle"; args = @() },
    # Planes placed one by one: a plane of a size of its own, picked, with the
    # gizmo that sizes it; and one across everything with the skeleton cut.
    @{ panel = "edit-workshop-fracture-slice-limb"; args = @() },
    @{ panel = "edit-workshop-fracture-slice-skeleton"; args = @() },
    @{ panel = "edit-workshop-tools";        args = @() },
    # The layout: a panel dragged, floating, minimized; a window maximized; the rail reordered.
    @{ panel = "edit-layout-wide";           args = @() },
    @{ panel = "edit-layout-floating";       args = @() },
    @{ panel = "edit-layout-minimized";      args = @() },
    @{ panel = "edit-layout-maximized";      args = @() },
    @{ panel = "edit-layout-rail";           args = @() },
    @{ panel = "edit-uv-window-minimized";   args = @() },
    # Preferences ▸ Mouse, on a hand and on Custom.
    @{ panel = "mouse";                      args = @() },
    @{ panel = "mouse-custom";               args = @() },
    # The bars the side buttons open: Forward's tools, Back's levels, and Back's spaces in Nodes.
    @{ panel = "edit-mesh-switch-tools";     args = @() },
    @{ panel = "edit-mesh-switch-levels";    args = @() },
    @{ panel = "edit-nodes-switch-space";    args = @() },
    # Preferences ▸ Interface and its reset question; Help ▸ About; a tab's menu.
    @{ panel = "interface";                  args = @() },
    @{ panel = "interface-reset";            args = @() },
    @{ panel = "about";                      args = @() },
    @{ panel = "tab-menu";                   args = @() },
    # The viewport bar (VIEWPORT_MENU_REDESIGN.md): its three plates over Preview
    # and their two submenus; each edit workspace's Shading and Show, which are
    # that workspace's own rows; the eye off; and what left the bar -- the Look
    # group's Warcraft III rows, a camera made from the view.
    @{ panel = "viewport-view";              args = @() },
    @{ panel = "viewport-shading";           args = @() },
    @{ panel = "viewport-show";              args = @() },
    @{ panel = "viewport-debug";             args = @() },
    @{ panel = "viewport-geosets";           args = @("--ui-shot-scene") },
    @{ panel = "edit-preview-shading";      args = @() },
    @{ panel = "edit-preview-show";         args = @() },
    @{ panel = "edit-nodes-shading";        args = @() },
    @{ panel = "edit-nodes-show";           args = @() },
    @{ panel = "edit-mesh-shading";         args = @() },
    @{ panel = "edit-mesh-show";            args = @() },
    @{ panel = "edit-uv-shading";           args = @() },
    @{ panel = "edit-uv-show";              args = @() },
    @{ panel = "edit-normals-shading";      args = @() },
    @{ panel = "edit-normals-show";         args = @() },
    @{ panel = "edit-skin-shading";         args = @() },
    @{ panel = "edit-skin-show";            args = @() },
    @{ panel = "edit-physics-shading";      args = @() },
    @{ panel = "edit-physics-show";         args = @() },
    @{ panel = "edit-materials-shading";    args = @() },
    @{ panel = "edit-materials-show";       args = @() },
    @{ panel = "edit-animations-shading";   args = @() },
    @{ panel = "edit-animations-show";      args = @() },
    @{ panel = "edit-profiles-shading";     args = @() },
    @{ panel = "edit-profiles-show";        args = @() },
    @{ panel = "edit-workshop-shading";     args = @() },
    @{ panel = "edit-workshop-show";        args = @() },
    @{ panel = "edit-nodes-view";            args = @() },
    @{ panel = "edit-nodes-eye";             args = @() },
    @{ panel = "edit-skin-eye";              args = @() },
    @{ panel = "edit-view-camera";           args = @() },
    @{ panel = "wc3-look";                   args = @() },
    # The wheels' halves of it: Show off the selection ring, and Skin's View.
    @{ panel = "edit-nodes-wheel-show-selected"; args = @() },
    @{ panel = "edit-skin-wheel-view";       args = @() },
    @{ panel = "edit-mesh-hd";         args = @() },
    @{ panel = "edit-mesh-wire";       args = @() },
    @{ panel = "edit-mesh-multi";      args = @() },
    @{ panel = "edit-mesh-hidden";     args = @() },
    @{ panel = "edit-mesh-mask";       args = @() },
    # A click on the drawn profile's box, at (979, 456) on edit-mesh-mask.png:
    # the picked mesh leaves the profile and the selection while its form is up.
    @{ panel = "edit-mesh-mask-off";   args = @("--ui-shot-drag", "979", "456", "979", "456", "--ui-shot-drop") },
    @{ panel = "edit-mesh-material-profile"; args = @() },
    @{ panel = "edit-nodes-list-filter"; args = @() },
    @{ panel = "edit-nodes-gizmos";    args = @() },
    @{ panel = "dialog-commit-mdx";    args = @() },
    @{ panel = "dialog-commit-m3";     args = @() },
    @{ panel = "edit-nodes-mask";      args = @() },
    @{ panel = "edit-nodes-mask-list"; args = @() },
    @{ panel = "edit-mesh-merge";      args = @() },
    @{ panel = "edit-mesh-create";     args = @() },
    @{ panel = "edit-mesh-lods";       args = @() },
    @{ panel = "edit-mesh-lods-preview"; args = @() },
    @{ panel = "edit-mesh-lod-bar";    args = @() },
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
    @{ panel = "edit-mesh-retopo";     args = @() },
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
    @{ panel = "edit-mesh-chamfer-vertex"; args = @() },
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
Write-Host ("Running {0} shot(s) of {1}" -f $run.Count, (Split-Path -Leaf $Model))

$passed = @()
$failed = @()
foreach ($shot in $run) {
    $png = Join-Path $Out ($shot.panel + ".png")
    $argv = @($Model, "--ui-shot", $png, "--ui-shot-panel", $shot.panel, "--ui-shot-width", $Width) + $shot.args
    if ($Lang -ne "") { $argv += @("--ui-shot-lang", $Lang) }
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
    $log = if (Test-Path $stdout) { Get-Content $stdout -Raw -Encoding UTF8 } else { "" }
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
    elseif (($shot.panel -like "edit-physics*" -or $shot.panel -eq "edit-workshop-fracture-made") -and
            ($log -match "\[uishot\] ribbon: first collapsed = (.*)") -and
            ($physicsMayFold -notcontains $Matches[1].Trim())) {
        $failed += [pscustomobject]@{ panel = $shot.panel; why = ("the ribbon folds from " + $Matches[1].Trim()) }
        Write-Host ("  {0,-26} FOLDS {1}" -f $shot.panel, $Matches[1].Trim()) -ForegroundColor Red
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
