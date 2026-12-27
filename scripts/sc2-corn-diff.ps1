# The picture gate of SC2_CORN_EXPORT_FIX_PLAN.md (phase 0.2): StarCraft II and
# Heroes particles and ribbons exported as PopcornFX effects, drawn against the
# native `.m3`, geosets hidden, HD.
#
#   .\scripts\sc2-corn-diff.ps1 -Exe <build>\standalone\WhiteoutFlakes.exe
#
# For each carrier in the corpus file the viewer exports the model, then plays
# the native one and the export from the draw-trace camera, one instance, and
# writes every frame at 64x64. A clip's frames are cut into ten windows, and
# each window's mean is taken over the variant's own empty frame
# (`--draw-trace-no-particles`): the two games' grounds are not one picture.
#
# Per carrier it prints:
#   * energy: the summed |difference| from the empty frame, export over native.
#     1 is right; it says too bright, too large or missing, not which;
#   * err: the summed |export - native| of the blurred windows, over native's
#     energy. 0 is the same picture, 2 is one that shares nothing with it. A
#     cloud is random, so a right one still reads about 0.2 to 0.5;
#   * tint: the red, green and blue the export adds over native's, as shares.
# Against the saved numbers (`-Baseline`, a file under
# tools/particle_diff/baselines) a carrier whose err grew by more than
# -Tolerance is WORSE and fails the run; -Save writes them.
#
# The team colour is a blue the two games share: StarCraft II's palette darkens
# most of Warcraft III's, its red to a quarter where it glows.
#
# The strips (native above export, the ten windows) land in
# -OutDir\<carrier>.png, to be looked at: the numbers say where to look.
#
# A carrier line may end in `|anim=` (the native sequence), `|to=` (the
# export's name for it; its first one by default, or the same name),
# `|dist=`, `|z=`, `|pitch=`, `|bg=` (the camera and the ground, 0..255),
# `|frames=` and `|note=`.

[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$CorpusFile = '',
    [string]$OutDir = '',
    [string]$Baseline = '',
    # Only the carriers whose line matches this pattern.
    [string]$Only = '',
    [double]$Tolerance = 0.08,
    # Every -Of-th carrier from the -Part-th on: parts run beside one another.
    [int]$Part = 0,
    [int]$Of = 1,
    [switch]$Save,
    # Draw the exports an earlier run left in -OutDir.
    [switch]$KeepExports
)

$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build/standalone/WhiteoutFlakes.exe' }
if (-not $CorpusFile) { $CorpusFile = Join-Path $root 'tools/particle_diff/corpus_sc2_corn.txt' }
if (-not $OutDir) { $OutDir = Join-Path $root 'build/sc2-corn-diff' }
if (-not $Baseline) { $Baseline = Join-Path $root 'tools/particle_diff/baselines/sc2_corn.csv' }
foreach ($need in @($Exe, $CorpusFile)) {
    if (-not (Test-Path $need)) { Write-Error "Missing: $need"; exit 2 }
}
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;

public static class Sc2CornDiff {
    const int N = 64, W = 10, Px = N * N * 3;

    // Ten windows' means of a frames file, RGB 0..255.
    public static float[][] Windows(string path) {
        byte[] b = File.ReadAllBytes(path);
        int frame = N * N * 4, frames = b.Length / frame;
        float[][] o = new float[W][];
        for (int w = 0; w < W; ++w) {
            o[w] = new float[Px];
            int a = w * frames / W, e = Math.Max(a + 1, (w + 1) * frames / W);
            for (int f = a; f < e && f < frames; ++f)
                for (int i = 0; i < N * N; ++i)
                    for (int c = 0; c < 3; ++c)
                        o[w][i * 3 + c] += b[f * frame + i * 4 + c] / (float)(e - a);
        }
        return o;
    }

    public static float[] Last(string path) {
        byte[] b = File.ReadAllBytes(path);
        int frame = N * N * 4, at = (b.Length / frame - 1) * frame;
        float[] o = new float[Px];
        for (int i = 0; i < N * N; ++i)
            for (int c = 0; c < 3; ++c) o[i * 3 + c] = b[at + i * 4 + c];
        return o;
    }

