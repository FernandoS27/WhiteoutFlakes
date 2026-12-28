// Boot gate: how long the web viewer takes from navigation to a first model
// frame, cold (new browser profile) and warm (the same profile again), and
// what it downloaded and created on the way.
//
// Usage (needs a staged build in build-web/web; it serves that tree itself):
//   node tools/web_viewer/gate/boot-gate.mjs [flags]
//
//   --scenarios B1,B2  which scenarios (default all; see SCENARIOS)
//   --runs <n>         runs per arm (default 3); the report is the median
//   --cold-only / --warm-only
//   --root <dir>       tree to serve (default build-web/web)
//   --port <n>         port of the built-in server (default 8090)
//   --net <mbps>,<ms>  emulate a network: download Mbit/s and round trip
//   --no-sw            bypass the page's service worker, whose own fetches
//                      --net does not slow (compare builds with it on)
//   --json <path>      also write every run as JSON
//   --shot <dir>       save each run's last frame as <scenario>-<arm>-<run>.png
//   --requests         list every request of every run: start, end, Chrome's
//                      priority, status
//   --serve            only serve the tree, for a person's own browser
//
// The server answers as a production static host would: brotli for .wasm,
// .js and .html; an ETag and `no-cache` (revalidate) for a plain URL, and a
// year of `immutable` for one carrying `?v=`. Hive's mirror is the live one,
// so model and engine-file times move with the network: judge the engine's
// share (device, wasm, init) and the request counts, which are stable.

import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { launch, sleep } from './cdp.mjs';

const REPO = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../..');

const VALUED = new Set(['scenarios', 'runs', 'root', 'port', 'net', 'json', 'shot']);
const opts = {};
for (let i = 0, a = process.argv.slice(2); i < a.length; ++i) {
    if (!a[i].startsWith('--')) continue;
    const name = a[i].slice(2);
    if (VALUED.has(name)) opts[name] = a[++i];
    else opts[name] = true;
}

const SCENARIOS = {
    B1: { label: 'boot only', query: '', until: 'first-frame' },
    B2: { label: 'SD model (archmage)',
          query: 'model=units/human/heroarchmage/heroarchmage.mdx', until: 'model-frame' },
    B3: { label: 'HD model (archmage, Reforged Graphics)',
          query: 'forceHD=1&model=units/human/heroarchmage/heroarchmage.mdx', until: 'model-frame' },
    B4: { label: '.m3 (marine)',
          query: 'model=assets/units/terran/marine/marine.m3', until: 'model-frame' },
    // Waits on the effects' bundles; settles longer so its frame has particles.
    B5: { label: '.pkb effect (gyrocopter)', settleMs: 3000,
          query: 'model=units/human/gyrocopter/gyrocopter.pkb', until: 'model-frame' },
    // Crystal materials draw with HD's program until crystal's bundle lands.
    B6: { label: 'crystal material (frozen throne, Reforged Graphics)', settleMs: 3000,
          query: 'forceHD=1&model=doodads/cinematic/frozenthrone/frozenthrone.mdx', until: 'model-frame' },
    // B3 with the engine's files held back 3 s (cold only; a warm run reads
    // them from Cache Storage): the model draws before any group lands, ends
    // as B3 does once every group has, and the engine never makes its debug
    // probe. A redirected request (the rig, the probes) is held at each hop.
    B7: { label: 'HD model, engine files held 3 s', holdEngineMs: 3000, noSw: true, settleMs: 1000,
          waitMarks: ['engine-files-in', 'engine-ibl1'],
          query: 'forceHD=1&model=units/human/heroarchmage/heroarchmage.mdx', until: 'model-frame' },
    // The viewer is disposed 150 ms after init(); no request may be left
    // pending two seconds later.
    X1: { label: 'dispose mid-boot', disposeAfterMs: 150,
          query: 'model=units/human/heroarchmage/heroarchmage.mdx', until: 'disposed' },
    // Disposed in the first task after wf_init, with no model.
    X2: { label: 'dispose right after boot', disposeAfter: 'wf_init-end', disposeAfterMs: 0,
          query: '', until: 'disposed' },
};
const pick = (opts.scenarios || Object.keys(SCENARIOS).join(',')).split(',').map(s => s.trim());
const RUNS = Number(opts.runs || 3);
const ROOT = path.resolve(opts.root || path.join(REPO, 'build-web/web'));
const PORT = Number(opts.port || 8090);
const NET = opts.net ? opts.net.split(',').map(Number) : null;
const TIMEOUT_MS = 120000;

