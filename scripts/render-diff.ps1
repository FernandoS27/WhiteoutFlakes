# Draw-path regression runner — gates G1 (draw trace) and G2 (golden image)
# from REFACTOR_PLAN.md §2. Mirrors particle-diff.ps1: same corpus file, same
# progressive-baseline model, same -Record / -Check shape.
#
# Workflow for each phase of the refactor:
#   .\scripts\render-diff.ps1 -Record        # from the known-good build
#   ... make the phase's changes, rebuild ...
#   .\scripts\render-diff.ps1 -Check         # must report ALL MATCH
#
# Baselines compare against the *immediately preceding* state, not a frozen
# ancient one — every phase is accountable for its own delta and nothing else.
# They are build artifacts; regenerate rather than commit them.
#
# -Perturb is GATE P0's determinism arm and the reason this script is not just
# "record twice". An unseeded rand() and a fixed unordered_map insertion
# sequence are both deterministic *within a process*, so a repeat recording
# agrees with the bug live. Seeding the first actor handle differently moves
# every actor's hash bucket, which is what actually exposes a draw path that
# follows container iteration order:
#
#   .\scripts\render-diff.ps1 -Record
#   .\scripts\render-diff.ps1 -Check -Perturb 5000     # must also be ALL MATCH
#
# Neither gate runs in CI: the corpus is extracted retail data that is not in
# the repo, and every hook sits inside the device path. G0 (ctest) is the only
# CI gate; these are developer-machine gates keyed to a documented corpus root.