    static float[] Over(float[] img, float[] bg) {
        float[] a = new float[Px], b = new float[Px];
        // Under two steps of 255 is the readback's rounding, not an effect.
        for (int k = 0; k < Px; ++k) { float d = img[k] - bg[k]; a[k] = Math.Abs(d) < 2 ? 0 : d; }
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
                for (int c = 0; c < 3; ++c) {
                    float s = 0; int k = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            int xx = x + dx, yy = y + dy;
                            if (xx < 0 || yy < 0 || xx >= N || yy >= N) continue;
                            s += a[(yy * N + xx) * 3 + c]; ++k;
                        }
                    b[(y * N + x) * 3 + c] = s / k;
                }
        return b;
    }

    // energy native, energy export, err, and each side's added RGB.
    public static double[] Measure(float[][] n, float[] nbg, float[][] e, float[] ebg) {
        double[] o = new double[9];
        for (int w = 0; w < W; ++w) {
            float[] a = Over(n[w], nbg), b = Over(e[w], ebg);
            for (int k = 0; k < Px; ++k) {
                o[0] += Math.Abs(a[k]) / 255; o[1] += Math.Abs(b[k]) / 255;
                o[2] += Math.Abs(a[k] - b[k]) / 255;
                o[3 + k % 3] += a[k]; o[6 + k % 3] += b[k];
            }
        }
        return o;
    }

    public static void Strip(float[][] n, float[][] e, string path) {
        const int S = 3;
        using (Bitmap bmp = new Bitmap(N * W, N * 2, PixelFormat.Format24bppRgb)) {
            for (int r = 0; r < 2; ++r)
                for (int w = 0; w < W; ++w)
                    for (int i = 0; i < N * N; ++i) {
                        float[] p = (r == 0 ? n : e)[w];
                        bmp.SetPixel(w * N + i % N, r * N + i / N,
                                     Color.FromArgb((int)p[i * 3], (int)p[i * 3 + 1], (int)p[i * 3 + 2]));
                    }
            using (Bitmap big = new Bitmap(bmp.Width * S, bmp.Height * S))
            using (Graphics g = Graphics.FromImage(big)) {
                g.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.NearestNeighbor;
                g.PixelOffsetMode = System.Drawing.Drawing2D.PixelOffsetMode.Half;
                g.DrawImage(bmp, 0, 0, big.Width, big.Height);
                big.Save(path, ImageFormat.Png);
            }
        }
    }
}
'@

$entries = Get-Content $CorpusFile |
    ForEach-Object { ($_ -split '#')[0].Trim() } |
    Where-Object { $_ -ne '' -and ($Only -eq '' -or $_ -match $Only) } |
    ForEach-Object {
        $parts = $_ -split '\|'
        $e = @{ path = $parts[0].Trim(); anim = ''; to = ''; dist = '700'; z = '60'; pitch = '0.3'
                bg = '60,60,60'; frames = '60'; note = '' }
        for ($t = 1; $t -lt $parts.Count; $t++) {
            if ($parts[$t].Trim() -notmatch '^(?<k>[a-z]+)=(?<v>.+)$' -or -not $e.ContainsKey($Matches.k)) {
                Write-Error "Malformed |token '$($parts[$t])' in: $_"
                exit 2
            }
            $e[$Matches.k] = $Matches.v.Trim()
        }
        $e
    }
$entries = @(for ($i = $Part; $i -lt @($entries).Count; $i += $Of) { @($entries)[$i] })

$saved = @{}
if (Test-Path $Baseline) { Import-Csv $Baseline | ForEach-Object { $saved[$_.carrier] = $_ } }

function Invoke-Draw($model, $entry, $native, $frames, $raw, [switch]$Empty) {
    Remove-Item $raw -ErrorAction SilentlyContinue
    $argv = @('--draw-trace', $model, '--trace-frames', $frames, '--draw-trace-instances', 1,
              '--draw-trace-only', 99, '--draw-trace-no-grid', '--draw-trace-seed', 7,
              '--draw-trace-background', $entry.bg, '--draw-trace-camera-pitch', $entry.pitch,
              '--draw-trace-camera-yaw', '0.7', '--draw-trace-camera-distance', $entry.dist,
              '--draw-trace-camera-target-z', $entry.z, '--draw-trace-frames-out', $raw,
              '--draw-trace-allow-late-assets', '--draw-trace-team', '0,66,255')
    if ($native) {
        $argv += @('--draw-trace-game', $(if ($entry.path -match 'stormmod') { 'heroes' } else { 'sc2' }))
        if ($entry.anim) { $argv += @('--draw-trace-anim', $entry.anim) }
    } else {
        $argv += @('--draw-trace-game', 'wc3', '--draw-trace-hd')
        $to = if ($entry.to) { $entry.to } else { $entry.anim }
        if ($to) { $argv += @('--draw-trace-anim', $to) }
    }
    if ($Empty) { $argv += '--draw-trace-no-particles' }
    $out = & $Exe @argv 2>&1 | Out-String
    if (-not (Test-Path $raw)) {
        $out | Set-Content "$raw.log" -Encoding utf8
        return $false
    }
    return $true
}

