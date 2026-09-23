# G2 of M2_CORN_EMITTER_PLAN.md: World of Warcraft particles exported as
# PopcornFX effects (CORN), drawn against the native `.m2` and against the PRE2
# export, particles only, SD and HD, at 512x512.
#
#   .\scripts\m2-corn-diff.ps1 -Exe <build>\standalone\WhiteoutFlakes.exe
#
# For each carrier in the corpus file the viewer exports the model twice
# (`--export-mdx-particles popcorn` and `pre2`), then draws the native model and
# both exports with every geoset hidden (`--draw-trace-only 99`), one instance,
# from the draw-trace camera.
#
# A particle cloud is random, so one frame against another measures the draws,
# not the emitter. Each sample is the mean of its last -Mean frames
# (`--draw-trace-golden-mean`), and each variant is drawn -Samples times, each
# later by -Step frames and with its own actor seed. (The CORN runtime seeds its
# instances itself and ignores the actor seed; the frames are what decorrelate
# its samples.) The means are compared after a blur of a few pixels, since
# where each particle happened to land is noise and where the cloud is, how
# wide and how bright, is not.
#
# Per carrier and mode it prints:
#   * mean |diff| of the CORN and PRE2 means against the native mean;
#   * the noise floor of the CORN comparison: each variant's half-split
#     |diff| (two means of half its samples), combined as sqrt(a^2 + b^2) / 2,
#     which is what two full means of one emitter differ by. CORN's is the
#     larger half: its samples differ only by their frames;
#   * the light each mean adds over its own frame, in millions.
# Every comparison is of what the particles add over the variant's own frame
# drawn without them (`--draw-trace-no-particles`): Reforged's HD frame is not
# WoW's, and measured whole, the frame is what an HD comparison would see.
# PASS is CORN closer to native than PRE2; NOISE is CORN within 1.5 of its
# floor of native while PRE2 is within 1.5 of its own, where neither can be told from native at this
# sampling; anything else FAILs. `corn=` in the draw line is the vacuity anchor:
# 0 means no effect drew. The draw trace counts no CORN particles, so the count
# is the draws'.
#
# Montages (native | CORN | PRE2, the means) land beside the samples, in
# -OutDir\<carrier>\<mode>_montage.png, to be looked at: the verdict is the
# number, the gate is every remaining difference named.
#
# A carrier line may end in `|seq=` (the sequence that fires it, a name the
# `.m2` and the export share), `|dist=` (the camera distance), `|frames=`,
# `|step=` and `|mean=` (the sampling: a one-shot burst is sampled inside it).

[CmdletBinding()]
param(
    # Defaults below, from the script's folder: Windows PowerShell leaves
    # $PSScriptRoot empty in a param default under -File.
    [string]$Exe = '',
    # cornsyrup.exe; empty lets the viewer find it (Settings, then PATH).
    [string]$CornSyrup = '',
    [string]$CorpusRoot = 'C:/Projects/WhiteoutLib/Corpus/WoW',
    [string]$CorpusFile = '',
    [string]$OutDir = '',
    [int]$Samples = 6,
    # The first sample's frame count, the frames between samples, and the
    # frames each sample averages (ending on its last).
    [int]$Frames = 240,
    [int]$Step = 37,
    [int]$Mean = 120,
    [int]$CameraDistance = 350,
    [switch]$SdOnly,
    # Measure the samples an earlier run left in -OutDir, drawing nothing.
    [switch]$Rescore
)

$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build/standalone/RelWithDebInfo/WhiteoutFlakes.exe' }
if (-not $CorpusFile) { $CorpusFile = Join-Path $root 'tools/particle_diff/corpus_m2_corn.txt' }
if (-not $OutDir) { $OutDir = Join-Path $root 'build/m2-corn-diff' }
if (-not (Test-Path $Exe)) {
    Write-Error "Viewer not built: $Exe"
    exit 2
}
if (-not (Test-Path $CorpusFile)) {
    Write-Error "No carrier list: $CorpusFile"
    exit 2
}
if ($Samples -lt 2) {
    Write-Error '-Samples must be at least 2: the noise floor splits them in halves.'
    exit 2
}
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;

public static class CornDiff {
    static int Side(long bytes) { return (int)Math.Round(Math.Sqrt(bytes / 4)); }