[CmdletBinding()]
param(
    [switch]$Record,
    [switch]$Check,
    # Also record / compare the 512x512 offscreen readback. Off by default
    # because ReadbackTexture has no Metal implementation, so a macOS developer
    # has G1 but not G2.
    [switch]$Golden,
    # Multi-model arm: route every odd geoset through UnlitShading so one
    # frame contains draws from two shading models. Its baselines are separate
    # (`_unlit` suffix) because the toggle changes what the frame draws — the
    # byte-identical gate is the arm WITHOUT this.
    [switch]$Unlit,

    # The `.m2` arm: a different corpus and its own baselines. Needs a build
    # configured with -DWDX_ENABLE_M2=ON — without it the viewer will not load
    # an `.m2` at all and every model reports a miss. The models are read from
    # the WoW install's CASC by path, so the listfile and TACT keys are always
    # passed, and a creature's skin comes from CreatureDisplayInfo as in game.
    [switch]$M2,

    # `.m2` streaming arm: parse without the `.anim` siblings and read one the
    # first time a sequence plays. Deliberately shares the -M2 baselines rather
    # than recording its own — the claim being gated is that deferring the reads
    # leaves the frame byte-identical, so:
    #
    #   .\scripts\render-diff.ps1 -Record -M2 -Golden
    #   .\scripts\render-diff.ps1 -Check  -M2 -Golden -LazyAnim   # must ALL MATCH
    [switch]$LazyAnim,
    # The `.wmo` arm: the -M2 arm's install and keys, one placement (three
    # z-fight), and a camera per corpus line: `|dist=`, `|x=`, `|y=`, `|z=`
    # (renderer units), `|pitch=`, `|far=`, `|clutter=<1..10>` for the detail
    # doodads' preset, and `|water=<0..3>` for `waterDetail` (keys `_w<n>`).
    #   .\scripts\render-diff.ps1 -Record -Wmo -Golden
    [switch]$Wmo,

    # The `id;path` listfile and TACT keys the -M2 arm resolves its corpus with.
    [string]$Listfile = 'C:/Projects/WhiteoutLib/Corpus/community-listfile.csv',
    [string]$TactKeys = 'C:/Projects/WhiteoutLib/Corpus/tactkeys.txt',
    # WoW Shadow Quality for the -M2 arm, 0 (Low) to 5; -1 keeps the default
    # (Ultra). 0 draws no shadow map and no ambient occlusion.
    [int]$WowShadows = -1,
    # WoW SSAO for the -M2 arm, 0 (Off) to 4 (Ultra); -1 keeps the default (Ultra).
    [int]$WowSsao = -1,

    # The `.m3` arm. Same shape as -M2, and needs -DWDX_ENABLE_M3=ON. Its
    # golden is *tonemapped* white rather than #FFFFFF: Sc2HeroesProfile reuses
    # the HD frame, and a linear 1.0 through the tonemap and bloom chain does
    # not land back at 1.0.
    [switch]$M3,

    # GATE G5 — the `.m3` *animation* arm (M3_ANIMATION_PLAN.md §2.2). Same
    # corpus root as -M3 and a separate corpus file whose lines carry a scripted
    # scenario per model, because "spawn and let it run" cannot reach the parts
    # of M3 playback that only exist once something asks for a second sequence.
    #
    # Its baselines are PROGRESSIVE by design and this is the one arm where that
    # is true: the wc3/wow baselines assert "nothing moved", and each animation
    # phase legitimately changes what M3 draws, so re-recording is the expected
    # outcome of a phase rather than an admission. Which phase last re-recorded
    # is what the commit message has to say.
    [switch]$M3Anim,

    # Track C — the `.m3` *ribbon* arm (RIBBON_REVIEW_PLAN.md §4). Same corpus
    # root as -M3, its own corpus file (verified `_BIR` carriers) and baselines
    # (`m3ribbon`). Each corpus line names the sequence that fires its ribbon,
    # so the arm draws a strip rather than an empty pose. Record G1/G2 baselines
    # only once each LOOKS right against an in-game capture — a ribbon that
    # draws the wrong shape still records a stable, wrong golden.
    [switch]$M3Ribbon,

    # Track C — the `.m3` *particle* arm (SC2_PARTICLE_PLAN.md §5). Same corpus
    # root as -M3, its own corpus file (`PAR_` carriers picked by CONTENT, from
    # the X2 survey) and baselines (`m3par`). Like -M3Anim its baselines are
    # PROGRESSIVE: each phase of the plan legitimately changes what an SC2
    # emitter draws, so the commit that re-records has to name the phase. The
    # vacuity anchor is `sc2par=` in the `[dtrace]` line — zero means the M3
    # producer never drew a particle and the arm proved nothing, however
    # stable its golden.
    [switch]$M3Particle,

    # GATE G6 — the `.m3` *material* arm (M3_SIMPLE_MATERIAL_DESIGN.md §7).
    # Same corpus root as -M3, its own corpus file and baselines (`sc2mat`).
    # Like -M3Anim these baselines are PROGRESSIVE: each material phase
    # legitimately changes what M3 draws, and the vacuity anchor is the -M3
    # arm's unlit golden — a phase whose sc2mat golden still matches the unlit
    # one proved nothing.
    [switch]$Sc2Mat,

    # The deferred-light sub-arm of -Sc2Mat: a scripted debug point light at a
    # fixed offset (the values live in test_main, not here, so every model
    # gets the identical light). Its own baselines (`sc2mat_lit`) — the claim
    # is that it differs from the light-off run.
    [switch]$DebugLight,

    # The solver arm of G5: same corpus and scenarios, but with the pose stages
    # on and a ground plane installed, so terrain IK and the turret are visible
    # to a golden at all. Its own baselines (`m3ik`) — the whole point is that
    # it differs from the solvers-off run, which is what the plain -M3Anim arm
    # keeps asserting stays put.
    [switch]$Solvers,
    # Ground plane height for -Solvers, in model units. The default of 0 puts it
    # at the scene origin; a model standing on it already needs no correction,
    # so a non-zero value is what makes the solve do work.
    [double]$GroundZ = 0,
    # Aim target for turrets, model space, as three components.
    [double[]]$Aim,

    # GATE G7 — the Diablo III arm: its own corpus file and baselines (`d3`,
    # `d3hd`). Its lines are storage paths (`Base/Appearance/<name>.app`) read
    # from the Diablo III install's CASC, as the -M2 arm reads WoW's.
    #
    # Its baselines are PROGRESSIVE, for -M3Anim's reason: every D3 phase
    # legitimately changes what D3 draws, so re-recording is the expected
    # outcome of a phase rather than an admission — and which phase last
    # re-recorded is what the commit message has to say. The wc3/wow/sc2
    # baselines are NOT progressive and are never re-recorded here.
    #
    # A green -D3 run is not enough on its own: if two different actors'
    # goldens come out byte-identical, the arm is proving nothing. That is the
    # trap that made the first -M3Anim recording vacuous.
    [switch]$D3,

    # The Diablo II Resurrected arm (D2R_MODELS_PLAN.md P3): its own corpus file
    # and baselines (`d2r`). Its lines are game paths (`data/hd/...model`), read
    # from the install's CASC as the spawn resolves them — under the `data:`
    # root, LOD 0 where the name has no suffix. PROGRESSIVE, for -D3's reason:
    # every D2R phase legitimately changes what D2R draws (P4 dresses, P5
    # animates, milestone 2 shades as the game does).
    [switch]$D2r,

    # The Overwatch arm (OVERWATCH_PLAN.md P6): its own corpus file and
    # baselines (`ow`). Its lines are GUIDs with their type's extension
    # (`02e0000000000003.stu`), read from the install's CASC. PROGRESSIVE, for
    # -D3's reason.
    [switch]$Ow,

    # The Diablo IV arm (D4_SUPPORT_PLAN.md P3.7): its own corpus file and
    # baselines (`d4`). Its lines are storage names (`base:meta\Actor\x.acr`),
    # read from the install's CASC. PROGRESSIVE, for -D3's reason: every D4
    # phase legitimately changes what D4 draws (P4 animates, P5 shades the
    # other families, the dyes and the game's tone map).
    [switch]$D4,
    # -D4's route B (D4_ROUTE_B_PLAN.md P15): the game's own programs, on
    # D3D12 (`--d4-route b`), into baselines of their own (`d4b`).
    [switch]$RouteB,
    # -Ow with the game's own programs (OVERWATCH_MATERIAL_PLAN.md M6), on
    # D3D12 (`--ow-route b`), into baselines of their own.
    [switch]$OwRoute,
    # -D4's route A alone (D4_EXACT_SHADERS_PLAN.md P22): `--d4-module off`,
    # the A/B against the module the plain arm draws; baselines `d4a`.
    [switch]$RouteA,
    # -D4's backend (P22): `--backend <api>`, baselines `d4_<api>`; the module's
    # picture there against its own on D3D12.
    [string]$D4Backend = '',

    # The glTF arm (GLTF_DESIGN §11 gate 6). Each WC3 corpus model is exported
    # to `.glb` by the viewer itself — the exporter is byte-stable, so the
    # export is part of what the baseline pins — and the trace then opens the
    # `.glb` through the glTF import path (Generic document, derived into
    # Reforged, drawn HD). Its baselines (`gltf`) are PROGRESSIVE for
    # -M3Anim's reason: every glTF phase legitimately changes what the round
    # trip draws.
    [switch]$Gltf,

    # The FBX and OBJ arms (FBX_OBJ_DESIGN §11 gate 9): -Gltf's shape, through
    # `--export-fbx` / `--export-obj` and the DCC import path. PROGRESSIVE
    # baselines (`fbx`, `obj`) for the same reason. OBJ carries no skeleton, so
    # its trace is the bind pose whatever the clip.
    [switch]$Fbx,
    [switch]$Obj,

    # The Warcraft III replaceable-texture arm (WC3_RENDER_COMPLETION_PLAN.md):
    # trees, bridges and cliffs read from the install, each drawn SD or HD as
    # its path says, under the tileset its line names; baselines `repl`.
    # PROGRESSIVE: a phase of that plan legitimately changes what they draw.
    [switch]$Replaceable,

    # Warcraft III HD's occlusion: 0 GTAO, 1 ASSAO, 2 ASSAO at full strength up
    # close, 3 none. -1 keeps the default, GTAO; the others have baselines of their own
    # (`_ao<n>`).
    [int]$Wc3Ao = -1,
    # Warcraft III HD's anti-aliasing on (`_aa`).
    [switch]$Wc3Aa,
    # And its supersampling in percent, 101 to 200 (`_ss<n>`).
    [int]$Wc3Ss = 100,

    # SD is the default mode; -Hd records the HD profile's baselines instead.
    # A full gate run does both — they are different draw paths.
    [switch]$Hd,

    # The debug-view arm (DEBUG_VIEW_DESIGN.md): a DebugView value, drawn by
    # every product's debug programs. Combines with any product arm and keeps
    # its own baselines (`_dbg<n>`). PROGRESSIVE: record one only once the
    # view looks right, since a wrong channel records as stably as a right one.
    # The byte-identical claim — nothing moves with the view off — is the
    # plain arms, not this one.
    [int]$DebugView = -1,
    # The mesh overlay's selection arm (DEBUG_VIEW_DESIGN.md §9): every Nth
    # vertex and triangle selected, the one after each hovered. Only visible
    # under a wireframe -DebugView.
    [int]$Select = 0,
    # The modelling levels' overlay (EDIT_MODE_MODELLING_PLAN.md MR1, G27): an
    # element display on every geoset (`cage+dots+diagonals+xray`), face ids
    # that join triangle pairs, every Nth edge selected by its own state, and a
    # hover of 16 vertices, edges or faces on each actor's first geoset. They
    # draw in every view. PROGRESSIVE, like -DebugView.
    [string]$Display = '',
    [switch]$FacePairs,
    [int]$EdgeSelect = 0,
    # Every Nth edge a UV mark (dashed) and the next a UV cut (EDIT_MODE_UV_PLAN.md U9).
    [int]$EdgeMark = 0,
    [string]$Hover = '',
    [int]$Frames = 30,
    [int]$Perturb = 0,
    [int]$CameraDistance = 350,
    # Escape hatch for a phase that legitimately perturbs sqDist. Using it must
    # be justified in the commit message, and CompareTraces refuses to combine
    # it with the exact constant-buffer hash.
    [double]$DistanceTolerance = 0,
    [string]$CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus/MDL',
    [string]$CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus.txt",
    [string]$BaselineDir = "$PSScriptRoot/../build/render-baselines",
    [string]$Exe = "$PSScriptRoot/../build/standalone/RelWithDebInfo/WhiteoutFlakes.exe"
)