$results = @()
$worse = 0
foreach ($entry in $entries) {
    $stem = [IO.Path]::GetFileNameWithoutExtension($entry.path)
    $dir = Join-Path $OutDir $stem
    New-Item -ItemType Directory -Force $dir | Out-Null
    $mdx = Join-Path $dir "$stem.mdx"
    $refused = ''
    if (-not ($KeepExports -and (Test-Path $mdx))) {
        Get-ChildItem $dir -File -Recurse | Remove-Item -Force
        $log = & $Exe $entry.path --export-mdx $mdx --export-mdx-profile wc3_reforged `
            --export-mdx-particles popcorn 2>&1 | Out-String
        $log | Set-Content (Join-Path $dir 'export.log') -Encoding utf8
    }
    if (-not (Test-Path $mdx)) {
        Write-Host "FAIL  $($stem): the export failed" -ForegroundColor Red
        $worse++
        continue
    }
    $log = Get-Content (Join-Path $dir 'export.log') -Raw -ErrorAction SilentlyContinue
    if ($log -match '(\d+) StarCraft II particle system\(s\) and ribbon\(s\) became (\d+)[^;]*; (\d+) refused') {
        $refused = $Matches[3]
    }

    $raw = @{}
    $ok = $true
    foreach ($side in @('native', 'export')) {
        $model = if ($side -eq 'native') { $entry.path } else { $mdx }
        $raw[$side] = Join-Path $dir "$side.raw"
        $raw["$side-empty"] = Join-Path $dir "$side-empty.raw"
        $ok = $ok -and (Invoke-Draw $model $entry ($side -eq 'native') $entry.frames $raw[$side])
        $ok = $ok -and (Invoke-Draw $model $entry ($side -eq 'native') 2 $raw["$side-empty"] -Empty)
    }
    if (-not $ok) {
        Write-Host "FAIL  $($stem): a draw failed, see $dir" -ForegroundColor Red
        $worse++
        continue
    }
    $n = [Sc2CornDiff]::Windows($raw['native'])
    $e = [Sc2CornDiff]::Windows($raw['export'])
    $m = [Sc2CornDiff]::Measure($n, [Sc2CornDiff]::Last($raw['native-empty']), $e,
                                [Sc2CornDiff]::Last($raw['export-empty']))
    [Sc2CornDiff]::Strip($n, $e, (Join-Path $OutDir "$stem.png"))
    Get-ChildItem $dir -Filter *.raw | Remove-Item -Force
    $seen = [math]::Max($m[0], 0.001)
    $tint = foreach ($c in 0..2) {
        if ([math]::Abs($m[3 + $c]) -lt 1) { '-' } else { '{0:N2}' -f ($m[6 + $c] / $m[3 + $c]) }
    }
    $row = [pscustomobject]@{
        carrier = $stem
        native = [math]::Round($m[0], 1)
        energy = [math]::Round($m[1] / $seen, 3)
        err = [math]::Round($m[2] / $seen, 3)
        tint = $tint -join ' '
        refused = $refused
        was = ''
        verdict = 'new'
    }
    # Nothing drawn natively is no measurement.
    if ($m[0] -lt 1) { $row.verdict = 'EMPTY' }
    elseif ($saved.ContainsKey($stem)) {
        $row.was = $saved[$stem].err
        $before = [double]::Parse($saved[$stem].err, [Globalization.CultureInfo]::InvariantCulture)
        $row.verdict = if ($row.err -gt $before + $Tolerance) { 'WORSE' }
                       elseif ($row.err -lt $before - $Tolerance) { 'better' } else { 'same' }
    }
    if ($row.verdict -in @('WORSE', 'EMPTY')) { $worse++ }
    $results += $row
    Write-Host ('{0,-6} {1}: energy {2:N2}, err {3:N2} (was {4}), tint {5}' -f $row.verdict, $stem, $row.energy,
                $row.err, $row.was, $row.tint)
}

Write-Host ''
$results | Format-Table -AutoSize | Out-String -Width 250 | Write-Host
Write-Host "Strips: $OutDir"
if ($Save) {
    foreach ($row in $results) { $saved[$row.carrier] = $row }
    $lines = @('carrier,native,energy,err,refused')
    $culture = [Globalization.CultureInfo]::InvariantCulture
    foreach ($name in ($saved.Keys | Sort-Object)) {
        $r = $saved[$name]
        $lines += [string]::Format($culture, '{0},{1},{2},{3},{4}', $name, $r.native, $r.energy, $r.err, $r.refused)
    }
    [IO.File]::WriteAllText($Baseline, ($lines -join "`n") + "`n")
    Write-Host "Saved: $Baseline"
}
if ($results.Count -eq 0) { Write-Host 'Nothing was measured' -ForegroundColor Red; exit 1 }
if ($worse -gt 0) { Write-Host "$worse carrier(s) got worse or could not be measured" -ForegroundColor Red; exit 1 }
exit 0
