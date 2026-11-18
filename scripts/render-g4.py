#!/usr/bin/env python3
"""G4 (WC3_CORN_TO_SC2_PLAN.md P0.8): one effect's picture against another's.

A side is a model the viewer draws headless (`--draw-trace`), its effects
alone (every geoset hidden), over black and over mid grey, from three cameras,
once per seed. Its frames come back at 1/8 size and sRGB-encoded
(`--draw-trace-frames-out`; an HD readback is linear and is encoded there).
Per camera and background the two sides are compared on

  - the mean image over seeds, frame by frame,
  - the standard deviation over seeds, frame by frame,
  - the energy over time (the mean image's departure from the background),

each judged by tau (Rule A, 10%) of side A's peak: an image's error is
|A - B| weighted by where either side shows (its departure from the
background), and it passes at tau times A's peak; the energy passes when no
frame strays from A's by more than tau of A's highest.

  render-g4.py compare --a SPEC --b SPEC [--seeds 24] [--frames 180] [--steady N]
  render-g4.py selftest

A SPEC is a model and its options, `|`-separated:
  units/x/x.mdx|game=wc3|hd|anim=Stand|dist=350|z=50|yaw=0.7|seed=1000
`seed` offsets the seeds (the self-test draws side B from other seeds);
`fly=900` flies the model along x at 900 units a second, the cameras with it
(a missile lays its trail only in flight);
`team=r,g,b` sets the instances' team colour (0, 66, 255 is blue in both
games, StarCraft II's emissive team colour equal to its diffuse);
`geosets=all` keeps every geoset and `geosets=3,4` those ids (the default,
`none`, hides them all): an export's baked quads are geometry, and a host
with no body of its own draws nothing else.
Exit 0 when every camera and background passes, 1 when one fails, 3 when a
metric's noise floor (A against itself under other seeds) is above its limit:
not measured.
"""

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_EXE = os.path.join(ROOT, 'build-tests', 'standalone', 'RelWithDebInfo', 'WhiteoutFlakes.exe')
SIZE = 64  # the harness's 512 readback at 1/8
# name: (pitch, yaw offset) in radians. RTS is the game's 56-degree view.
CAMERAS = {'rts': (0.977, 0.0), 'side': (0.0, 0.0), 'top': (1.5, 0.0)}
BACKGROUNDS = {'black': (0, 0, 0), 'grey': (128, 128, 128)}


def parse_spec(text):
    parts = text.split('|')
    spec = {'model': parts[0], 'game': 'wc3', 'hd': False, 'anim': None, 'dist': 350, 'z': 50.0,
            'yaw': 0.7, 'seed': 0, 'content': None, 'team': None, 'fly': 0.0, 'geosets': 'none'}
    for p in parts[1:]:
        if p == 'hd':
            spec['hd'] = True
        elif '=' in p:
            k, v = p.split('=', 1)
            if k in ('dist', 'seed'):
                spec[k] = int(v)
            elif k in ('z', 'yaw', 'fly'):
                spec[k] = float(v)
            else:
                spec[k] = v
        else:
            raise SystemExit('render-g4: not an option: %r' % p)
    return spec


def model_path(spec):
    """A Warcraft III storage path as the tier asks: `--draw-trace-hd` shades HD
    but a bare path loads the classic file, which has no CORN nodes."""
    model = spec['model']
    if spec['hd'] and spec['game'] == 'wc3' and ':' not in model and not os.path.exists(model):
        return 'war3.w3mod:_hd.w3mod:' + model.replace('/', '\\')
    return model


def render(exe, spec, camera, background, seed, frames, out):
    pitch, yaw = CAMERAS[camera]
    argv = [exe, '--draw-trace', model_path(spec), '--trace-frames', str(frames), '--draw-trace-instances', '1',
            '--draw-trace-no-grid', '--draw-trace-seed', str(seed + spec['seed']),
            '--draw-trace-background', '%d,%d,%d' % BACKGROUNDS[background],
            '--draw-trace-camera-pitch', str(pitch), '--draw-trace-camera-yaw', str(spec['yaw'] + yaw),
            '--draw-trace-camera-distance', str(spec['dist']), '--draw-trace-camera-target-z', str(spec['z']),
            '--draw-trace-frames-out', out]
    if spec['game']:
        argv += ['--draw-trace-game', spec['game']]
    if spec['hd']:
        argv.append('--draw-trace-hd')
    if spec['anim']:
        argv += ['--draw-trace-anim', spec['anim']]
    if spec['content']:
        argv += ['--content-root', spec['content']]
    if spec['team']:
        argv += ['--draw-trace-team', spec['team']]
    if spec['fly']:
        argv += ['--draw-trace-fly', str(spec['fly'])]
    if spec['geosets'] != 'all':
        argv += ['--draw-trace-only', '99999' if spec['geosets'] == 'none' else spec['geosets']]
    run = subprocess.run(argv, capture_output=True, text=True, errors='replace')
    if run.returncode != 0 or not os.path.exists(out):
        raise RuntimeError('render failed (%d): %s\n%s' % (run.returncode, ' '.join(argv), run.stdout[-2000:] +
                                                           run.stderr[-2000:]))
    data = np.fromfile(out, dtype=np.uint8)
    os.remove(out)
    n = data.size // (SIZE * SIZE * 4)
    if n != frames:
        raise RuntimeError('%s: %d frames, not %d' % (spec['model'], n, frames))
    return data.reshape(frames, SIZE, SIZE, 4)[..., :3].astype(np.float32) / 255.0