if (-not $Record -and -not $Check) {
    Write-Error 'Pass -Record or -Check.'
    exit 2
}
# The perturbation arm reseeds actor ids, and particle::MixSeed mixes the actor
# id into every emitter's RNG stream. So a perturbed run draws *the same
# decisions* (the trace matches exactly) from *different particle positions*
# — the golden image legitimately differs on every particle-carrying model,
# 11 of the 17 in the corpus. Combining the two reports a total failure that
# means nothing, with `MATCH: identical` printed directly above each one.
#
# -Perturb answers "does the draw path depend on hash order". -Golden answers
# "did pixels move". Run them separately.
if ($Perturb -gt 0 -and $Golden) {
    Write-Error ('-Perturb and -Golden are not compatible: reseeding actor ids ' +
                 'changes the particle RNG stream, so the image differs by design ' +
                 'while the trace stays identical. Run them as separate arms.')
    exit 2
}

# -LazyAnim is a check-only arm by construction: it is compared against the
# baselines the eager run recorded, so recording with it on would compare the
# streaming path against itself and prove nothing.
if ($LazyAnim -and $Record) {
    Write-Error ('-LazyAnim is a -Check arm: record the baselines with the eager parse, ' +
                 'then check them with -LazyAnim.')
    exit 2
}

if (-not (Test-Path $Exe)) {
    Write-Error "Viewer not built: $Exe"
    exit 2
}
if (-not (Test-Path $BaselineDir)) {
    New-Item -ItemType Directory -Force $BaselineDir | Out-Null
}