    // The mean RGB of RGBA8 readbacks, 0..255.
    public static float[] Mean(string[] paths) {
        float[] sum = null;
        foreach (string p in paths) {
            byte[] b = File.ReadAllBytes(p);
            int n = Side(b.Length);
            if (sum == null) sum = new float[n * n * 3];
            for (int i = 0, o = 0; o < sum.Length; i += 4, o += 3) {
                sum[o] += b[i]; sum[o + 1] += b[i + 1]; sum[o + 2] += b[i + 2];
            }
        }
        for (int o = 0; o < sum.Length; ++o) sum[o] /= paths.Length;
        return sum;
    }

    // A box blur of radius r, twice: close to a Gaussian of r * 0.8.
    public static float[] Blur(float[] img, int r) {
        int n = (int)Math.Round(Math.Sqrt(img.Length / 3));
        float[] a = (float[])img.Clone();
        float[] b = new float[img.Length];
        for (int pass = 0; pass < 4; ++pass) {
            bool horizontal = (pass % 2) == 0;
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                    for (int c = 0; c < 3; ++c) {
                        float s = 0; int k = 0;
                        for (int d = -r; d <= r; ++d) {
                            int xx = horizontal ? x + d : x, yy = horizontal ? y : y + d;
                            if (xx < 0 || yy < 0 || xx >= n || yy >= n) continue;
                            s += a[(yy * n + xx) * 3 + c]; ++k;
                        }
                        b[(y * n + x) * 3 + c] = s / k;
                    }
            float[] t = a; a = b; b = t;
        }
        return a;
    }

    // One readback, RGB 0..255.
    public static float[] Load(string path) {
        return Mean(new string[] { path });
    }

    public static float[] Sub(float[] a, float[] b) {
        float[] o = new float[a.Length];
        for (int k = 0; k < a.Length; ++k) o[k] = a[k] - b[k];
        return o;
    }

    public static double MeanAbsDiff(float[] a, float[] b) {
        double s = 0;
        for (int o = 0; o < a.Length; ++o) s += Math.Abs(a[o] - b[o]);
        return s / a.Length;
    }

    // What an image adds over the background, in millions.
    public static double Light(float[] img, float[] bg) {
        double s = 0;
        for (int o = 0; o < img.Length; ++o) s += Math.Max(0.0f, img[o] - bg[o]);
        return s / 1e6;
    }

    public static void Montage(float[][] imgs, string path) {
        int n = (int)Math.Round(Math.Sqrt(imgs[0].Length / 3));
        using (Bitmap bmp = new Bitmap(n * imgs.Length, n, PixelFormat.Format24bppRgb)) {
            for (int k = 0; k < imgs.Length; ++k)
                for (int y = 0; y < n; ++y)
                    for (int x = 0; x < n; ++x) {
                        int o = (y * n + x) * 3;
                        bmp.SetPixel(k * n + x, y, Color.FromArgb(
                            (int)Math.Round(imgs[k][o]), (int)Math.Round(imgs[k][o + 1]),
                            (int)Math.Round(imgs[k][o + 2])));
                    }
            bmp.Save(path, ImageFormat.Png);
        }
    }
}
'@

# The blur radius, in pixels of the 512 frame.
$blur = 4

$entries = Get-Content $CorpusFile |
    ForEach-Object { ($_ -split '#')[0].Trim() } |
    Where-Object { $_ -ne '' } |
    ForEach-Object {
        $parts = $_ -split '\|'
        $e = [ordered]@{ Path = $parts[0].Trim(); Seq = ''; Dist = $CameraDistance; Frames = $Frames
                         Step = $Step; Mean = $Mean }
        for ($t = 1; $t -lt $parts.Count; $t++) {
            if ($parts[$t].Trim() -notmatch '^(?<k>[a-z]+)=(?<v>.+)$') {
                Write-Error "Malformed |token '$($parts[$t])' in: $_"
                exit 2
            }
            switch ($Matches.k) {
                'seq'    { $e.Seq = $Matches.v.Trim() }
                'dist'   { $e.Dist = [int]$Matches.v }
                'frames' { $e.Frames = [int]$Matches.v }
                'step'   { $e.Step = [int]$Matches.v }
                'mean'   { $e.Mean = [int]$Matches.v }
                default  { Write-Error "Unknown token '$($Matches.k)' in: $_"; exit 2 }
            }
        }
        [pscustomobject]$e
    }

$modes = if ($SdOnly) { @('sd') } else { @('sd', 'hd') }
$results = @()
$failed = 0