// ---- Static server ---------------------------------------------------------

const MIME = {
    '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript',
    '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css',
};
const COMPRESS = new Set(['.html', '.js', '.mjs', '.wasm', '.json', '.css']);
const files = new Map(); // abs path -> { body, br, etag }

function load(abs) {
    const st = fs.statSync(abs);
    const key = st.size + '-' + st.mtimeMs;
    const have = files.get(abs);
    if (have && have.key === key) return have;
    const body = fs.readFileSync(abs);
    const ext = path.extname(abs).toLowerCase();
    const br = COMPRESS.has(ext)
        ? zlib.brotliCompressSync(body, { params: { [zlib.constants.BROTLI_PARAM_QUALITY]: 11 } })
        : null;
    const etag = '"' + crypto.createHash('sha1').update(body).digest('hex').slice(0, 16) + '"';
    const f = { key, body, br, etag };
    files.set(abs, f);
    return f;
}

// Compress the large files before any browser starts, or the first cold run
// would wait on brotli.
function warmServerCache(dir) {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        const p = path.join(dir, e.name);
        if (e.isDirectory()) warmServerCache(p);
        else if (COMPRESS.has(path.extname(p).toLowerCase())) load(p);
    }
}

function serve(req, res) {
    const u = new URL(req.url, 'http://localhost');
    let rel = decodeURIComponent(u.pathname);
    if (rel.endsWith('/')) rel += 'index.html';
    const abs = path.join(ROOT, rel);
    if (!abs.startsWith(ROOT) || !fs.existsSync(abs) || fs.statSync(abs).isDirectory()) {
        res.writeHead(404);
        res.end();
        return;
    }
    const f = load(abs);
    const ext = path.extname(abs).toLowerCase();
    const headers = {
        'Content-Type': MIME[ext] || 'application/octet-stream',
        'Cache-Control': u.searchParams.has('v') ? 'public, max-age=31536000, immutable' : 'no-cache',
        'ETag': f.etag,
        'Vary': 'Accept-Encoding',
    };
    if (req.headers['if-none-match'] === f.etag) {
        res.writeHead(304, headers);
        res.end();
        return;
    }
    const useBr = f.br && /\bbr\b/.test(req.headers['accept-encoding'] || '');
    const body = useBr ? f.br : f.body;
    if (useBr) headers['Content-Encoding'] = 'br';
    headers['Content-Length'] = body.length;
    res.writeHead(200, headers);
    res.end(req.method === 'HEAD' ? undefined : body);
}

// ---- One run ---------------------------------------------------------------

// Installed before page scripts: marks `wf:all-loaded` once the model's first
// frame is drawn and the asset pump has nothing queued, in flight or unapplied
// for two polls in a row.
const ALL_LOADED_PROBE = `(() => {
  let quiet = 0;
  const t = setInterval(() => {
    const v = window.__hive && window.__hive.viewer;
    if (!v || !v._module || !performance.getEntriesByName('wf:model-frame').length) return;
    const M = v._module, h = v._handle;
    const live = M._wf_assets_stat(h, 0), loaded = M._wf_assets_stat(h, 1);
    const inflight = v._inflightAssets ? v._inflightAssets.size : 0;
    const queued = v._assetQueue ? v._assetQueue.length : 0;
    quiet = (inflight === 0 && queued === 0 && loaded >= live) ? quiet + 1 : 0;
    if (quiet >= 2) { performance.mark('wf:all-loaded'); clearInterval(t); }
  }, 20);
})();`;