$mode = if ($Hd) { 'hd' } else { 'sd' }
if ($Unlit) { $mode += '_unlit' }
if ((@($M2, $Wmo, $M3, $M3Anim, $M3Ribbon, $M3Particle, $Sc2Mat, $D3, $D2r, $D4, $Ow, $Gltf, $Fbx, $Obj, $Replaceable) | Where-Object { $_ }).Count -gt 1) {
    Write-Error '-M2, -Wmo, -M3, -M3Anim, -M3Ribbon, -M3Particle, -Sc2Mat, -D3, -D2r, -D4, -Ow, -Gltf, -Fbx, -Obj and -Replaceable are separate arms: pass one of them.'
    exit 2
}
if ($Solvers -and -not $M3Anim) {
    Write-Error '-Solvers is a -M3Anim arm: the pose stages only exist for `.m3`.'
    exit 2
}
if (($RouteB -or $RouteA -or $D4Backend) -and -not $D4) {
    Write-Error '-RouteB, -RouteA and -D4Backend are -D4 arms.'
    exit 2
}
if ($OwRoute -and -not $Ow) {
    Write-Error '-OwRoute is an -Ow arm.'
    exit 2
}
if ($RouteB -and ($RouteA -or $D4Backend)) {
    Write-Error '-RouteB runs the game''s programs on D3D12 alone.'
    exit 2
}
if ($DebugLight -and -not $Sc2Mat) {
    Write-Error '-DebugLight is a -Sc2Mat arm: only the M3 material frame consumes it.'
    exit 2
}
if (($PSBoundParameters.ContainsKey('Listfile') -or $PSBoundParameters.ContainsKey('TactKeys') -or
     $WowShadows -ge 0 -or $WowSsao -ge 0) -and -not ($M2 -or $Wmo)) {
    Write-Error '-Listfile, -TactKeys, -WowShadows and -WowSsao are -M2 and -Wmo arms.'
    exit 2
}
# The WoW arms read their corpus from the install's CASC by storage path.
$wow = $M2 -or $Wmo
# So do the StarCraft II arms, line by line: a path under `mods/` or
# `campaigns/` is read from StarCraft II's storage, or Heroes' alone when it
# names a `.stormmod`. Any other line is a loose file under the corpus root
# (`Sc2BetaM3/` is still on disk).
$m3Arm = $M3 -or $M3Anim -or $M3Ribbon -or $M3Particle -or $Sc2Mat
function Get-M3Storage([string]$path) {
    if (-not $m3Arm -or $path -notmatch '^(mods|campaigns)/') { return $null }
    if ($path -match '\.stormmod/') { 'heroes' } else { 'sc2' }
}
if ($wow) {
    foreach ($f in @($Listfile, $TactKeys)) {
        if (-not (Test-Path $f)) {
            Write-Error "Not found: $f"
            exit 2
        }
    }
    $mode = if ($Wmo) { 'wmo' } else { 'm2' }
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = if ($Wmo) { "$PSScriptRoot/../tools/particle_diff/corpus_wmo.txt" }
                      else { "$PSScriptRoot/../tools/particle_diff/corpus_m2.txt" }
    }
}
if ($M3 -or $M3Anim) {
    $mode = if ($M3Anim) { if ($Solvers) { 'm3ik' } else { 'm3anim' } } else { 'm3' }
    if (-not $PSBoundParameters.ContainsKey('CorpusRoot')) {
        $CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus'
    }
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = if ($M3Anim) { "$PSScriptRoot/../tools/particle_diff/corpus_m3_anim.txt" }
                      else { "$PSScriptRoot/../tools/particle_diff/corpus_m3.txt" }
    }
    # A 30-frame capture at 60 Hz is half a second — long enough for a static
    # pose and far too short for a cross-fade to start and settle. The scenario
    # frames in the corpus file are written against this default.
    if ($M3Anim -and -not $PSBoundParameters.ContainsKey('Frames')) {
        $Frames = 120
    }
}
if ($M3Ribbon) {
    $mode = 'm3ribbon'
    if (-not $PSBoundParameters.ContainsKey('CorpusRoot')) {
        $CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus'
    }
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_m3_ribbon.txt"
    }
    # A ribbon pre-rolls a trail at spawn and then grows it frame by frame; the
    # 30-frame default is too short to fill and settle the strip, so match
    # -M3Anim's half-second capture. The corpus `seq=` clips are written for it.
    if (-not $PSBoundParameters.ContainsKey('Frames')) {
        $Frames = 120
    }
}
if ($M3Particle) {
    $mode = 'm3par'
    if (-not $PSBoundParameters.ContainsKey('CorpusRoot')) {
        $CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus'
    }
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_m3_particle.txt"
    }
    # An emitter fills over its particles' lifetime and then reaches a steady
    # state; the 30-frame default catches most carriers mid-fill, where the
    # count still depends on exactly which frame the capture stopped on. Half a
    # second, like -M3Anim and -M3Ribbon, and the `seq=` clips are written for it.
    if (-not $PSBoundParameters.ContainsKey('Frames')) {
        $Frames = 120
    }
}
if ($D3) {
    # Keeps -Hd and -Unlit in the key: `d3` alone made the HD run overwrite the SD baselines.
    $mode = 'd3' + ($mode -replace '^sd', '')
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_d3.txt"
    }
}
if ($D2r) {
    # The product picks the frame, so -Hd changes nothing here and is not keyed.
    $mode = 'd2r' + ($mode -replace '^(sd|hd)', '')
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_d2r.txt"
    }
}
if ($D4) {
    $mode = $(if ($RouteB) { 'd4b' } elseif ($RouteA) { 'd4a' } else { 'd4' }) +
            $(if ($D4Backend) { "_$D4Backend" } else { '' }) + ($mode -replace '^(sd|hd)', '')
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_d4.txt"
    }
}
if ($Ow) {
    $mode = $(if ($OwRoute) { 'owb' } else { 'ow' }) + ($mode -replace '^(sd|hd)', '')
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_ow.txt"
    }
}
if ($Replaceable) {
    $mode = 'repl'
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/particle_diff/corpus_replaceable.txt"
    }
}
if ($Gltf) {
    # The WC3 corpus defaults stand: the arm's inputs are the same models the
    # plain arms draw, just round-tripped through glTF first.
    $mode = 'gltf'
}
if ($Fbx) { $mode = 'fbx' }
if ($Obj) { $mode = 'obj' }
# The round-trip arms: which export flag writes the file the trace opens.
$crossing = if ($Gltf) { @('gltf', '.glb', '--export-gltf') }
            elseif ($Fbx) { @('fbx', '.fbx', '--export-fbx') }
            elseif ($Obj) { @('obj', '.obj', '--export-obj') }
            else { $null }
if ($Sc2Mat) {
    $mode = if ($DebugLight) { 'sc2mat_lit' } else { 'sc2mat' }
    if (-not $PSBoundParameters.ContainsKey('CorpusRoot')) {
        $CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus'
    }
    if (-not $PSBoundParameters.ContainsKey('CorpusFile')) {
        $CorpusFile = "$PSScriptRoot/../tools/sc2_material_corpus.txt"
    }
}