foreach ($entry in $entries) {
    $rel = $entry.Path
    $model = Join-Path $CorpusRoot $rel
    if (-not (Test-Path $model)) {
        Write-Host "SKIP (missing): $rel" -ForegroundColor DarkYellow
        continue
    }
    $key = ($rel -replace '[\\/ ]', '_') -replace '\.m2$', ''
    $stem = [IO.Path]::GetFileNameWithoutExtension($rel)
    $dir = Join-Path $OutDir $key
    New-Item -ItemType Directory -Force $dir | Out-Null

    # The two exports, each in a folder of its own: an export writes its
    # textures and effects beside the model.
    $exports = @{}
    foreach ($kind in @('popcorn', 'pre2')) {
        $mdx = Join-Path (Join-Path $dir $kind) "$stem.mdx"
        if ($Rescore) {
            $exports[$kind] = $mdx
            continue
        }
        $argv = @($model, '--export-mdx', $mdx, '--export-mdx-particles', $kind)
        if ($CornSyrup) { $argv += @('--cornsyrup', $CornSyrup) }
        $log = & $Exe @argv 2>&1 | Out-String
        if (-not (Test-Path $mdx)) {
            Write-Host "SKIP (the $kind export failed): $rel" -ForegroundColor DarkYellow
            continue
        }
        if ($kind -eq 'popcorn') {
            $became = [regex]::Match($log, '(\d+) World of Warcraft particle emitter\(s\) became (\d+) PopcornFX effect\(s\); (\d+) stay PRE2')
            if ($became.Success) {
                Write-Host ("{0}: {1} emitter(s) -> {2} effect(s), {3} PRE2" -f $rel, $became.Groups[1].Value,
                            $became.Groups[2].Value, $became.Groups[3].Value)
            } else {
                Write-Host "$($rel): no PopcornFX effect was built" -ForegroundColor Red
                $log -split "`n" | Where-Object { $_ -match 'cornsyrup|PopcornFX' } |
                    ForEach-Object { Write-Host "      $_" -ForegroundColor Red }
            }
        }
        $exports[$kind] = $mdx
    }
    if ($exports.Count -ne 2) { continue }

    $variants = [ordered]@{ native = $model; corn = $exports['popcorn']; pre2 = $exports['pre2'] }
    foreach ($mode in $modes) {
        $raws = @{}
        $draws = @{}
        $bgs = @{}
        foreach ($v in $variants.Keys) {
            $raws[$v] = @()
            # The variant's own frame with no particles drawn: what its
            # particles are measured over. Reforged's HD frame is not WoW's,
            # and without this the frame is what an HD comparison measures.
            # (Not an early frame: WoW's emitters are alive before the first.)
            $bgs[$v] = Join-Path $dir ("{0}_{1}_bg.raw" -f $mode, $v)
            if (-not $Rescore) {
                Remove-Item $bgs[$v] -ErrorAction SilentlyContinue
                $argv = @('--draw-trace', $variants[$v], '--trace-frames', 2,
                          '--draw-trace-instances', 1, '--draw-trace-only', 99, '--draw-trace-no-particles',
                          '--draw-trace-camera-distance', $entry.Dist,
                          '--draw-trace-golden', $bgs[$v], '--draw-trace-record', (Join-Path $dir 'trace.txt'))
                if ($entry.Seq) { $argv += @('--draw-trace-anim', $entry.Seq) }
                if ($mode -eq 'hd') { $argv += '--draw-trace-hd' }
                & $Exe @argv 2>&1 | Out-Null
            }
            for ($k = 0; $k -lt $Samples; ++$k) {
                $raw = Join-Path $dir ("{0}_{1}_{2:D2}.raw" -f $mode, $v, $k)
                if ($Rescore) {
                    if (Test-Path $raw) { $raws[$v] += $raw }
                    continue
                }
                Remove-Item $raw -ErrorAction SilentlyContinue
                $argv = @('--draw-trace', $variants[$v], '--trace-frames', ($entry.Frames + $k * $entry.Step),
                          '--draw-trace-instances', 1, '--draw-trace-only', 99,
                          '--draw-trace-camera-distance', $entry.Dist,
                          '--draw-trace-perturb', (1000 + $k),
                          '--draw-trace-golden', $raw, '--draw-trace-golden-mean', $entry.Mean,
                          '--draw-trace-record', (Join-Path $dir 'trace.txt'))
                if ($entry.Seq) { $argv += @('--draw-trace-anim', $entry.Seq) }
                if ($mode -eq 'hd') { $argv += '--draw-trace-hd' }
                $out = & $Exe @argv 2>&1 | Select-String -Pattern 'kinds '
                if (Test-Path $raw) { $raws[$v] += $raw }
                if ($out) { $draws[$v] = ($out[-1].ToString() -replace '^.*kinds ', '') }
            }
        }
        if ($raws['native'].Count -lt 2 -or $raws['corn'].Count -eq 0 -or $raws['pre2'].Count -eq 0 -or
            -not (Test-Path $bgs['native']) -or -not (Test-Path $bgs['corn']) -or -not (Test-Path $bgs['pre2'])) {
            Write-Host "SKIP ($mode draw failed): $rel" -ForegroundColor DarkYellow
            continue
        }
        # Compared by what the particles add over each variant's own frame.
        $means = @{}
        $bgImg = @{}
        $soft = @{}
        foreach ($v in $variants.Keys) {
            $means[$v] = [CornDiff]::Mean([string[]]$raws[$v])
            $bgImg[$v] = [CornDiff]::Load($bgs[$v])
            $soft[$v] = [CornDiff]::Blur([CornDiff]::Sub($means[$v], $bgImg[$v]), $blur)
        }
        # Each variant's half-split |diff|: what two means of half its samples
        # differ by. Two full means of one emitter differ by about
        # sqrt(a^2 + b^2) / 2 of their two.
        $split = @{}
        foreach ($v in $variants.Keys) {
            $h = [int]($raws[$v].Count / 2)
            if ($h -lt 1) { $split[$v] = 0.0; continue }
            $a = [CornDiff]::Blur([CornDiff]::Mean([string[]]$raws[$v][0..($h - 1)]), $blur)
            $b = [CornDiff]::Blur([CornDiff]::Mean([string[]]$raws[$v][$h..(2 * $h - 1)]), $blur)
            $split[$v] = [CornDiff]::MeanAbsDiff($a, $b)
        }
        $floorCorn = [math]::Sqrt($split['native'] * $split['native'] + $split['corn'] * $split['corn']) / 2
        $floorPre2 = [math]::Sqrt($split['native'] * $split['native'] + $split['pre2'] * $split['pre2']) / 2
        $floor = $floorCorn
        $dCorn = [CornDiff]::MeanAbsDiff($soft['corn'], $soft['native'])
        $dPre2 = [CornDiff]::MeanAbsDiff($soft['pre2'], $soft['native'])
        [CornDiff]::Montage([float[][]]@($means['native'], $means['corn'], $means['pre2']),
                            (Join-Path $dir "$($mode)_montage.png"))
        $verdict = if ($dCorn -lt $dPre2) { 'PASS' }
                   elseif ($dCorn -le 1.5 * $floorCorn -and $dPre2 -le 1.5 * $floorPre2) { 'NOISE' }
                   else { 'FAIL' }
        if ($verdict -eq 'FAIL') { $failed++ }
        $results += [pscustomobject]@{
            carrier = $rel; mode = $mode
            'corn |d|' = [math]::Round($dCorn, 3); 'pre2 |d|' = [math]::Round($dPre2, 3)
            floor = [math]::Round($floor, 3)
            'light native' = [math]::Round([CornDiff]::Light($means['native'], $bgImg['native']), 3)
            'light corn' = [math]::Round([CornDiff]::Light($means['corn'], $bgImg['corn']), 3)
            'light pre2' = [math]::Round([CornDiff]::Light($means['pre2'], $bgImg['pre2']), 3)
            'corn draws' = $draws['corn']
            verdict = $verdict
        }
        $colour = @{ PASS = 'Green'; NOISE = 'DarkYellow'; FAIL = 'Red' }[$verdict]
        Write-Host ("{0,-5} {1} {2}: corn {3:N3}, pre2 {4:N3}, floor {5:N3}" -f $verdict, $mode, $rel,
                    $dCorn, $dPre2, $floor) -ForegroundColor $colour
    }
}

Write-Host ''
$results | Format-Table -AutoSize | Out-String -Width 250 | Write-Host
Write-Host "Samples and montages: $OutDir"
# Nothing measured is not a pass.
if ($results.Count -eq 0) {
    Write-Host 'No carrier was measured' -ForegroundColor Red
    exit 1
}
if ($failed -gt 0) {
    Write-Host "$failed carrier/mode pair(s) where CORN is further from native than PRE2, past the noise" -ForegroundColor Red
    exit 1
}
exit 0