const COLLECT = `(() => {
  const marks = {};
  for (const m of performance.getEntriesByType('mark'))
    if (m.name.startsWith('wf:') && !(m.name.slice(3) in marks)) marks[m.name.slice(3)] = Math.round(m.startTime);
  const v = window.__hive && window.__hive.viewer;
  // No engine (a disposed viewer): nothing to ask it.
  const M = v && v._handle ? v._module : null, h = v && v._handle;
  const stat = (i) => (M && M._wf_boot_stat) ? M._wf_boot_stat(h, i) : null;
  const misses = [];
  if (M && M._wf_provider_miss_count) {
    const n = M._wf_provider_miss_count(h);
    for (let i = 0; i < n; ++i) misses.push(M.UTF8ToString(M._wf_provider_miss_get(h, i)));
  }
  return {
    marks,
    bootStats: (v && v.bootStats) || null,
    end: { shaderModules: stat(0), renderPipelines: stat(1), shaderMs: stat(2) / 1000,
           pipelineMs: stat(3) / 1000, inflatedBytes: stat(4) },
    misses,
    assets: M ? [0, 1, 2, 3, 4, 5, 6].map(i => M._wf_assets_stat(h, i)) : null,
    hd: v ? !!v.hdMode : null,
    adapter: v ? v.adapterInfo : '',
    progress: window.__wfProgressLog || [],
  };
})()`;

// Logs every onProgress event into window.__wfProgressLog. It wraps the viewer
// as HiveApp assigns it, before init() sends the first ones.
const PROGRESS_PROBE = `(() => {
  const log = window.__wfProgressLog = [];
  const wrap = (v) => {
    if (!v || !v._progress || v.__wfLogged) return;
    v.__wfLogged = true;
    const orig = v._progress.bind(v);
    v._progress = (phase, s) => {
      log.push({ t: performance.now(), phase, src: s.src, loaded: s.loaded, total: s.total, done: s.done });
      orig(phase, s);
    };
  };
  let app;
  Object.defineProperty(window, '__hive', {
    configurable: true,
    get() { return app; },
    set(a) {
      app = a;
      let v = a.viewer;
      Object.defineProperty(a, 'viewer', {
        configurable: true,
        get() { return v; },
        set(nv) { v = nv; wrap(nv); },
      });
      wrap(v);
    },
  });
})();`;

// The main thread's tasks of 200 ms or more, as [start, duration].
const LONG_TASK_PROBE = `(() => {
  const tasks = window.__wfLongTasks = [];
  new PerformanceObserver((list) => {
    for (const e of list.getEntries())
      if (e.duration >= 200) tasks.push([Math.round(e.startTime), Math.round(e.duration)]);
  }).observe({ type: 'longtask', buffered: true });
})();`;

// Disposes the viewer `ms` after the `wf:<after>` mark, then marks `wf:disposed`.
const DISPOSE_PROBE = (after, ms) => `(() => {
  const t = setInterval(() => {
    if (!performance.getEntriesByName('wf:${after}').length) return;
    clearInterval(t);
    setTimeout(() => {
      window.__hive.viewer.dispose();
      performance.mark('wf:disposed');
    }, ${ms});
  }, 5);
})();`;

// The engine's Warcraft III files (wf-prefetch.js): the DNC unit, the IBL
// probes, the event and sound tables, the destructable tables and CliffTypes.
const ENGINE_FILE = new RegExp('dnclordaeronunit|environment/environmentmap/|splats/[a-z]*data\\.slk|' +
                               'ui/soundinfo/|units/destructable(data\\.slk|skin\\.txt)|terrainart/clifftypes');
function isEngineFile(url) {
    try {
        return ENGINE_FILE.test(decodeURIComponent(url).toLowerCase().replace(/\\/g, '/'));
    } catch (_) { return false; }
}

function groupOf(url) {
    if (/hiveworkshop\.com/.test(url) && isEngineFile(url)) return 'engine';
    if (/hiveworkshop\.com/.test(url)) return 'hive';
    if (/wf-core\.wasm/.test(url)) return 'wasm';
    if (/wf-core\.js/.test(url)) return 'glue';
    if (/\.bls(\?|$)/.test(url)) return 'bundles';
    if (/\/whiteout-js-viewer\/.*\.js/.test(url)) return 'package-js';
    if (/localhost/.test(url)) return 'page';
    return 'other';
}