if ($Wc3Ao -gt 0) { $mode += "_ao$Wc3Ao" }
if ($Wc3Aa) { $mode += '_aa' }
if ($Wc3Ss -gt 100) { $mode += "_ss$Wc3Ss" }
if ($DebugView -ge 0) { $mode += "_dbg$DebugView" }
if ($Select -gt 0) { $mode += "_sel$Select" }
if ($Display -ne '') { $mode += "_disp" + ($Display -replace '\+', '-') }
if ($FacePairs) { $mode += "_pairs" }
if ($EdgeSelect -gt 0) { $mode += "_esel$EdgeSelect" }
if ($EdgeMark -gt 0) { $mode += "_emark$EdgeMark" }
if ($Hover -ne '') { $mode += "_hov$Hover" }

# One entry per corpus line. The animation corpus adds whitespace-separated
# `key=value` scenario tokens after the path; every other corpus is a bare path
# per line and MUST stay that way — the WC3 corpus has directories with spaces
# in them ("HoTS Maiev High Priestess Upgraded/Maiev.mdx"), so tokenising those
# lines would split a path into a path plus garbage.
$entries = Get-Content $CorpusFile |
    ForEach-Object { ($_ -split '#')[0].Trim() } |
    Where-Object { $_ -ne '' } |
    ForEach-Object {
        $line = $_
        $e = [ordered]@{ Path = $line; Seq = ''; Switch = ''; Layer = ''; Blend = ''; Weight = ''; Anim = ''; Subtrack = ''; NoGlobals = $false; D3Equip = @(); D3Dyes = @(); D3Sheathed = $false; D2rParts = @(); D2rItems = @(); D2rClass = ''; D4Dye = ''; D4Outfit = ''; Frames = ''; Tag = ''; Light = ''; Area = ''; Tileset = ''; Camera = [ordered]@{} }
        # Any corpus line may carry `|seq=<name>` after the path. `|` and not
        # whitespace, because the WC3/WoW corpora have paths with spaces in
        # them — this is what lets the bare arms pin a model in the one
        # sequence whose emitters actually fire (the RIBB carriers draw zero
        # ribbons in the default pose, which made the arm's ribbon coverage
        # vacuous until 2026-09-08). An -M2 line may also carry `|light=<id>`,
        # the WoW `Light` row the model is lit by, and `|area=<id>`, the
        # `AreaTable` row whose multiplier a unit's ambient takes.
        if ($line -match '\|') {
            $parts = $line -split '\|'
            $e.Path = $parts[0].Trim()
            for ($t = 1; $t -lt $parts.Count; $t++) {
                $token = $parts[$t].Trim()
                if ($Wmo -and $token -match '^(?<k>dist|x|y|z|pitch|far|clutter|water)=(?<v>.+)$') {
                    $e.Camera[$Matches.k] = $Matches.v.Trim()
                    continue
                }
                if ($Replaceable -and $token -match '^dist=(?<v>[0-9]+)$') { $e.Camera['dist'] = $Matches.v; continue }
                if ($Replaceable -and $token -match '^tileset=(?<v>[A-Za-z])$') { $e.Tileset = $Matches.v; continue }
                if ($token -notmatch '^(?<k>seq|light|area)=(?<v>.+)$' -or ($Matches.k -ne 'seq' -and -not $wow)) {
                    Write-Error "Malformed |token '$($parts[$t])' in: $line"
                    exit 2
                }
                if ($Matches.k -eq 'light') { $e.Light = $Matches.v.Trim() }
                elseif ($Matches.k -eq 'area') { $e.Area = $Matches.v.Trim() }
                else { $e.Seq = $Matches.v.Trim() }
            }
        }
        # The D3 corpus also carries scenario tokens (its paths have no
        # spaces): `equip=slot:Item[,slot:Item...]`, `dye=slot:N[,...]`,
        # `sheathed=on`, `dist=` for the camera (a scene tile is far bigger
        # than an actor), and `tag=` to name the baseline so two scenarios of
        # one model do not collide.
        if ($D3 -and ($line -match '\s')) {
            $tok = $line -split '\s+'
            $e.Path = $tok[0]
            for ($t = 1; $t -lt $tok.Count; $t++) {
                if ($tok[$t] -notmatch '^(?<k>[a-z]+)=(?<v>.+)$') {
                    Write-Error "Malformed scenario token '$($tok[$t])' in: $line"
                    exit 2
                }
                $k = $Matches.k; $v = $Matches.v
                switch ($k) {
                    'equip'    { $e.D3Equip = $v -split ',' | ForEach-Object { $_ -replace ':', '=' } }
                    'dye'      { $e.D3Dyes = $v -split ',' | ForEach-Object { $_ -replace ':', '=' } }
                    'sheathed' { $e.D3Sheathed = ($v -eq 'on' -or $v -eq '1') }
                    'tag'      { $e.Tag = $v }
                    'dist'     { $e.Camera['dist'] = $v }
                    default    { Write-Error "Unknown D3 scenario key '$k' in: $line"; exit 2 }
                }
            }
        }
        # The D2R corpus frames each line: `dist=` and `z=`, the camera's
        # distance and target height, since a scimitar and a barracks stack
        # differ by an order of magnitude. A unit file also takes
        # `part=slot:variant[,...]` (slot `*` for every slot offering it),
        # `item=place:item.json[,...]` (head, rhand, lhand, shield) and `tag=`
        # to name the baseline, so two dresses of one unit do not collide.
        # P5 adds `seq=` (a state, played from the trace's first frame),
        # `class=` (the weapon class its states play for) and `frames=` (how
        # far in the golden is taken, 1/60 s each): two offsets of one state
        # are two baselines, and a frozen pose shows as two equal goldens.
        # -D4 reads the same grammar, of which it uses `dist=`, `z=`, `seq=`
        # (a sequence by name: `AnimKey_Walk`) and `frames=`, and adds `dye=`
        # (the install's Dye by name: `Purple`), `outfit=` (a player's,
        # mount's or NPC's, as `--d4-outfit` takes it: `tier:3,sheathed`) and
        # `fly=` (`--draw-trace-fly`: a trail shows only behind what moves).
        # -Ow uses `dist=`, `z=`, `frames=`, `tag=` and `seq=`, a clip's number,
        # and adds `x=`, `y=` and `far=`: a map's pieces stand where the map has
        # them, and a sea or a backdrop lies past the camera's own far clip.
        if (($D2r -or $D4 -or $Ow) -and ($line -match '\s')) {
            $tok = $line -split '\s+'
            $e.Path = $tok[0]
            for ($t = 1; $t -lt $tok.Count; $t++) {
                if ($tok[$t] -notmatch '^(?<k>dist|x|y|z|far|part|item|tag|seq|class|frames|dye|outfit|fly)=(?<v>.+)$') {
                    Write-Error "Unknown scenario token '$($tok[$t])' in: $line"
                    exit 2
                }
                $k = $Matches.k; $v = $Matches.v
                switch ($k) {
                    'part'   { $e.D2rParts += @($v -split ',' | ForEach-Object { $_ -replace ':', '=' }) }
                    'item'   { $e.D2rItems += @($v -split ',' | ForEach-Object { $_ -replace ':', '=' }) }
                    'tag'    { $e.Tag = $v }
                    'seq'    { $e.Seq = $v }
                    'class'  { $e.D2rClass = $v }
                    'frames' { $e.Frames = $v }
                    'dye'    {
                        if (-not $D4) { Write-Error "dye= is -D4's, in: $line"; exit 2 }
                        $e.D4Dye = $v
                    }
                    'outfit' {
                        if (-not $D4) { Write-Error "outfit= is -D4's, in: $line"; exit 2 }
                        $e.D4Outfit = $v
                    }
                    'fly'    {
                        if (-not $D4) { Write-Error "fly= is -D4's, in: $line"; exit 2 }
                        $e.Camera[$k] = $v
                    }
                    default  {
                        if (-not $Ow -and $k -in 'x', 'y', 'far') { Write-Error "$k= is -Ow's, in: $line"; exit 2 }
                        $e.Camera[$k] = $v
                    }
                }
            }
        }
        # The ribbon and particle arms share this scenario grammar: a carrier
        # names the `seq=` clip that fires its emitter. Their corpus paths have
        # no spaces.
        if ($M3Anim -or $M3Ribbon -or $M3Particle) {
            $tok = $line -split '\s+'
            $e.Path = $tok[0]
            for ($t = 1; $t -lt $tok.Count; $t++) {
                if ($tok[$t] -notmatch '^(?<k>[a-z]+)=(?<v>.+)$') {
                    Write-Error "Malformed scenario token '$($tok[$t])' in: $line"
                    exit 2
                }
                $k = $Matches.k; $v = $Matches.v
                switch ($k) {
                    'seq'    { $e.Seq = $v }
                    'switch' { $e.Switch = $v }
                    'layer'  { $e.Layer = $v }
                    'blend'  { $e.Blend = $v }
                    'weight' { $e.Weight = $v }
                    'anim'   { $e.Anim = $v }
                    'subtrack' { $e.Subtrack = $v }
                    'globals'  { $e.NoGlobals = ($v -eq 'off') }
                    default  { Write-Error "Unknown scenario key '$k' in: $line"; exit 2 }
                }
            }
        }
        [pscustomobject]$e
    }