def render_side(exe, spec, seeds, frames, work, jobs):
    """{(camera, background): array [seed, frame, y, x, rgb]}"""
    tasks = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for cam in CAMERAS:
            for bg in BACKGROUNDS:
                for s in seeds:
                    out = os.path.join(work, '%s_%s_%s_%d.raw' % (re.sub(r'\W', '_', spec['model'])[-40:], cam, bg,
                                                                   s + spec['seed']))
                    tasks[(cam, bg, s)] = pool.submit(render, exe, spec, cam, bg, s, frames, out)
        result = {}
        for cam in CAMERAS:
            for bg in BACKGROUNDS:
                result[(cam, bg)] = np.stack([tasks[(cam, bg, s)].result() for s in seeds])
    return result


def metrics(a, b, ground):
    """Each metric's error of B against A over @p ground, and A's peak.

    The mean image is judged frame by frame. The deviation is pooled over the
    clip and over 4 x 4 pixels (the variance over seeds, averaged over frames
    and blocks, then its root): eight seeds alone leave a pixel's deviation
    too rough to judge at 10%, and an effect's spread is smooth in space."""
    bg = ground
    ma, mb = a.mean(axis=0), b.mean(axis=0)

    def deviation(x):
        v = x.var(axis=0).mean(axis=0)
        h, w, c = v.shape
        return np.sqrt(v.reshape(h // 4, 4, w // 4, 4, c).mean(axis=(1, 3)))

    da, db = deviation(a), deviation(b)

    def image(x, y, ground):
        shown = np.maximum(np.abs(x - ground), np.abs(y - ground))
        weight = float(shown.sum())
        err = float((shown * np.abs(x - y)).sum() / weight) if weight > 0 else 0.0
        return err, float(np.abs(x - ground).max())

    out = {}
    out['mean'] = image(ma, mb, bg)
    out['deviation'] = image(da, db, 0.0)
    ea = np.abs(ma - bg).sum(axis=(1, 2, 3))
    eb = np.abs(mb - bg).sum(axis=(1, 2, 3))
    out['energy'] = (float(np.abs(ea - eb).max()), float(ea.max()))
    return out


def ground_of(x):
    """A side's ground: the cleared colour as that renderer shows it (StarCraft
    II tone-maps it as it does everything: grey 128 shows as 142), read off
    the border of every frame and seed, where the framed effect never
    reaches. Not the first frame: a record that keeps its particle alive
    draws from the first frame on."""
    border = np.concatenate([x[:, :, 0, :, :].reshape(-1, 3), x[:, :, -1, :, :].reshape(-1, 3),
                             x[:, :, :, 0, :].reshape(-1, 3), x[:, :, :, -1, :].reshape(-1, 3)])
    return np.broadcast_to(np.median(border, axis=0), x.shape[2:]).copy()


def gain_of(a, b):
    """The one gain on B's light over its ground that brings it nearest A's
    over A's (least squares over every pixel of the mean clip): the transfer
    between the two pictures, reported apart (D§10.6, Q20). A tone map or an
    overlap the two renderers sum differently shows here, not as a miss."""
    da = a.mean(axis=0) - ground_of(a)
    db = b.mean(axis=0) - ground_of(b)
    den = float((db * db).sum())
    return float((da * db).sum() / den) if den > 0 else 1.0


def judge(a, floor, b, background, tau, steady=0):
    """Rule A on each metric, beside the noise floor (A against a second run of
    the source under other seeds): a metric whose floor is above its limit is
    not measured, whatever its error. B is judged after its gain (`gain_of`),
    which is reported and flagged when it is more than tau from 1.

    With @p steady, an effect that loops for as long as it lives, whose phase
    neither side fixes (the game starts it when the unit appears): the frames
    past the first @p steady count as more seeds, so the mean image is over
    time too and the deviation is the variation over time and seeds."""
    # The animation check, on the clip as played: one seed's first-quarter
    # frame against its last.
    q = a.shape[1] // 4
    moving = bool(np.abs(a[0, q] - a[0, -1]).max() > 1.5 / 255.0)
    if steady:
        a, floor, b = (x[:, steady:].reshape(-1, 1, *x.shape[2:]) for x in (a, floor, b))
    # B's light, at its gain, over A's ground.
    ground = ground_of(a)
    gain = gain_of(a, b)
    floor_gain = gain_of(a, floor)
    measured = metrics(a, ground + gain * (b - ground_of(b)), ground)
    noise = metrics(a, ground + floor_gain * (floor - ground_of(floor)), ground)
    out = {'gain': gain, 'gain_floor': floor_gain, 'gain_off': abs(gain - 1.0) > tau}
    for k, (err, peak) in measured.items():
        limit = tau * peak
        status = 'not measured' if noise[k][0] > limit else ('pass' if err <= limit else 'fail')
        out[k] = {'error': err, 'floor': noise[k][0], 'limit': limit, 'status': status}
    # A run whose picture never changes measured a frozen scene.
    out['moving'] = moving
    out['drawn'] = measured['energy'][1] > 0
    statuses = [out[k]['status'] for k in measured]
    out['metrics'] = list(measured)
    if not out['drawn'] or not out['moving']:
        out['verdict'] = 'not measured'
    elif 'fail' in statuses:
        out['verdict'] = 'fail'
    elif 'not measured' in statuses:
        out['verdict'] = 'not measured'
    else:
        out['verdict'] = 'pass'
    return out


def sheet(a, b, path):
    """The frame of A's most energy: A's mean, B's, and |A - B| x 4."""
    try:
        from PIL import Image
    except ImportError:
        return
    ma, mb = a.mean(axis=0), b.mean(axis=0)
    t = int(np.abs(ma - ma[0:1]).sum(axis=(1, 2, 3)).argmax())
    row = np.concatenate([ma[t], mb[t], np.clip(np.abs(ma[t] - mb[t]) * 4, 0, 1)], axis=1)
    Image.fromarray((row * 255).astype(np.uint8)).resize((row.shape[1] * 4, row.shape[0] * 4), 0).save(path)


VERDICTS = ['pass', 'not measured', 'fail']


def compare(exe, spec_a, spec_b, seeds, frames, tau, out_dir, jobs, quiet=False, steady=0):
    """The verdict over every camera and background: the worst of theirs."""
    work = tempfile.mkdtemp(prefix='g4_')
    try:
        a = render_side(exe, spec_a, seeds, frames, work, jobs)
        floor = render_side(exe, dict(spec_a, seed=spec_a['seed'] + 5000), seeds, frames, work, jobs)
        b = render_side(exe, spec_b, seeds, frames, work, jobs)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    report = {}
    verdict = 'pass'
    for key in a:
        cam, bg = key
        r = judge(a[key], floor[key], b[key], BACKGROUNDS[bg], tau, steady)
        report['%s/%s' % key] = r
        verdict = max(verdict, r['verdict'], key=VERDICTS.index)
        if not quiet:
            print('[g4] %-5s %-5s %-12s' % (cam, bg, r['verdict'].upper()) + ''.join(
                '  %s %.4f (floor %.4f) / %.4f' % (k, r[k]['error'], r[k]['floor'], r[k]['limit'])
                for k in ('mean', 'deviation', 'energy')) + '  gain %.3f (floor %.3f)%s' % (
                    r['gain'], r['gain_floor'], ' [transfer off by more than tau]' if r['gain_off'] else '') +
                ('' if r['drawn'] else '  [side A drew nothing]') +
                ('' if r['moving'] else '  [side A never changes]'))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
            sheet(a[key], b[key], os.path.join(out_dir, '%s_%s.png' % key))
    if out_dir:
        with open(os.path.join(out_dir, 'g4.json'), 'w') as f:
            json.dump(report, f, indent=1)
    return verdict, report


# ---- Self-tests (P0.8's validation) -------------------------------------------

# A HD carrier against itself under other seeds must pass.
SELF_SAME = ['doodads/lordaeronsummer/props/smokesmudge/smokesmudge.mdx|hd|dist=600|z=120',
             'doodads/cinematic/firetrapup/firetrapup.mdx|hd|dist=500|z=100']
# A model against a copy with one particle layer muted must fail.
MUTE_MODEL = 'units/human/phoenix/phoenix.mdx'


def mute_one_emitter(exe, model, work):
    """The model as MDL, and a copy whose first ParticleEmitter2 emits nothing."""
    base = os.path.join(work, 'mute_base.mdl')
    run = subprocess.run([exe, model, '--save-mdx', base], capture_output=True, text=True, errors='replace')
    if run.returncode != 0 or not os.path.exists(base):
        raise RuntimeError('save-mdx failed: %s' % (run.stdout[-1500:] + run.stderr[-1500:]))
    text = open(base, encoding='utf-8', errors='replace').read()
    m = re.search(r'\nParticleEmitter2 "([^"]*)" \{', text)
    if not m:
        raise RuntimeError('%s has no ParticleEmitter2' % model)
    start = m.end()
    depth, i = 1, start
    while depth and i < len(text):
        depth += {'{': 1, '}': -1}.get(text[i], 0)
        i += 1
    block = text[start:i]
    # A keyed rate is a block; a static one a line. Either way: 0.
    muted = re.sub(r'\n(\t+)EmissionRate \{.*?\n\1\}', r'\n\1static EmissionRate 0,', block, count=1, flags=re.S)
    muted = re.sub(r'static EmissionRate [-0-9.e]+,', 'static EmissionRate 0,', muted, count=1)
    if muted == block:
        raise RuntimeError('no EmissionRate in %s' % m.group(1))
    copy = os.path.join(work, 'mute_copy.mdl')
    open(copy, 'w', encoding='utf-8').write(text[:start] + muted + text[i:])
    return base, copy, m.group(1)


def selftest(exe, seeds, frames, tau, out_dir, jobs):
    ok = True
    for spec in SELF_SAME:
        a = parse_spec(spec)
        b = dict(a, seed=1000)
        verdict, _ = compare(exe, a, b, seeds, frames, tau, out_dir and os.path.join(out_dir, 'same'), jobs, True)
        print('[g4-self] %s against itself, other seeds: %s (must pass)' % (a['model'], verdict.upper()))
        ok = ok and verdict == 'pass'
    work = tempfile.mkdtemp(prefix='g4_mute_')
    try:
        base, copy, name = mute_one_emitter(exe, MUTE_MODEL, work)
        a = parse_spec(base + '|dist=500|z=80')
        b = parse_spec(copy + '|dist=500|z=80')
        verdict, _ = compare(exe, a, b, seeds, frames, tau, out_dir and os.path.join(out_dir, 'mute'), jobs, True)
        print('[g4-self] %s against a copy with %s muted: %s (must fail)' % (MUTE_MODEL, name, verdict.upper()))
        ok = ok and verdict == 'fail'
        # The animation check: two clips of one model must differ.
        a = parse_spec(base + '|dist=500|z=80|anim=Stand')
        b = parse_spec(base + '|dist=500|z=80|anim=Death')
        verdict, _ = compare(exe, a, b, seeds, frames, tau, out_dir and os.path.join(out_dir, 'clips'), jobs, True)
        print('[g4-self] %s Stand against Death: %s (must fail)' % (MUTE_MODEL, verdict.upper()))
        ok = ok and verdict == 'fail'
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print('[g4-self] %s' % ('ALL AS EXPECTED' if ok else 'SELF-TEST FAILED'))
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('command', choices=['compare', 'selftest'])
    ap.add_argument('--a')
    ap.add_argument('--b')
    ap.add_argument('--seeds', type=int, default=24)
    ap.add_argument('--frames', type=int, default=180, help='at 60 a second')
    ap.add_argument('--tau', type=float, default=0.1)
    ap.add_argument('--steady', type=int, default=0,
                    help='a looping effect: judge the frames past this many with their phase folded out')
    ap.add_argument('--out', default='')
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--exe', default=DEFAULT_EXE)
    ap.add_argument('--cameras', default='', help='a comma list of %s; all when empty' % ', '.join(CAMERAS))
    ap.add_argument('--backgrounds', default='', help='a comma list of %s; all when empty' % ', '.join(BACKGROUNDS))
    args = ap.parse_args()
    # A narrowed run is a look, not a verdict on the whole: the gate takes all.
    for keep, table in ((args.cameras, CAMERAS), (args.backgrounds, BACKGROUNDS)):
        if keep:
            names = keep.split(',')
            for name in names:
                if name not in table:
                    ap.error('not one of %s: %r' % (', '.join(table), name))
            for name in list(table):
                if name not in names:
                    del table[name]
    seeds = list(range(1, args.seeds + 1))
    if args.command == 'selftest':
        return 0 if selftest(args.exe, seeds, args.frames, args.tau, args.out, args.jobs) else 1
    if not args.a or not args.b:
        ap.error('compare needs --a and --b')
    verdict, _ = compare(args.exe, parse_spec(args.a), parse_spec(args.b), seeds, args.frames, args.tau, args.out,
                         args.jobs, steady=args.steady)
    print('[g4] %s' % verdict.upper())
    return {'pass': 0, 'fail': 1, 'not measured': 3}[verdict]


if __name__ == '__main__':
    sys.exit(main())