async function runOnce(sc, { profile = '', port, shot = '' }) {
    const page = await launch({ port, profile });
    const reqs = new Map();
    page.on('Network.requestWillBeSent', (p) => {
        if (!reqs.has(p.requestId)) {
            reqs.set(p.requestId, { url: p.request.url, t0: p.timestamp,
                                    priority: p.request.initialPriority });
        }
    });
    page.on('Network.responseReceived', (p) => {
        const r = reqs.get(p.requestId);
        if (!r) return;
        r.status = p.response.status;
        r.disk = !!p.response.fromDiskCache;
        r.sw = !!p.response.fromServiceWorker;
    });
    page.on('Network.requestServedFromCache', (p) => {
        const r = reqs.get(p.requestId);
        if (r) r.memory = true;
    });
    page.on('Network.loadingFinished', (p) => {
        const r = reqs.get(p.requestId);
        if (r) { r.bytes = p.encodedDataLength; r.t1 = p.timestamp; }
    });
    page.on('Network.loadingFailed', (p) => {
        const r = reqs.get(p.requestId);
        if (r) r.failed = p.errorText;
    });
    page.on('Runtime.exceptionThrown', (p) => {
        const d = p.exceptionDetails || {};
        page.console.push('error: uncaught ' + ((d.exception && d.exception.description) || d.text || ''));
    });
    try {
        await page.send('Network.enable');
        if (opts['no-sw'] || sc.noSw) await page.send('Network.setBypassServiceWorker', { bypass: true });
        if (sc.holdEngineMs) {
            // A request can pause more than once; it is held the first time.
            const held = new Set();
            page.on('Fetch.requestPaused', (p) => {
                const go = () => page.send('Fetch.continueRequest', { requestId: p.requestId });
                if (isEngineFile(p.request.url) && !held.has(p.request.url)) {
                    held.add(p.request.url);
                    setTimeout(go, sc.holdEngineMs);
                } else go();
            });
            await page.send('Fetch.enable', { patterns: [{ urlPattern: '*hiveworkshop.com*' }] });
        }
        if (NET) {
            await page.send('Network.emulateNetworkConditions', {
                offline: false, latency: NET[1],
                downloadThroughput: NET[0] * 1e6 / 8, uploadThroughput: NET[0] * 1e6 / 8,
            });
        }
        await page.onNewDocument(ALL_LOADED_PROBE);
        await page.onNewDocument(PROGRESS_PROBE);
        await page.onNewDocument(LONG_TASK_PROBE);
        const disposes = sc.until === 'disposed';
        if (disposes) await page.onNewDocument(DISPOSE_PROBE(sc.disposeAfter || 'init', sc.disposeAfterMs));
        await page.navigate(`http://localhost:${PORT}/index.html${sc.query ? '?' + sc.query : ''}`);
        const until = sc.until === 'model-frame' ? 'all-loaded' : sc.until;
        const ok = await page.waitFor(
            `performance.getEntriesByName('wf:${until}').length > 0`,
            { timeoutMs: TIMEOUT_MS, everyMs: 50 });
        for (const m of sc.waitMarks || []) {
            await page.waitFor(`performance.getEntriesByName('wf:${m}').length > 0`,
                               { timeoutMs: TIMEOUT_MS, everyMs: 50 });
        }
        await sleep(disposes ? 2000 : (sc.settleMs || 300));
        if (shot) {
            const png = await page.send('Page.captureScreenshot', { format: 'png' });
            if (png.result) fs.writeFileSync(shot, Buffer.from(png.result.data, 'base64'));
        }
        const data = await page.eval(COLLECT);
        data.reachedEnd = ok;
        data.longTasks = (await page.eval('window.__wfLongTasks')) || [];
        if (disposes) {
            data.pending = [...reqs.values()].filter(r => !r.t1 && !r.failed).map(r => r.url);
            data.aborted = [...reqs.values()].filter(r => /ABORTED/.test(r.failed || '')).length;
        }
        // When each kind of request first went out, in ms from the page's own
        // request (≈ navigation), to compare with the `init` mark.
        const doc = [...reqs.values()].find(r => /index\.html/.test(r.url));
        const model = (new URLSearchParams(sc.query).get('model') || '').split('/').pop().toLowerCase();
        data.starts = {};
        for (const r of reqs.values()) {
            if (!doc) break;
            let g = groupOf(r.url);
            if (g === 'hive' && model && r.url.toLowerCase().includes(model)) g = 'model';
            const t = Math.round((r.t0 - doc.t0) * 1000);
            if (!(g in data.starts) || t < data.starts[g]) data.starts[g] = t;
        }
        const groups = {};
        for (const r of reqs.values()) {
            const g = groupOf(r.url);
            const s = groups[g] || (groups[g] = { requests: 0, bytes: 0, cached: 0, sw: 0, failed: 0 });
            s.requests++;
            s.bytes += r.bytes || 0;
            if (r.disk || r.memory) s.cached++;
            if (r.sw) s.sw++;
            if (r.failed) s.failed++;
        }
        data.transfer = groups;
        // The bundles asked for before wf_init: what the boot waits for, and a
        // family a load started early. The others go out after it.
        const initAt = data.marks && data.marks['wf_init-start'];
        if (doc && initAt != null) {
            const early = [...reqs.values()].filter(r => groupOf(r.url) === 'bundles' &&
                                                   (r.t0 - doc.t0) * 1000 <= initAt);
            data.bundlesAtBoot = {
                bytes: early.reduce((n, r) => n + (r.bytes || 0), 0),
                names: early.map(r => new URL(r.url).pathname.split('/shaders/webgpu/').pop()).sort(),
            };
        }
        if (opts.requests && doc) {
            const ms = (t) => (t ? String(Math.round((t - doc.t0) * 1000)) : '-').padStart(6);
            for (const r of [...reqs.values()].sort((a, b) => a.t0 - b.t0)) {
                console.log(`  ${ms(r.t0)} ${ms(r.t1)} ${String(r.priority).padEnd(8)} ` +
                            `${r.failed || r.status || 'pending'}  ${r.url}`);
            }
        }
        data.errors = page.console.filter(l => /^error/.test(l)).slice(0, 10);
        // The engine's fallback for a probe that is missing for good.
        data.iblWarnings = page.console.filter(l => /\[ibl\] WARN|day\/night IBL load failed/.test(l)).length;
        return data;
    } finally {
        await page.close();
        // A cold run's profile is never used again.
        if (!profile) fs.rmSync(page.profile, { recursive: true, force: true });
    }
}