$pass = 0
$fail = 0
$failed = @()

foreach ($entry in $entries) {
    $rel = $entry.Path
    $storage = Get-M3Storage $rel
    # A storage path: a miss shows up as a failed spawn, not here.
    $stored = $wow -or $storage -or $D3 -or $D2r -or $D4 -or $Ow
    # The corpus names Warcraft III's own models as its loose copy had them
    # (`war3.w3mod/_hd.w3mod/units/...`); without that copy they are the install's.
    # -Replaceable has no loose copies: a line without the prefix is a stored path
    # that no tier or tileset has been picked for yet.
    if ($Replaceable) { $stored = $true }
    if (-not $stored -and $rel -match '^war3\.w3mod[:/]' -and -not (Test-Path -LiteralPath (Join-Path $CorpusRoot ($rel -replace ':', '/')))) {
        $rel = $rel -replace '\.w3mod/', '.w3mod:'
        $stored = $true
    }
    $model = if ($Ow) { "contentmanifestfiles/windows-rdev/$rel" } elseif ($stored) { $rel } else { Join-Path $CorpusRoot $rel }
    if (-not $stored -and -not (Test-Path $model)) {
        Write-Host "SKIP (missing): $rel" -ForegroundColor DarkYellow
        continue
    }
    $anim = if (-not $entry.Anim) { '' }
            elseif (Get-M3Storage $entry.Anim) { $entry.Anim }
            else { Join-Path $CorpusRoot $entry.Anim }
    if ($anim -and -not (Get-M3Storage $entry.Anim) -and -not (Test-Path $anim)) {
        Write-Host "SKIP (missing anim): $($entry.Anim)" -ForegroundColor DarkYellow
        continue
    }

    # Flatten the relative path into a single baseline filename. The scenario's
    # start sequence joins the key so one model can appear in the corpus more
    # than once — different sequences of the same unit are different baselines,
    # not a collision.
    # A stored `.m3` keys as its loose copy did (`Sc2M3/<name>`, `HotSM3/<name>`),
    # so a baseline keeps its name across the move to CASC.
    $keyPath = if ($storage) { (@{ sc2 = 'Sc2M3'; heroes = 'HotSM3' })[$storage] + '/' + ($rel -split '/')[-1] }
               elseif ($D4) { $rel -replace '^base:', '' }   # no colon in a file name
               elseif ($Ow) { $rel -replace '\.[^.]*$', '' }
               elseif ($rel -like 'war3.w3mod:*') { $rel -replace '\.w3mod:', '.w3mod/' }
               else { $rel }
    $key = (($keyPath -replace '[\\/ ]', '_') -replace '\.(mdx|m2|m3|app|acr|wmo|model|json)$', '') + "_$mode"
    if ($entry.Seq)  { $key += '_' + ($entry.Seq -replace '[^A-Za-z0-9]', '') }
    if ($entry.D2rClass) { $key += '_' + ($entry.D2rClass -replace '[^A-Za-z0-9]', '') }
    if ($entry.Frames) { $key += '_f' + ($entry.Frames -replace '[^0-9]', '') }
    if ($entry.D4Dye) { $key += '_dye' + ($entry.D4Dye -replace '[^A-Za-z0-9]', '') }
    if ($entry.D4Outfit) { $key += '_' + ($entry.D4Outfit -replace '[^A-Za-z0-9]', '') }
    if ($entry.Anim) { $key += '_' + ([IO.Path]::GetFileNameWithoutExtension($entry.Anim) -replace '[^A-Za-z0-9]', '') }
    # Sub-track and globals join the key so the shield-on and shield-off runs of
    # one model are two baselines. `layer=` deliberately does NOT — three
    # scenarios already carry baselines under keys built without it, and
    # renaming them would silently orphan all three.
    if ($entry.Subtrack -ne '') { $key += '_st' + (($entry.Subtrack -replace '-', 'neg') -replace '[^A-Za-z0-9]', '') }
    if ($entry.NoGlobals) { $key += '_nogl' }
    if ($entry.Tag) { $key += '_' + ($entry.Tag -replace '[^A-Za-z0-9]', '') }
    if ($entry.Light) { $key += '_light' + ($entry.Light -replace '[^0-9]', '') }
    if ($entry.Area) { $key += '_area' + ($entry.Area -replace '[^0-9]', '') }
    if ($entry.Tileset) { $key += '_t' + $entry.Tileset }
    if ($entry.Camera.Contains('dist')) { $key += '_d' + ($entry.Camera['dist'] -replace '[^0-9]', '') }
    if ($entry.Camera.Contains('fly')) { $key += '_fly' + ($entry.Camera['fly'] -replace '[^0-9]', '') }
    if ($entry.Camera.Contains('water')) { $key += '_w' + ($entry.Camera['water'] -replace '[^0-9]', '') }
    $trace = Join-Path $BaselineDir "$key.txt"
    $image = Join-Path $BaselineDir "$key.raw"

    # The round-trip arms export first and trace the export: the file is
    # regenerated every run on purpose, so the baseline covers the current
    # exporter and importer, not a stale file.
    if ($crossing) {
        $crossDir = Join-Path $BaselineDir "$($crossing[0])_models"
        if (-not (Test-Path $crossDir)) { New-Item -ItemType Directory -Force $crossDir | Out-Null }
        $written = Join-Path $crossDir "$key$($crossing[1])"
        & $Exe $model $crossing[2] $written 2>&1 | Out-Null
        if (-not (Test-Path $written)) {
            Write-Host "SKIP ($($crossing[0]) export failed): $rel" -ForegroundColor DarkYellow
            continue
        }
        $model = $written
    }

    $distance = if ($entry.Camera.Contains('dist')) { $entry.Camera['dist'] } else { $CameraDistance }
    $frameCount = if ($entry.Frames) { $entry.Frames } else { $Frames }
    $argv = @('--draw-trace', $model, '--trace-frames', $frameCount,
              '--draw-trace-camera-distance', $distance)
    if ($Wmo) {
        $argv += @('--draw-trace-instances', 1)
        foreach ($k in @('x', 'y', 'z')) {
            if ($entry.Camera.Contains($k)) { $argv += @("--draw-trace-camera-target-$k", $entry.Camera[$k]) }
        }
        if ($entry.Camera.Contains('pitch')) { $argv += @('--draw-trace-camera-pitch', $entry.Camera['pitch']) }
        if ($entry.Camera.Contains('far')) { $argv += @('--draw-trace-camera-far', $entry.Camera['far']) }
        if ($entry.Camera.Contains('clutter')) { $argv += @('--draw-trace-wow-ground-clutter', $entry.Camera['clutter']) }
        if ($entry.Camera.Contains('water')) { $argv += @('--draw-trace-wow-water-detail', $entry.Camera['water']) }
    }
    # An interchange import derives into Reforged, which draws HD by construction.
    if ($crossing) { $argv += '--draw-trace-hd' }
    if ($anim)         { $argv += @('--attach-anim', $anim) }
    if ($entry.Seq)    { $argv += @('--draw-trace-anim', $entry.Seq) }
    if ($entry.Switch) {
        $s = $entry.Switch -split ':', 2
        $argv += @('--draw-trace-anim-switch', $s[0], $s[1])
    }
    if ($entry.Layer) {
        $l = $entry.Layer -split ':', 2
        $argv += @('--draw-trace-anim-layer', $l[0], $l[1])
    }
    if ($entry.Blend)  { $argv += @('--draw-trace-anim-blend', $entry.Blend) }
    if ($entry.Weight) { $argv += @('--draw-trace-anim-weight', $entry.Weight) }
    if ($entry.Subtrack -ne '') { $argv += @('--draw-trace-anim-subtrack', $entry.Subtrack) }
    if ($entry.NoGlobals) { $argv += '--draw-trace-anim-no-globals' }
    foreach ($eq in $entry.D3Equip) { $argv += @('--d3-equip', $eq) }
    foreach ($dy in $entry.D3Dyes) { $argv += @('--d3-dye', $dy) }
    if ($entry.D3Sheathed) { $argv += '--d3-sheathed' }
    if ($entry.D3Equip.Count -gt 0 -and $PSBoundParameters.ContainsKey('CorpusRoot')) { $argv += @('--content-root', $CorpusRoot) }
    if ($Solvers) {
        $argv += @('--draw-trace-solvers', '--draw-trace-ground', $GroundZ)
        if ($Aim -and $Aim.Count -eq 3) {
            $argv += @('--draw-trace-aim', $Aim[0], $Aim[1], $Aim[2])
        }
    }
    if ($Hd -or ($Replaceable -and $rel -match '_(hd|de)\.w3mod:')) { $argv += '--draw-trace-hd' }
    if ($Replaceable) { $argv += @('--draw-trace-instances', 1, '--draw-trace-camera-target-z', [int]($distance / 6)) }
    if ($entry.Tileset) { $argv += @('--draw-trace-tileset', $entry.Tileset) }
    if ($DebugLight) { $argv += '--draw-trace-debug-light' }
    if ($Unlit) { $argv += '--draw-trace-unlit' }
    if ($DebugView -ge 0) { $argv += @('--draw-trace-debug-view', $DebugView) }
    if ($Select -gt 0) { $argv += @('--draw-trace-select', $Select) }
    if ($Display -ne '') { $argv += @('--draw-trace-display', $Display) }
    if ($FacePairs) { $argv += '--draw-trace-face-pairs' }
    if ($EdgeSelect -gt 0) { $argv += @('--draw-trace-edge-select', $EdgeSelect) }
    if ($EdgeMark -gt 0) { $argv += @('--draw-trace-edge-mark', $EdgeMark) }
    if ($Hover -ne '') { $argv += @('--draw-trace-hover', $Hover) }
    if ($LazyAnim) { $argv += '--draw-trace-lazy-anim' }
    if ($wow) { $argv += @('--draw-trace-game', 'wow', '--listfile', $Listfile, '--tact-keys', $TactKeys) }
    if ($storage) { $argv += @('--draw-trace-game', $storage) }
    if ($D3) { $argv += @('--draw-trace-game', 'd3') }
    if ($D2r) {
        # One placement: a barracks stack is wider than the instance spacing.
        $argv += @('--draw-trace-game', 'd2r', '--draw-trace-instances', 1)
        if ($entry.Camera.Contains('z')) { $argv += @('--draw-trace-camera-target-z', $entry.Camera['z']) }
        foreach ($p in $entry.D2rParts) { $argv += @('--d2r-part', $p) }
        foreach ($i in $entry.D2rItems) { $argv += @('--d2r-item', $i) }
        if ($entry.D2rClass) { $argv += @('--d2r-weapon-class', $entry.D2rClass) }
    }
    if ($Ow) {
        $argv += @('--draw-trace-game', 'ow', '--draw-trace-instances', 1)
        if ($OwRoute) { $argv += @('--backend', 'd3d12', '--ow-route', 'b') }
        foreach ($k in 'x', 'y', 'z') {
            if ($entry.Camera.Contains($k)) { $argv += @("--draw-trace-camera-target-$k", $entry.Camera[$k]) }
        }
        if ($entry.Camera.Contains('far')) { $argv += @('--draw-trace-camera-far', $entry.Camera['far']) }
    }
    if ($D4) {
        $argv += @('--draw-trace-game', 'd4', '--draw-trace-instances', 1)
        if ($entry.Camera.Contains('z')) { $argv += @('--draw-trace-camera-target-z', $entry.Camera['z']) }
        if ($entry.Camera.Contains('fly')) { $argv += @('--draw-trace-fly', $entry.Camera['fly']) }
        if ($entry.D4Dye) { $argv += @('--d4-dye', $entry.D4Dye) }
        if ($entry.D4Outfit) { $argv += @('--d4-outfit', $entry.D4Outfit) }
        if ($RouteB) { $argv += @('--backend', 'd3d12', '--d4-route', 'b') }
        if ($RouteA) { $argv += @('--d4-module', 'off') }
        if ($D4Backend) { $argv += @('--backend', $D4Backend) }
    }
    if ($Wc3Ao -ge 0) { $argv += @('--draw-trace-wc3-ao', $Wc3Ao) }
    if ($Wc3Aa) { $argv += '--draw-trace-wc3-aa' }
    if ($Wc3Ss -gt 100) { $argv += @('--draw-trace-wc3-ss', $Wc3Ss) }
    if ($WowShadows -ge 0) { $argv += @('--draw-trace-wow-shadows', $WowShadows) }
    if ($WowSsao -ge 0) { $argv += @('--draw-trace-wow-ssao', $WowSsao) }
    if ($entry.Light) { $argv += @('--draw-trace-wow-light', $entry.Light) }
    if ($entry.Area) { $argv += @('--draw-trace-wow-area', $entry.Area) }
    if ($Perturb -gt 0) { $argv += @('--draw-trace-perturb', $Perturb) }
    if ($Golden) { $argv += @('--draw-trace-golden', $image) }

    if ($Record) {
        $argv += @('--draw-trace-record', $trace)
    } else {
        if (-not (Test-Path $trace)) {
            Write-Host "SKIP (no baseline): $rel" -ForegroundColor DarkYellow
            continue
        }
        $argv += @('--draw-trace-check', $trace)
        if ($DistanceTolerance -gt 0) {
            $argv += @('--draw-trace-distance-tol', $DistanceTolerance)
        }
    }

    $out = & $Exe @argv 2>&1 | Select-String -Pattern '^\[dtrace\]'
    if ($LASTEXITCODE -eq 0) {
        $pass++
        Write-Host "PASS  $rel" -ForegroundColor Green
    } else {
        $fail++
        $failed += $rel
        Write-Host "FAIL  $rel" -ForegroundColor Red
        $out | ForEach-Object { Write-Host "      $_" -ForegroundColor Red }
    }
}

Write-Host ''
if ($Record) {
    Write-Host "Recorded $pass $mode baseline(s) into $BaselineDir"
} else {
    $arm = if ($Perturb -gt 0) { " (perturb $Perturb)" } else { '' }
    Write-Host "ALL MATCH$($arm): $pass passed, $fail failed"
}
if ($fail -gt 0) {
    Write-Host 'Failing models:'
    $failed | ForEach-Object { Write-Host "  $_" }
    exit 1
}
exit 0
