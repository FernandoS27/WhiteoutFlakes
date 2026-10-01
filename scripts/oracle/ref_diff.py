"""The referee (FBX_OBJ_DESIGN §11, gates 2-3): compares two evaluations of one
model — an oracle's (3ds Max or Blender) and ours — record for record.

    python ref_diff.py <oracle dump> <our dump> [--frames 0,15]

Both dumps use max_dump.ms's records (`pose|frame|name|12 floats`,
`vert|frame|name|x|y|z`; a Blender JSON report is read too). The two tools
evaluate in their own spaces and units, so the oracle's node positions are
first mapped onto ours by the best similarity transform (rotation, uniform
scale, translation) fitted over every node at every frame; what is left is
disagreement about the motion itself. Nodes that cannot pin a rotation down
(fewer than three, or all on a line) hand the fit to the vertices: the axis
permutation whose bounding boxes line up best. Vertices compare as sets of
distinct positions after the same map: the tools number them differently, and
WEM splits non-manifold vertices and drops unused control points.
"""
import itertools
import json
import sys

import numpy as np


def read_dump(path):
    nodes, verts = {}, {}
    if path.endswith('.json'):
        report = json.load(open(path, encoding='utf-8'))
        for sample in report.get('samples', []):
            f = float(sample['frame'])
            for name, m in sample['nodes'].items():
                nodes[(f, name)] = np.array([m[0][3], m[1][3], m[2][3]])
            for name, vs in sample['vertices'].items():
                verts.setdefault(f, []).extend(vs)
        return nodes, {f: np.array(v) for f, v in verts.items()}
    shared = set()
    for line in open(path, encoding='utf-8', errors='replace'):
        parts = line.rstrip('\n').split('|')
        if parts[0] == 'pose' and len(parts) >= 15:
            f = float(parts[1])
            values = [float(x) for x in parts[3:15]]
            if (f, parts[2]) in nodes:
                shared.add(parts[2])
            nodes[(f, parts[2])] = np.array(values[9:12])
        elif parts[0] == 'vert' and len(parts) >= 6:
            verts.setdefault(float(parts[1]), []).append([float(x) for x in parts[3:6]])
    # A name two nodes share cannot say which is which.
    nodes = {k: v for k, v in nodes.items() if k[1] not in shared}
    return nodes, {f: np.array(v) for f, v in verts.items()}


def similarity(src, dst):
    """Umeyama: s, R, t minimising |s R src + t - dst|."""
    mu_s, mu_d = src.mean(0), dst.mean(0)
    a, b = src - mu_s, dst - mu_d
    cov = b.T @ a / len(src)
    u, d, vt = np.linalg.svd(cov)
    sign = np.eye(3)
    if np.linalg.det(u) * np.linalg.det(vt) < 0:
        sign[2, 2] = -1
    r = u @ sign @ vt
    var = (a ** 2).sum() / len(src)
    s = np.trace(np.diag(d) @ sign) / var if var > 0 else 1.0
    t = mu_d - s * r @ mu_s
    return s, r, t


def nearest(p, q):
    """Distance from each point of p to its nearest in q, in blocks."""
    out = np.empty(len(p))
    for i in range(0, len(p), 512):
        d = ((p[i:i + 512, None, :] - q[None, :, :]) ** 2).sum(-1)
        out[i:i + 512] = np.sqrt(d.min(1))
    return out


def vertex_fit(src, dst):
    """The proper signed permutation, scale and offset lining src's box up with dst's."""
    best = None
    sample = src[np.linspace(0, len(src) - 1, min(len(src), 1500)).astype(int)]
    for perm in itertools.permutations(range(3)):
        for signs in itertools.product((1, -1), repeat=3):
            r = np.zeros((3, 3))
            for row, (col, sign) in enumerate(zip(perm, signs)):
                r[row, col] = sign
            if np.linalg.det(r) < 0:
                continue
            moved = (r @ src.T).T
            span_m = np.linalg.norm(moved.max(0) - moved.min(0))
            span_d = np.linalg.norm(dst.max(0) - dst.min(0))
            s = span_d / span_m if span_m > 0 else 1.0
            t = (dst.max(0) + dst.min(0)) / 2 - s * (moved.max(0) + moved.min(0)) / 2
            mapped = (s * (r @ sample.T)).T + t
            rms = np.sqrt((nearest(mapped, dst) ** 2).mean())
            if best is None or rms < best[0]:
                best = (rms, s, r, t)
    return best[1:]


def main(argv):
    oracle_nodes, oracle_verts = read_dump(argv[1])
    our_nodes, our_verts = read_dump(argv[2])
    oracle_verts = {f: np.unique(v, axis=0) for f, v in oracle_verts.items()}
    our_verts = {f: np.unique(v, axis=0) for f, v in our_verts.items()}
    keys = sorted(set(oracle_nodes) & set(our_nodes))
    src = np.array([oracle_nodes[k] for k in keys]).reshape(-1, 3)
    dst = np.array([our_nodes[k] for k in keys]).reshape(-1, 3)
    spread = np.linalg.svd(dst - dst.mean(0), compute_uv=False) if len(keys) >= 3 else np.zeros(3)
    frames = sorted(set(oracle_verts) & set(our_verts))
    if spread[-1] > 1e-6 * max(spread[0], 1e-30) and spread[1] > 0:
        s, r, t = similarity(src, dst)
        how = 'nodes'
    elif frames:
        s, r, t = vertex_fit(oracle_verts[frames[0]], our_verts[frames[0]])
        how = 'vertices @ %g' % frames[0]
    else:
        print('referee: neither nodes nor vertices pin the two spaces together')
        return 2
    if keys:
        mapped = (s * (r @ src.T)).T + t
        errors = np.linalg.norm(mapped - dst, axis=1)
        extent = np.linalg.norm(dst.max(0) - dst.min(0)) or 1.0
        worst = int(errors.argmax())
        print('nodes: %d samples over %d frame(s); fit on %s; scale %.6g; rms %.5g, max %.5g '
              '(%s @ %g), model size %.4g' % (len(keys), len({k[0] for k in keys}), how, s,
                                              np.sqrt((errors ** 2).mean()), errors.max(),
                                              keys[worst][1], keys[worst][0], extent))
    for f in frames:
        a = (s * (r @ oracle_verts[f].T)).T + t
        b = our_verts[f]
        ab = nearest(a, b)
        ba = nearest(b, a)
        print('verts @ %g: %d vs %d distinct; oracle->ours rms %.5g max %.5g; '
              'ours->oracle rms %.5g max %.5g' % (f, len(a), len(b), np.sqrt((ab ** 2).mean()),
                                                  ab.max(), np.sqrt((ba ** 2).mean()), ba.max()))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