// ---- Report ----------------------------------------------------------------

const median = (xs) => {
    const v = xs.filter(x => typeof x === 'number').sort((a, b) => a - b);
    if (!v.length) return null;
    return v.length % 2 ? v[(v.length - 1) / 2] : Math.round((v[v.length / 2 - 1] + v[v.length / 2]) / 2);
};

const MARK_ORDER = ['glue-imported', 'init', 'device-ready', 'wasm-compiled', 'wasm-instantiated',
                    'module-ready', 'shaders-in', 'wf_init-start', 'wf_init-end', 'first-frame',
                    'model-bytes-in', 'spawned', 'model-frame', 'engine-files-in', 'all-loaded'];

function summarise(runs) {
    const marks = {};
    const names = new Set(runs.flatMap(r => Object.keys(r.marks)));
    for (const n of [...MARK_ORDER.filter(m => names.has(m)), ...[...names].filter(m => !MARK_ORDER.includes(m))])
        marks[n] = median(runs.map(r => r.marks[n]));
    const first = runs[0];
    const transfer = {};
    for (const g of new Set(runs.flatMap(r => Object.keys(r.transfer)))) {
        transfer[g] = {};
        for (const k of ['requests', 'bytes', 'cached', 'sw', 'failed'])
            transfer[g][k] = median(runs.map(r => (r.transfer[g] || {})[k] || 0));
    }
    const at = (label) => first.bootStats && first.bootStats[label];
    const init = at('afterInit') && at('beforeInit') ? {
        shaderModules: at('afterInit').shaderModules - at('beforeInit').shaderModules,
        renderPipelines: at('afterInit').renderPipelines - at('beforeInit').renderPipelines,
        shaderMs: +(at('afterInit').shaderMs - at('beforeInit').shaderMs).toFixed(1),
        inflatedBytes: at('afterInit').inflatedBytes - at('beforeInit').inflatedBytes,
    } : null;
    const starts = {};
    for (const g of new Set(runs.flatMap(r => Object.keys(r.starts || {}))))
        starts[g] = median(runs.map(r => (r.starts || {})[g]));
    // L7: the first event comes soon after init(), `loaded` never goes down
    // within a phase (a model's phase is per src), and each boot phase ends.
    const progress = runs.map((r) => {
        const log = r.progress || [];
        if (!log.length || r.marks.init == null) return null;
        const last = {}, decreasing = new Set(), done = new Set();
        for (const e of log) {
            const key = e.phase + (e.src ? ':' + e.src : '');
            if (key in last && e.loaded < last[key]) decreasing.add(key);
            last[key] = e.loaded;
            if (e.done) done.add(e.phase);
        }
        return { firstAfterInit: Math.round(log[0].t - r.marks.init), events: log.length,
                 done: [...done], decreasing: [...decreasing] };
    });
    const atBoot = runs.map(r => r.bundlesAtBoot).filter(Boolean);
    const bundlesAtBoot = atBoot.length
        ? { bytes: median(atBoot.map(b => b.bytes)), names: atBoot[0].names } : null;
    return { marks, transfer, starts, progress, bundlesAtBoot,
             insideWfInit: init, atModelFrame: at('afterModelFrame') || null,
             end: first.end, misses: first.misses, assets: first.assets, hd: first.hd,
             longTasks: first.longTasks || [],
             reachedEnd: runs.every(r => r.reachedEnd), errors: first.errors,
             iblWarnings: Math.max(...runs.map(r => r.iblWarnings || 0)),
             pending: runs.flatMap(r => r.pending || []),
             aborted: runs.some(r => 'aborted' in r) ? median(runs.map(r => r.aborted)) : null };
}

function print(name, arm, s) {
    console.log(`\n== ${name} ${SCENARIOS[name].label}, ${arm} (median of ${RUNS}) ==`);
    if (!s.reachedEnd) console.log('  !! did not reach its end mark within ' + TIMEOUT_MS / 1000 + ' s');
    console.log('  marks (ms from navigation): ' +
        Object.entries(s.marks).map(([k, v]) => k + ' ' + v).join(' | '));
    const t = Object.entries(s.transfer).map(([g, v]) =>
        `${g} ${v.requests} req ${(v.bytes / 1e6).toFixed(2)} MB` +
        (v.cached ? ` (${v.cached} cached)` : '') + (v.sw ? ` (${v.sw} sw)` : '') +
        (v.failed ? ` (${v.failed} failed)` : ''));
    console.log('  transfer: ' + t.join(' | '));
    if (s.longTasks.length) {
        console.log('  main-thread tasks ≥ 200 ms (start+ms): ' +
                    s.longTasks.map(([t, d]) => `${t}+${d}`).join(', '));
    }
    if (s.bundlesAtBoot) {
        console.log(`  bundles asked for before wf_init: ${(s.bundlesAtBoot.bytes / 1e3).toFixed(0)} KB (` +
                    s.bundlesAtBoot.names.join(', ') + ')');
    }
    const order = ['page', 'package-js', 'glue', 'wasm', 'bundles', 'engine', 'hive', 'model'];
    console.log('  first request (ms from navigation): ' + order.filter(g => s.starts[g] != null)
        .map(g => g + ' ' + s.starts[g]).join(' | '));
    const prog = s.progress.filter(Boolean);
    if (prog.length) {
        const bad = [...new Set(prog.flatMap(p => p.decreasing))];
        const unfinished = ['device', 'core', 'shaders', 'engine']
            .filter(ph => !prog.every(p => p.done.includes(ph)));
        console.log(`  progress: first event ${median(prog.map(p => p.firstAfterInit))} ms after init, ` +
                    `${median(prog.map(p => p.events))} events; ` +
                    (bad.length ? 'loaded went DOWN in ' + bad.join(', ') : 'loaded never went down') + '; ' +
                    (unfinished.length ? 'never done: ' + unfinished.join(', ') : 'every boot phase done'));
    }
    if (s.aborted != null) {
        console.log(`  after dispose: ${s.aborted} aborted, ${s.pending.length} left pending` +
                    (s.pending.length ? ': ' + s.pending.slice(0, 10).join(', ') : ''));
    }
    if (s.insideWfInit) console.log('  inside wf_init: ' + JSON.stringify(s.insideWfInit));
    if (s.atModelFrame) console.log('  by the model frame: ' + JSON.stringify(s.atModelFrame));
    console.log('  at the end: ' + JSON.stringify(s.end) + '  hd=' + s.hd);
    if (s.assets) console.log('  wf_assets_stat 0-6: ' + s.assets.join(' '));
    if (s.iblWarnings) console.log('  !! IBL fallback warnings in the console: ' + s.iblWarnings);
    console.log('  provider misses (' + s.misses.length + '): ' + s.misses.slice(0, 40).join(', '));
    if (s.errors && s.errors.length) console.log('  console errors: ' + s.errors.join(' / '));
}

// ---- Main ------------------------------------------------------------------

if (!fs.existsSync(path.join(ROOT, 'whiteout-js-viewer/wf-core.wasm'))) {
    console.error('no staged build at ' + ROOT + ' (cmake --build build-web --target wf_web)');
    process.exit(2);
}
console.log('compressing the served tree…');
warmServerCache(ROOT);
const server = http.createServer(serve);
await new Promise((res) => server.listen(PORT, res));
console.log('serving ' + ROOT + ' on :' + PORT + (NET ? `, network ${NET[0]} Mbit/s, ${NET[1]} ms` : ''));
if (opts.serve) {
    console.log(`open http://localhost:${PORT}/ (Ctrl+C stops)`);
    await new Promise(() => {});
}

const report = { root: ROOT, net: NET, runs: RUNS, scenarios: {} };
let cdpPort = 9400 + (process.pid % 200);
try {
    for (const name of pick) {
        const sc = SCENARIOS[name];
        if (!sc) { console.error('unknown scenario ' + name); continue; }
        const out = report.scenarios[name] = {};
        const shot = (arm, i) => opts.shot ? path.join(opts.shot, `${name}-${arm}-${i}.png`) : '';
        if (opts.shot) fs.mkdirSync(opts.shot, { recursive: true });
        if (!opts['warm-only']) {
            const runs = [];
            for (let i = 0; i < RUNS; ++i) runs.push(await runOnce(sc, { port: cdpPort++, shot: shot('cold', i) }));
            out.cold = { summary: summarise(runs), runs };
            print(name, 'cold', out.cold.summary);
        }
        if (!opts['cold-only']) {
            const profile = path.join(os.tmpdir(), 'wfboot_warm_' + process.pid + '_' + name);
            await runOnce(sc, { profile, port: cdpPort++ }); // primes the profile
            const runs = [];
            for (let i = 0; i < RUNS; ++i)
                runs.push(await runOnce(sc, { profile, port: cdpPort++, shot: shot('warm', i) }));
            out.warm = { summary: summarise(runs), runs };
            print(name, 'warm', out.warm.summary);
            fs.rmSync(profile, { recursive: true, force: true });
        }
    }
} finally {
    server.close();
}
if (opts.json) {
    fs.writeFileSync(opts.json, JSON.stringify(report, null, 2));
    console.log('\nwrote ' + opts.json);
}
process.exit(0);
