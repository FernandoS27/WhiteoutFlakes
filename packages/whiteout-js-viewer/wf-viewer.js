// Browser facade. JS owns navigator.gpu, the canvas, input events, and the
// asset fetch pump; WASM owns the renderer and AssetManager. API mirrors
// mdx-m3-viewer's shape so host pages can swap backends.

import { Instance, Model, Scene, TEAM_COLORS, TEAM_COLOR_NAMES,
         EFFECT_EXTENSIONS, isEffectPath,
         MODEL_EXTENSIONS, isModelPath } from './wf-instance.js';
import { pumpAssetNeeds, retryFailedAssets } from './wf-asset-pump.js';
import { BOOT_FAMILIES, ENGINE_GROUPS, PhaseProgress, engineFileCount, familyBundles,
         fetchEngineGroup, fetchShaders, packageUrl, putFiles } from './wf-prefetch.js';
import { cascContentsUrl, directUrl, hiveLookups, outsideDirectMod, requestName } from './hive-resolve.js';
import { BUILD_ID, FILES } from './wf-build.js';

// package.json's version. The build fails while the two differ, and init()
// refuses a core of another version.
const FACADE_VERSION = '0.13.0';

// Boot timeline: each phase is a `wf:<phase>` performance mark, which the
// boot gate (tools/web_viewer/gate/boot-gate.mjs) reads.
function mark(phase) {
    performance.mark('wf:' + phase);
}

// A promise with its settlers. A boot failure no load() waits on is not
// reported as unhandled.
function deferred() {
    let resolve, reject;
    const promise = new Promise((res, rej) => { resolve = res; reject = rej; });
    promise.catch(() => {});
    return { promise, resolve, reject };
}

// What preload() began, shared by every viewer on the page: the glue, the
// compiled core and the boot's shader bundles. The first viewer takes the
// bundles; a later one fetches its own, from the browser's cache.
let preloaded = null;

function startPreload(options = {}, explicit = false) {
    if (preloaded) {
        preloaded.explicit ||= explicit;
        return preloaded;
    }
    const cacheBust = options.cacheBust === true;
    const abort = new AbortController();
    const core = new PhaseProgress('core', FILES['wf-core.wasm'] ? FILES['wf-core.wasm'].size : 0);
    const shaders = new PhaseProgress('shaders', familyBundles(BOOT_FAMILIES).length);
    // A literal specifier, so a bundler sees the glue. The timestamped
    // development form cannot be one, and bundlers are told to leave it.
    const glue = (cacheBust
        ? import(/* @vite-ignore */ /* webpackIgnore: true */ './wf-core.js?t=' + Date.now())
        : import('./wf-core.js')).then((m) => { mark('glue-imported'); return m.default; });
    const wasmUrl = packageUrl(new URL('./wf-core.wasm', import.meta.url), 'wf-core.wasm', cacheBust);
    const p = {
        explicit, users: 0, abort, core, shaders, glue,
        wasm: compileCore(wasmUrl, abort.signal, core),
        shaderFiles: fetchShaders(BOOT_FAMILIES, { signal: abort.signal, cacheBust, progress: shaders }),
    };
    // Each is awaited by whoever needs it; one that fails first is not unhandled.
    for (const pr of [p.glue, p.wasm, p.shaderFiles]) pr.catch(() => {});
    preloaded = p;
    return p;
}

// Streams the core into the compiler, counting its bytes on a copy of the
// response: the original stays the one the browser's code cache knows.
async function compileCore(url, signal, progress) {
    const response = await fetch(url, { signal });
    if (!response.ok) throw new Error('wf-core.wasm: HTTP ' + response.status + ' from ' + url);
    if (!progress.state.total) {
        // Content-Length counts the encoded bytes, which only plain ones match.
        const length = Number(response.headers.get('Content-Length'));
        if (length && !response.headers.get('Content-Encoding')) progress.state.total = length;
    }
    countBody(response.clone(), progress);
    const module = await WebAssembly.compileStreaming(response);
    progress.finish();
    mark('wasm-compiled');
    return module;
}

async function countBody(response, progress) {
    try {
        const reader = response.body.getReader();
        for (;;) {
            const { done, value } = await reader.read();
            if (done) return;
            progress.add(value.byteLength);
        }
    } catch (_) { /* compileStreaming reports the failure */ }
}

// Web Crypto caps getRandomValues at 64 KiB/call; Emscripten asks for
// ~294 KiB at startup. Chunk the native API once, on module load.
{
    const MAX_BYTES = 65536;
    const native = crypto.getRandomValues.bind(crypto);
    if (!crypto.__wfChunked) {
        crypto.getRandomValues = function chunked(buf) {
            if (!buf || buf.byteLength <= MAX_BYTES) return native(buf);
            const u8 = new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength);
            for (let off = 0; off < u8.length; off += MAX_BYTES) {
                native(u8.subarray(off, Math.min(off + MAX_BYTES, u8.length)));
            }
            return buf;
        };
        crypto.__wfChunked = true;
    }
}

// Renderer probes each on the C++ side and degrades gracefully when absent.
const REQUESTED_FEATURES = [
    'texture-compression-bc',     // WC3 BLPs decode to BC1/BC3/BC7
    'float32-filterable',         // HDR sampling
    'rg11b10ufloat-renderable',   // R11G11B10F scene target
];

// WebGPU names a GPU's vendor and family only ("amd rdna-2"); WebGL's
// renderer string names the part, and Chrome runs both on the same GPU.
// Empty when WebGL won't say.
function webglRendererName() {
    try {
        const gl = document.createElement('canvas').getContext('webgl');
        if (!gl) return '';
        const ext = gl.getExtension('WEBGL_debug_renderer_info');
        const name = ext ? String(gl.getParameter(ext.UNMASKED_RENDERER_WEBGL) || '') : '';
        const lose = gl.getExtension('WEBGL_lose_context');
        if (lose) lose.loseContext();
        // "ANGLE (AMD, AMD Radeon(TM) 610M (0x0000164E) Direct3D11 ...)" -> the part.
        return name.replace(/^ANGLE \([^,]*, /, '').replace(/ \(0x[0-9a-f]+\).*$| Direct3D.*$/i, '');
    } catch (_) {
        return '';
    }
}

// Whether the adapter is an integrated GPU: a software adapter, a phone,
// tablet or Apple SoC, Intel's (bar the Arc A/B cards) or an AMD APU. The
// part name only counts when it is the same vendor's, as Firefox can put
// WebGL and WebGPU on different GPUs.
function isIntegratedGpu(info, name) {
    const vendor = String((info && info.vendor) || '').toLowerCase();
    if (info && info.isFallbackAdapter) return true;
    if (['microsoft', 'google', 'apple', 'qualcomm', 'arm', 'imagination', 'samsung', 'broadcom']
            .includes(vendor)) return true;
    if (vendor === 'intel') return !/Arc\(TM\)(?: Pro)? [AB]\d{2,3}\b/i.test(name);
    if (vendor === 'amd') {
        return /Radeon/i.test(name) && /\d{3}M\b|Graphics/i.test(name) &&
               !/\bRX \d|\bPro\b/i.test(name);
    }
    return false;
}

// Re-export so host pages keep `import { WhiteoutViewer, TEAM_COLORS }`.
export { TEAM_COLORS, TEAM_COLOR_NAMES, Instance, Model, Scene,
         EFFECT_EXTENSIONS, isEffectPath, MODEL_EXTENSIONS, isModelPath };

// Surface debug views, in menu order. `value` is the DebugView enum
// (include/whiteout/flakes/enums.h); a model shows the PBR menu when its
// materials are Reforged HD ones (`Instance.debugFamily()`), the legacy one
// otherwise, and each carries the label it wears there.
export const DEBUG_VIEWS = [
    { value: 0,  pbr: 'Shaded',                        legacy: 'Shaded' },
    { value: 1,  pbr: 'Albedo',                        legacy: 'Diffuse' },
    { value: 2,  pbr: 'World Normal',                  legacy: 'Normal (with normal map)' },
    { value: 15, pbr: null,                            legacy: 'Vertex Normal' },
    { value: 10, pbr: 'Roughness',                     legacy: null },
    { value: 11, pbr: 'Metalness',                     legacy: null },
    { value: 12, pbr: 'Material AO',                   legacy: null },
    { value: 16, pbr: null,                            legacy: 'Specular' },
    { value: 17, pbr: null,                            legacy: 'Gloss' },
    { value: 13, pbr: 'Emissive',                      legacy: 'Emissive' },
    { value: 14, pbr: 'Team Color Mask',               legacy: null },
    { value: 18, pbr: null,                            legacy: 'Vertex Color' },
    { value: 19, pbr: null,                            legacy: 'Opacity' },
    { value: 3,  pbr: 'Texture Mip Level',             legacy: 'Texture Mip Level' },
    { value: 4,  pbr: 'Light Count',                   legacy: 'Light Count' },
    { value: 5,  pbr: 'Shading Only (white albedo)',   legacy: 'Shading Only (white albedo)' },
    { value: 6,  pbr: 'Shading Only (grey albedo)',    legacy: 'Shading Only (grey albedo)' },
    { value: 7,  pbr: 'Specular Only (black albedo)',  legacy: 'Specular Only (black albedo)' },
    { value: 8,  pbr: 'No ORM',                        legacy: null },
    { value: 9,  pbr: 'AO Only',                       legacy: null },
    // Geometry, for both families.
    { value: 20, pbr: 'Wireframe',                       legacy: 'Wireframe' },
    { value: 21, pbr: 'Unshaded + Wireframe + Vertices', legacy: 'Unshaded + Wireframe + Vertices' },
    { value: 22, pbr: 'Team Color + Wireframe',          legacy: 'Team Color + Wireframe' },
];

// The views `family` ('pbr' or 'legacy') lists, as { value, label }.
export function debugViewsFor(family) {
    const key = family === 'pbr' ? 'pbr' : 'legacy';
    return DEBUG_VIEWS.filter((v) => v[key]).map((v) => ({ value: v.value, label: v[key] }));
}

// The first ten values under their original names. Kept for hosts that
// predate DEBUG_VIEWS; setHdDebugMode takes the same integers.
export const HD_DEBUG_MODES = [
    { value: 0, label: 'Shaded' },
    { value: 1, label: 'Albedo' },
    { value: 2, label: 'World Normal' },
    { value: 3, label: 'LOD Heatmap' },
    { value: 4, label: 'Light Count' },
    { value: 5, label: 'Shading (white)' },
    { value: 6, label: 'Shading (grey)' },
    { value: 7, label: 'Specular Only' },
    { value: 8, label: 'No ORM' },
    { value: 9, label: 'AO Only' },
];

export class WhiteoutViewer {
    constructor(canvas, options = {}) {
        if (!canvas) throw new Error('WhiteoutViewer: canvas required');
        this.canvas = canvas;
        this._module = null;
        this._handle = 0;
        this._raf = 0;
        this._lastTime = 0;
        // HD/SD is auto-detected per model from its MDX material layers
        // (see `_reconcileRenderMode`), mirroring the editor's
        // `ViewerApp::LoadModel`: any layer on a non-SD shader means HD.
        // `options.hdMode` is ignored — we always bootstrap in SD and let
        // the first load() flip to HD via setHdMode when the model needs
        // it. The bootstrap mode only covers the engine/shader + DnC
        // prefetch, which resolve fine in SD; per-model deps then fetch
        // under the detected overlay (cascUrl `context=hd/sd`, `_hd.w3mod`
        // direct prefix) once the model has been probed.
        //
        // `options.forceHd` ("Reforged Graphics"): pin every model to the HD
        // pipeline + HD asset overlay regardless of its detected preference
        // (see `setForceHd` / `_reconcileRenderMode`). Bootstrap in HD so
        // the very first load fetches HD deps.
        this._forceHd = options.forceHd === true;
        this.hdMode = this._forceHd;
        // The game of the model being read, 'wc3' or 'sc2': Hive's mirror
        // looks a path up in that game's files. Set by each load() from the
        // model's extension, never from the path, which a custom model can
        // shape any way.
        this.game = 'wc3';
        // Set by each load(): the model came from a StarCraft II mod the
        // direct URL does not guess, so its files skip the guess.
        this._skipDirect = false;
        // Hive's CASC mirror. URL policy lives in hive-resolve.js — see
        // there for why there are two routes and when each one applies.
        //
        // Both routes stay on the viewer as assignable members, because
        // hosts override them (e.g. to go through a proxy): `cascUrl` is the
        // authoritative /casc-contents/ form — model deps pass the mode so
        // an SD model doesn't get HD textures, mode-agnostic engine assets
        // pass `withContext=false` — and `cascDirectUrl` is the computable
        // fast path, returning null where there is none. Assign
        // `cascDirectUrl = () => null` to turn the fast path off.
        //
        // `cascCandidates` composes the two through `this`, not through
        // hive-resolve.js directly, so an override of either one is honoured
        // by everything that resolves: the asset pump, the startup prefetch
        // and HiveApp's solver. Before 0.9 `cascUrl` was the documented
        // override point, and the pump reading it is what kept that working.
        //
        // `layer` ({ hd, game }) stands in for the viewer's mode and game, for
        // files whose layer does not follow the model shown: the engine's.
        this.cascUrl = (path, withContext = true, { hd = this.hdMode, game = this.game } = {}) =>
            cascContentsUrl(path, { hd, withContext, game });
        this.cascDirectUrl = (path, { hd = this.hdMode, game = this.game } = {}) =>
            directUrl(path, hd, game);
        this.cascCandidates = (path, { withContext = true, direct = true,
                                       hd = this.hdMode, game = this.game } = {}) => {
            const out = [];
            for (const { path: candidate, ...layer } of hiveLookups(path, { hd, game })) {
                if (direct && !(game === 'sc2' && this._skipDirect)) {
                    const fast = this.cascDirectUrl(candidate, layer);
                    if (fast) out.push(fast);
                }
                out.push(this.cascUrl(requestName(candidate), withContext, layer));
            }
            return out;
        };
        // Capped at 1 on an integrated GPU once init() has met the adapter;
        // assign after init() to opt back in.
        this.backingPixelRatio = window.devicePixelRatio || 1;
        // Set by init(): the GPU's name, and whether it is integrated.
        this.adapterInfo = '';
        this.integratedGpu = false;

        // Day-night cycle. `_todHours` mirrors the engine's DncService TOD
        // (engine default 11.5). When `_dayNightAnimate` is on, the render
        // loop advances it so a full 24 h cycle takes 60 s (0.4 h/s) and
        // pushes the value to WASM each frame; otherwise the slider drives it.
        this._todHours = 11.5;
        this._dayNightAnimate = false;

        // Need-path -> original `src`. AssetManager lower-cases every path it
        // surfaces, and a standalone effect is fetched through that queue
        // rather than pushed as bytes, so the pump would otherwise hand a
        // case-folded URL to the solver. Populated by _loadEffectImpl.
        this._needAliases = new Map();

        // `options.cacheBust` (development): a timestamp on the core's and the
        // bundles' URLs instead of the build's hash, so nothing is reused.
        this._cacheBust = options.cacheBust === true;
        // `options.cache`: the model fetch's RequestInit `cache`; the
        // browser's default when unset.
        this._fetchCache = options.cache;
        // The shader families past the boot's (`hd`, `crystal`, `fx`; see
        // _shaderFamily): name -> the promise of it being in the engine, and
        // the names already in. They download in the background after boot
        // unless `options.prefetchShaders` is false, and then on first use.
        this._families = new Map();
        this._familiesIn = new Set();
        this._prefetchShaders = options.prefetchShaders !== false;
        // The engine's file groups (wf-prefetch.js ENGINE_GROUPS; _engineGroup):
        // key -> the promise of it being in the engine, and the keys already
        // in. The IBL probes are keyed by the IBL mode they belong to,
        // `_iblMode` being the one set last, and wanted once HD is (_iblProbes).
        this._engineGroups = new Map();
        // Resolved once the wasm and the models asked for so far have their
        // bytes (_noteBootBytes): what no frame waits for downloads after it.
        this._bootBytes = deferred();
        this._wasmIn = false;
        this._modelFetches = 0;
        this._engineIn = new Set();
        this._iblMode = 1;
        this._wantIbl = false;
        // `options.engineCache`: false keeps the engine files out of the
        // browser's Cache Storage (wf-prefetch.js, openEngineCache).
        this._engineCache = options.engineCache !== false;
        // `onProgress({ phase, loaded, total, done })`: phases `device`,
        // `core` (wasm bytes) and `shaders` during init(), `engine` (files,
        // which init() does not wait for), `model` (bytes, with its `src`)
        // per load, `dependencies` (the pump's files, and a shader family a
        // load waits on), `pipelines` (what the browser compiles for a model
        // before it can draw it). `total` is 0 when unknown; `loaded` never
        // decreases within a phase.
        this.onProgress = null;
        // load() may begin before init() ends and waits on this; a setting
        // made before the engine exists waits in `_early`. dispose() aborts
        // the viewer's own fetches through `_abort`.
        this._ready = deferred();
        this._early = [];
        this._abort = new AbortController();
        this._disposed = false;
    }

    // Starts the core's download and compile and the shader bundles' fetch,
    // with no canvas: call it on page load, or when a visitor hovers a model
    // link. Idempotent; init() takes over what it began.
    static preload(options = {}) {
        startPreload(options, true);
    }

    // The build's identity (wf-build.js), 'dev' in the source tree.
    static get buildId() { return BUILD_ID; }

    // Bring up the WebGPU device, then instantiate the WASM module with
    // `preinitializedWebGPUDevice` so the C++ side shares it. What needs no
    // module (the core's download and compile, the device, the shader
    // bundles, the engine files) starts at once, side by side.
    async init() {
        if (this._initCalled) return this._ready.promise;
        this._initCalled = true;
        try {
            await this._boot();
        } catch (e) {
            const err = this._disposed ? new Error('viewer disposed during init()') : e;
            this._abort.abort();
            this._releasePreload(false);
            this._ready.reject(err);
            throw err;
        }
        this._releasePreload(false);
        this._ready.resolve(this);
        return this;
    }

    async _boot() {
        const trace = (s) => console.log('[wf]', s);
        mark('init');
        if (!navigator.gpu) {
            throw new Error('WebGPU not available on this browser/profile.');
        }
        const signal = this._abort.signal;
        const pre = startPreload({ cacheBust: this._cacheBust });
        pre.users += 1;
        this._preload = pre;

        this._progress('device', { loaded: 0, total: 1, done: false });
        pre.core.listen((s) => this._progress('core', s));
        let shaderFiles = pre.shaderFiles;
        let shaderProgress = pre.shaders;
        if (shaderFiles) {
            pre.shaderFiles = null;
        } else {
            shaderProgress = new PhaseProgress('shaders', familyBundles(BOOT_FAMILIES).length);
            shaderFiles = fetchShaders(BOOT_FAMILIES,
                                       { signal, cacheBust: this._cacheBust, progress: shaderProgress });
        }
        // An HD model cannot draw without HD's bundles: with Reforged Graphics
        // on, they download beside the boot.
        if (this._forceHd) this._shaderFamily('hd');
        shaderProgress.listen((s) => this._progress('shaders', s));
        const wasmIn = () => { this._wasmIn = true; this._noteBootBytes(); };
        pre.wasm.then(wasmIn, wasmIn);
        // The engine's Warcraft III files: wf_init reads none of them, so
        // they download after the boot's bytes and go in as each group lands.
        // The IBL probes come with HD's shaders (_shaderFamily).
        const groups = ['dnc', 'events', 'trees'];
        const engineProgress = new PhaseProgress('engine', engineFileCount(groups));
        engineProgress.listen((s) => this._progress('engine', s));
        Promise.allSettled(groups.map((g) => this._engineGroup(g, { progress: engineProgress })))
            .then(() => {
                engineProgress.finish();
                if (this._handle) mark('engine-files-in');
            });
        // Chrome's first requestAdapter() holds the main thread for up to
        // ~70 ms. Asked one task later, a load() called right after init()
        // has resolved its path and sent its request first.
        const nextTask = new Promise((res) => setTimeout(res, 0));
        const device = nextTask.then(() => this._initDevice(trace)).then((d) => {
            mark('device-ready');
            this._progress('device', { loaded: 1, total: 1, done: true });
            return d;
        });
        shaderFiles.then(() => mark('shaders-in'), () => {});
        for (const p of [device, shaderFiles]) p.catch(() => {});

        const [createModule, wasmModule, gpu] = await Promise.all([pre.glue, pre.wasm, device]);
        this._checkDisposed();
        await this._initModule(gpu, createModule, wasmModule, trace);
        mark('module-ready');
        this._checkDisposed();
        const M = this._module;
        const core = M._wf_version ? M.UTF8ToString(M._wf_version()) : '';
        if (core !== FACADE_VERSION) {
            throw new Error('wf-viewer.js ' + FACADE_VERSION + ' was served with wf-core ' +
                            (core || 'older than 0.12') + ': the host serves a stale copy ' +
                            'of one of them (README, "Hosting").');
        }

        // The boot's bundles must be in the provider before wf_init reads
        // them via ReadFile.
        const shaders = await shaderFiles;
        this._checkDisposed();

        // Nothing below awaits, so no setting or load() reaches the engine
        // between wf_create and wf_init.
        this._handle = M._wf_create();
        if (!this._handle) throw new Error('wf_create returned 0: ' + this._lastErr());
        trace('wf_create handle=0x' + this._handle.toString(16));
        putFiles(this, shaders.files);
        trace('shaders prefetched (' + M._wf_provider_count(this._handle) + ' files in provider)');

        this._initRenderer(trace);
        this._installCameraControls();
        this._startLoop();
        // HD's bundles, at low priority after the boot's bytes; crystal's and
        // the effects' follow the first frame (_loop).
        if (this._prefetchShaders) this._bootBytes.promise.then(() => { this._shaderFamily('hd', 'low'); });
    }

    // A model download or the wasm ended: once neither is left, the line is
    // free for what no frame waits for.
    _noteBootBytes() {
        if (this._wasmIn && !this._modelFetches) this._bootBytes.resolve();
    }

    _checkDisposed() {
        if (this._disposed) throw new Error('viewer disposed during init()');
    }

    // Lets go of the shared preload. Its downloads stop only on dispose(),
    // and only when no other viewer and no preload() call waits on them.
    _releasePreload(cancel) {
        const pre = this._preload;
        if (!pre) return;
        this._preload = null;
        pre.users -= 1;
        if (cancel && pre.users === 0 && !pre.explicit) {
            pre.abort.abort();
            if (preloaded === pre) preloaded = null;
        }
    }

    _progress(phase, state) {
        if (typeof this.onProgress !== 'function') return;
        try {
            this.onProgress({ ...state, phase });
        } catch (e) {
            console.error('[wf] onProgress threw:', e);
        }
    }

    // The pump's counts as the `dependencies` phase: `total` grows as the
    // engine asks for files, `loaded` as they resolve.
    _noteDependency(delta) {
        const d = this._deps || (this._deps = { asked: 0, ended: 0 });
        if (delta > 0) d.asked += 1;
        else d.ended += 1;
        this._progress('dependencies', { loaded: d.ended, total: d.asked, done: d.ended === d.asked });
    }

    // Runs `fn(module, handle)` once the engine exists: now, or, for a setting
    // made during boot, right after wf_init, in the order they were made.
    _withEngine(fn) {
        if (this._handle) fn(this._module, this._handle);
        else if (!this._disposed) this._early.push(fn);
    }

    // The shader family `name` (shader-bundles.txt) in the engine: fetched at
    // `priority`, put into the provider once the engine exists, and its
    // programs loaded (wf_shaders_changed). The first call starts it; a
    // download that fails is forgotten, so the next call tries again. `hd`
    // brings the IBL probes along.
    _shaderFamily(name, priority = 'auto') {
        if (name === 'hd') this._iblProbes(priority);
        const have = this._families.get(name);
        if (have) return have;
        const signal = this._abort.signal;
        const p = fetchShaders([name], { signal, cacheBust: this._cacheBust, priority })
            .then(async ({ files, complete }) => {
                await this._ready.promise;
                if (!complete) throw new Error('shader bundles of ' + name + ' did not download');
                if (!this._handle) throw new Error('viewer disposed');
                putFiles(this, files);
                if (this._module._wf_shaders_changed) this._module._wf_shaders_changed(this._handle);
                this._familiesIn.add(name);
                mark('shaders-' + name);
            });
        p.catch(() => { if (this._families.get(name) === p) this._families.delete(name); });
        this._families.set(name, p);
        return p;
    }

    // Engine group `name` (wf-prefetch.js ENGINE_GROUPS) in the engine:
    // downloaded whole, put into the provider once the engine exists, and the
    // engine told to read it. No load waits on one; each takes effect the
    // frame after it lands. A group of which nothing came is forgotten, so
    // the next call asks again.
    _engineGroup(name, { priority, progress } = {}) {
        const mode = this._iblMode;
        const key = name === 'ibl' ? 'ibl' + mode : name;
        const have = this._engineGroups.get(key);
        if (have) return have;
        const p = this._bootBytes.promise
            .then(() => fetchEngineGroup(this, name, { signal: this._abort.signal, priority, progress,
                                                       iblMode: mode, cache: this._engineCache }))
            .then(async (files) => {
                await this._ready.promise;
                if (!files.length) throw new Error('engine files of ' + key + ' did not download');
                if (!this._handle) throw new Error('viewer disposed');
                putFiles(this, files);
                this._engineIn.add(key);
                // The probes of a mode no longer drawn wait for it.
                if (name !== 'ibl' || mode === this._iblMode)
                    this._module._wf_engine_data_changed(this._handle, ENGINE_GROUPS[name]);
                mark('engine-' + key);
            });
        p.catch(() => { if (this._engineGroups.get(key) === p) this._engineGroups.delete(key); });
        this._engineGroups.set(key, p);
        return p;
    }

    // The current IBL mode's probes in the engine, from the first time HD is
    // asked for on: only HD's programs read them.
    _iblProbes(priority) {
        this._wantIbl = true;
        return this._engineGroup('ibl', { priority });
    }

    // _shaderFamily for a load that cannot draw without it: the wait counts
    // as one of the load's dependencies.
    async _needShaderFamily(name) {
        // Not waited on; asked again by each HD load, so a failed one retries.
        if (name === 'hd') this._iblProbes();
        if (this._familiesIn.has(name)) return;
        const key = 'shaders/' + name;
        if (this._onFetchStart) this._onFetchStart(key);
        this._noteDependency(+1);
        try {
            await this._shaderFamily(name);
        } finally {
            this._noteDependency(-1);
            if (this._onFetchEnd) this._onFetchEnd(key);
        }
    }

    // ---- init helpers --------------------------------------------------

    async _initDevice(trace) {
        trace('requestAdapter…');
        // Prefer discrete GPU on hybrid systems; browser may ignore on battery.
        const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
        if (!adapter) throw new Error('navigator.gpu.requestAdapter returned null.');
        // Chrome on Windows ignores powerPreference and takes the GPU the OS
        // gives the browser, often the integrated one; say which it was.
        const info = adapter.info || {};
        const part = info.description || webglRendererName();
        this.adapterInfo = part || [info.vendor, info.architecture].filter(Boolean).join(' ');
        this.integratedGpu = isIntegratedGpu(info, part);
        if (this.integratedGpu) this.backingPixelRatio = Math.min(this.backingPixelRatio, 1);
        trace('adapter ok (' + (this.adapterInfo || 'unknown GPU') +
              (this.integratedGpu ? ', integrated' : '') +
              '); features=' + Array.from(adapter.features).join(','));

        const requiredFeatures = REQUESTED_FEATURES.filter((f) => adapter.features.has(f));
        trace('requestDevice features=[' + requiredFeatures.join(',') + ']…');
        // Watchdog vs. hung requestDevice (seen on Edge InPrivate).
        const devicePromise = adapter.requestDevice({ requiredFeatures });
        const deviceTimeout = new Promise((_, reject) =>
            setTimeout(() => reject(new Error('adapter.requestDevice timed out at 10 s')), 10000));
        const device = await Promise.race([devicePromise, deviceTimeout]);
        if (!device) throw new Error('adapter.requestDevice returned null.');
        device.addEventListener('uncapturederror', (e) => {
            console.error('[wf] uncaptured GPU error:', e.error);
        });
        device.lost.then((info) => {
            console.error('[wf] device lost:', info.reason, info.message);
        });
        this._device = device;
        trace('device ok');
        return device;
    }

    async _initModule(device, createModule, wasmModule, trace) {
        // Surfaces at 1×1 on some browsers without an explicit size.
        const init = this._computeBackingSize();
        this.canvas.width = init.w;
        this.canvas.height = init.h;
        // Surface descriptor needs a CSS selector.
        if (!this.canvas.id) this.canvas.id = 'wf-canvas-' + Math.random().toString(36).slice(2, 10);

        const wasmLog = (s) => console.log('[wasm]', s);
        trace('createModule (instantiate)…');
        const t0 = performance.now();
        const elapsed = () => (performance.now() - t0).toFixed(0) + ' ms';
        const watchdog = setInterval(() => {
            trace('… still inside createModule after ' + elapsed());
        }, 3000);
        let lastHook = 'none';
        try {
            this._module = await createModule({
                preinitializedWebGPUDevice: device,
                print:    wasmLog,
                printErr: wasmLog,
                locateFile: (path) => { trace('locateFile(' + path + ') @' + elapsed()); lastHook = 'locateFile'; return path; },
                // The core was fetched and compiled while the device came up
                // (startPreload); only the instance is made here.
                instantiateWasm: (imports, success) => {
                    WebAssembly.instantiate(wasmModule, imports).then((instance) => {
                        mark('wasm-instantiated');
                        trace('iw: instantiate done @' + elapsed());
                        success(instance, wasmModule);
                    }, (e) => trace('iw: ERR ' + (e && e.message || e)));
                    return {}; // async signal
                },
                preInit:  [() => { trace('preInit @' + elapsed()); lastHook = 'preInit'; }],
                preRun:   [() => { trace('preRun @' + elapsed()); lastHook = 'preRun'; }],
                onRuntimeInitialized: () => { trace('onRuntimeInitialized @' + elapsed()); lastHook = 'onRuntimeInitialized'; },
                postRun:  [() => { trace('postRun @' + elapsed()); lastHook = 'postRun'; }],
            });
        } finally {
            clearInterval(watchdog);
        }
        trace('createModule resolved in ' + elapsed() + ' (last hook: ' + lastHook + ')');
        // index.html's error decoder reads exception messages from here.
        window.__wfModule = this._module;
        trace('module instantiated');
    }

    _initRenderer(trace) {
        const selector = '#' + this.canvas.id;
        const selBytes = this._module.lengthBytesUTF8(selector) + 1;
        const selPtr = this._module._malloc(selBytes);
        this._module.stringToUTF8(selector, selPtr, selBytes);
        trace('wf_init(' + selector + ',' + this.canvas.width + 'x' + this.canvas.height + ')…');
        this._snapshotBootStats('beforeInit');
        mark('wf_init-start');
        const ok = this._module._wf_init(this._handle, selPtr, this.canvas.width, this.canvas.height);
        mark('wf_init-end');
        this._snapshotBootStats('afterInit');
        this._module._free(selPtr);
        if (!ok) throw new Error('wf_init returned 0: ' + this._lastErr());
        trace('wf_init ok');

        this._module._wf_set_background(this._handle, 24, 56, 96); // moody blue
        this._module._wf_set_shadows_enabled(this._handle, 1);
        // Bloom on by default (the engine ships it off). HD-only, and the
        // extract/combine bundles it needs are in the prefetch set.
        // An integrated GPU goes without bloom and AO: on a Radeon 610M they
        // are ~3-4 and ~2 ms of a ~10 ms HD frame at 1340x852, both full
        // resolution. Their setters turn them back on.
        const full = this.integratedGpu ? 0 : 1;
        this._module._wf_set_bloom_enabled(this._handle, full);
        if (this._module._wf_set_ao_enabled) this._module._wf_set_ao_enabled(this._handle, full);
        // Initial render mode honours the constructor's `hdMode` option;
        // load() can still flip it per actor PreferredRenderMode.
        this._module._wf_set_render_mode(this._handle, this.hdMode ? 1 : 0);
        // The engine files arrive after this (_engineGroup).
        this._module._wf_engine_data_pending(this._handle,
            Object.values(ENGINE_GROUPS).reduce((a, b) => a | b, 0));
        // The host's settings made during boot, over the defaults above.
        for (const fn of this._early.splice(0)) fn(this._module, this._handle);

        this._resizeObserver = new ResizeObserver(() => this._onResize());
        this._resizeObserver.observe(this.canvas);
    }

    _startLoop() {
        this._lastTime = performance.now();
        this._emaDt = 1 / 60;
        // Phase to mark after the next wf_render: the first frame, then the
        // first frame after each spawn that shows the model (a StarCraft II
        // one draws nothing while the browser compiles its pipelines).
        this._frameMark = 'first-frame';
        // Enable per-frame profiling via `viewer.profileFrames = true`.
        // GPU-bound shows as small render + big rAF-gap.
        this.profileFrames = false;
        this._profAccum = { ticks: 0, ticksMs: 0, renderMs: 0, gapMs: 0, last: 0 };
        this._loop = (now) => {
            if (!this._handle) return;
            const elapsed = now - this._lastTime;
            const dt = Math.min(0.1, Math.max(0.0, elapsed / 1000));
            this._lastTime = now;
            if (dt > 0) {
                const k = 0.1; // ~10-frame smoothing
                this._emaDt = this._emaDt * (1 - k) + dt * k;
            }
            // 60-second day-night cycle: 24 h / 60 s = 0.4 h per second.
            if (this._dayNightAnimate) {
                this._todHours = (this._todHours + 0.4 * dt) % 24;
                this._module._wf_set_time_of_day(this._handle, this._todHours);
            }
            const prof = this.profileFrames;
            const t0 = prof ? performance.now() : 0;
            this._module._wf_tick(this._handle, dt);
            // After the tick, so the framing query sees this frame's particles.
            this._tickEffectFraming();
            const t1 = prof ? performance.now() : 0;
            this._module._wf_render(this._handle);
            const t2 = prof ? performance.now() : 0;
            const compiling = this._notePipelines();
            if (this._frameMark) {
                // The first frame may already show the model.
                if (!performance.getEntriesByName('wf:first-frame').length) mark('first-frame');
                if (this._frameMark !== 'model-frame') this._frameMark = null;
                else if (!compiling) {
                    mark('model-frame');
                    this._snapshotBootStats('afterModelFrame');
                    this._frameMark = null;
                }
            }
            if (!this._laterFamilies && this._prefetchShaders) {
                this._laterFamilies = true;
                this._bootBytes.promise.then(() => {
                    this._shaderFamily('crystal', 'low');
                    this._shaderFamily('fx', 'low');
                });
            }
            this._raf = requestAnimationFrame(this._loop);
            pumpAssetNeeds(this);
            if (prof) this._tickProfile(now, t0, t1, t2, elapsed);
        };
        this._raf = requestAnimationFrame(this._loop);
    }

    // How many render pipelines the browser is still compiling, reported as
    // the `pipelines` phase when it changes.
    _notePipelines() {
        const M = this._module;
        const left = M._wf_boot_stat ? M._wf_boot_stat(this._handle, 5) : 0;
        const p = this._pipelines || (this._pipelines = { loaded: 0, total: 0 });
        const before = p.total - p.loaded;
        if (left !== before) {
            if (left > before) p.total += left - before;
            else p.loaded += before - left;
            this._progress('pipelines', { ...p, done: left === 0 });
        }
        return left;
    }

    _tickProfile(now, t0, t1, t2, elapsed) {
        const p = this._profAccum;
        p.ticks += 1;
        p.ticksMs += (t1 - t0);
        p.renderMs += (t2 - t1);
        p.gapMs += elapsed;
        if (now - p.last < 1000) return;
        const n = Math.max(1, p.ticks);
        console.log('[wf-prof] tick=' + (p.ticksMs / n).toFixed(2)
            + ' ms  render=' + (p.renderMs / n).toFixed(2)
            + ' ms  rAF-gap=' + (p.gapMs / n).toFixed(2)
            + ' ms  (' + n + ' frames)');
        p.ticks = 0; p.ticksMs = 0; p.renderMs = 0; p.gapMs = 0;
        p.last = now;
    }

    // ---- public API ----------------------------------------------------

    // Returns 0 until the loop has run at least one frame.
    getFps() {
        if (!this._emaDt || this._emaDt <= 0) return 0;
        return 1 / this._emaDt;
    }

    // Solver fetches Texture/Particle/ChildModel deps the AssetManager
    // surfaces after load(). Returns one URL or a fallback chain.
    setPathSolver(solver) { this._lazySolver = solver; }

    // Per-dep progress hooks — start when queued, end when resolved.
    setFetchHooks({ start, end } = {}) {
        this._onFetchStart = typeof start === 'function' ? start : null;
        this._onFetchEnd   = typeof end   === 'function' ? end   : null;
    }

    // The setters below may be called during boot; see _withEngine.
    setBackground(r, g, b) {
        this._withEngine((M, h) => M._wf_set_background(h, r | 0, g | 0, b | 0));
    }
    // 0=in-game, 1=glue (portrait), 2=dynamic. See enums.h::LightingMode.
    setLightingMode(mode) {
        this._withEngine((M, h) => M._wf_set_lighting_mode(h, mode | 0));
    }
    setShowGrid(on) {
        this._withEngine((M, h) => M._wf_set_show_grid(h, on ? 1 : 0));
    }
    setShadowsEnabled(on) {
        this._withEngine((M, h) => M._wf_set_shadows_enabled(h, on ? 1 : 0));
    }
    // HD-only bloom. On by default but on an integrated GPU (see _initRenderer).
    setBloomEnabled(on) {
        this._withEngine((M, h) => M._wf_set_bloom_enabled(h, on ? 1 : 0));
    }
    // HD-only ambient occlusion (GTAO). Defaults as bloom does.
    setAoEnabled(on) {
        this._withEngine((M, h) => {
            if (M._wf_set_ao_enabled) M._wf_set_ao_enabled(h, on ? 1 : 0);
        });
    }

    // Surface debug view, a DEBUG_VIEWS value.
    setDebugView(view) {
        this._withEngine((M, h) => {
            if (M._wf_set_debug_view) M._wf_set_debug_view(h, view | 0);
            else M._wf_set_hd_debug_mode(h, view | 0); // older wasm
        });
    }
    // The same integers under their old name.
    setHdDebugMode(mode) {
        this.setDebugView(mode);
    }

    // ---- day-night cycle ----------------------------------------------

    // Set the time of day in hours [0..24); wraps. Used by the slider for
    // manual control and as the seed before animating.
    setTimeOfDay(hours) {
        let h = Number(hours);
        if (!Number.isFinite(h)) return;
        h = ((h % 24) + 24) % 24;
        this._todHours = h;
        this._withEngine((M, handle) => M._wf_set_time_of_day(handle, h));
    }
    // Current time of day in hours — the render loop advances this while
    // animating, so the UI reads it back to keep the slider in sync.
    getTimeOfDay() { return this._todHours; }
    // Toggle the 60-second animated day-night cycle (0.4 h/s in _loop).
    setDayNightAnimate(on) { this._dayNightAnimate = !!on; }
    // IBL probe set: 0=Portrait, 1=DayNight, 2=Dungeon, 3=Sunset. The day/night
    // toggle flips Portrait↔DayNight so HD env reflections cycle with the TOD.
    setIblMode(mode) {
        mode |= 0;
        this._iblMode = mode;
        const landed = this._engineIn.has('ibl' + mode);
        this._withEngine((M, h) => {
            // A mode whose probes have not landed draws none until they do.
            (landed ? M._wf_engine_data_changed : M._wf_engine_data_pending)(h, ENGINE_GROUPS.ibl);
            M._wf_set_ibl_mode(h, mode);
        });
        if (this._wantIbl) this._iblProbes();
    }

    // Flip HD asset preference at runtime. `cascUrl` / `cascCandidates`
    // read `hdMode` per call, so subsequent network fetches route through
    // Hive's `_hd.w3mod` overlay, and the flag is mirrored to the WASM-side
    // RenderMode so the renderer picks the HD pipeline. Does NOT invalidate
    // already-cached assets — call this before any spawn / asset prefetch,
    // or evict the affected paths from the provider yourself.
    setHdMode(on) {
        this.hdMode = !!on;
        if (this._handle) {
            this._module._wf_set_render_mode(this._handle, this.hdMode ? 1 : 0);
        }
    }

    // "Reforged Graphics" — force every model into the HD pipeline + HD asset
    // overlay, overriding per-model SD/HD auto-detection. The host should
    // reload the current model after toggling so its deps re-fetch under the
    // new overlay; turning it off lets the next load auto-detect again.
    setForceHd(on) {
        this._forceHd = !!on;
        if (this._forceHd) this.setHdMode(true);
    }

    // Re-request every asset that currently has no bytes.
    //
    // Two halves, because a failure can be stuck on either side of the
    // boundary. `retryFailedAssets` re-queues what the host fetched and
    // could not resolve, ignoring its backoff. `wf_assets_retry_unloaded`
    // re-surfaces slots on the renderer side whose need was drained and
    // lost long ago — the needs queue is consumptive, so nothing else
    // would ever ask for those again short of reloading the model.
    //
    // Call after something changes what a path can RESOLVE to: a local
    // directory picked, a load table attached, a content source added. A
    // plain network blip does not need this — the pump's own backoff
    // covers that, and this re-queues every unloaded slot, not just the
    // ones that failed.
    retryUnloadedAssets() {
        retryFailedAssets(this);
        if (!this._handle || !this._module._wf_assets_retry_unloaded) return 0;
        const n = this._module._wf_assets_retry_unloaded(this._handle);
        if (n) pumpAssetNeeds(this);
        return n;
    }

    // Live WebGPU CreateTexture+CreateBuffer bytes (deferred-delete
    // excluded). `__hive.viewer.gpuBytes()` for leak-spotting.
    gpuBytes() {
        if (!this._handle) return 0;
        return this._module._wf_gpu_bytes(this._handle);
    }
    logGpuBytes(tag = '') {
        const b = this.gpuBytes();
        const mb = (b / (1024 * 1024)).toFixed(1);
        console.log(`[wf-gpu] ${tag} live=${mb} MiB (${b} bytes)`);
    }

    // mdx-m3-viewer-shape load. `src` is opaque; the solver returns its
    // URL (and the URL of every dep). With none passed, the one from
    // setPathSolver() is used; with neither, deps resolve relative to
    // `src`'s directory. May be called before init() resolves: the model
    // downloads at once and spawns when the engine is up, and the load
    // rejects with init()'s error if boot fails.
    async load(src, pathSolver = null) {
        if (this._disposed) throw new Error('viewer disposed');

        // A relative fallback left by an earlier load points at that model's
        // directory, so it is rebuilt for this one rather than reused.
        if (!pathSolver && this._lazySolver && !this._lazySolver.relativeTo) {
            pathSolver = this._lazySolver;
        }
        if (!pathSolver) {
            const baseDir = String(src).substring(0, String(src).lastIndexOf('/') + 1);
            pathSolver = (name) => {
                if (typeof name !== 'string') return null;
                if (name === src) return src;
                return baseDir + name;
            };
            pathSolver.relativeTo = src;
        }
        // Dependencies only go out through the persistent solver, so with
        // none installed a model spawns and never gets its textures. Adopt
        // this load's, unless the host installed one of its own.
        if (!this._lazySolver || this._lazySolver.relativeTo) this._lazySolver = pathSolver;

        // An effect frames the camera on its particle cloud, which is nowhere
        // near where the next model wants it — a `.pkb` zoomed in hard leaves
        // the following model rendered from inside its boots. Undo only the
        // app's own move; a camera the user placed still survives a switch.
        if (this._cameraFramedByEffect) {
            this.resetCamera();
            this._cameraFramedByEffect = false;
        }

        // mdx-m3-viewer returns Model sync + resolves async; we await so
        // callers can `await load()` while exposing model.whenLoaded().
        const model = new Model(this, src, pathSolver);
        model._loadPromise = this._loadInternal(src, pathSolver, model);
        await model._loadPromise;
        return model;
    }

    async loadModel(mdxUrl) {
        const model = await this.load(mdxUrl);
        return model.addInstance();
    }

    // mdx-m3-viewer parity — resolves when every model has loaded.
    whenAllLoaded(models, cb) {
        const p = Promise.all(models.map(m => m._loadPromise || Promise.resolve(m)));
        if (typeof cb === 'function') p.then(() => cb(models));
        return p;
    }

    // Defer a frame so the latest paint flushes before readback.
    toBlob(cb, type, quality) {
        requestAnimationFrame(() => this.canvas.toBlob(cb, type, quality));
    }

    resetCamera() {
        if (this._handle) this._module._wf_camera_reset(this._handle);
    }
    // Wheel-equivalent zoom in detent steps; positive pulls the camera in.
    // For on-screen +/- buttons, where there is no wheel to listen to.
    zoomBy(steps) {
        if (this._handle) this._module._wf_camera_zoom(this._handle, steps | 0);
    }
    // Multiplicative zoom — `scale` > 1 pulls in. What a pinch produces.
    zoomScale(scale) {
        if (this._handle && this._module._wf_camera_zoom_scale) {
            this._module._wf_camera_zoom_scale(this._handle, Number(scale) || 1);
        }
    }
    // Wipe live splats — use on sequence change to avoid carryover.
    clearSplats() {
        if (this._handle) this._module._wf_clear_splats(this._handle);
    }

    // mdx-m3-viewer parity — parsers are static here.
    addHandler() { /* intentionally empty */ }
    addScene() { return this.scene; }
    get scene() {
        if (!this._scene) this._scene = new Scene(this);
        return this._scene;
    }

    dispose() {
        // During boot this also stops its downloads, and fails init() and
        // any load() waiting on it.
        this._disposed = true;
        this._abort.abort();
        this._releasePreload(true);
        this._ready.reject(new Error('viewer disposed'));
        this._early.length = 0;
        if (this._raf) cancelAnimationFrame(this._raf);
        this._raf = 0;
        if (this._resizeObserver) {
            this._resizeObserver.disconnect();
            this._resizeObserver = null;
        }
        if (this._handle && this._module) {
            this._module._wf_destroy(this._handle);
            this._handle = 0;
        }
    }

    // ---- model load internals -----------------------------------------

    async _loadInternal(src, pathSolver, model) {
        const log = (s) => console.log('[wf]', s);
        // Stamps every need this load queues. The asset pump dispatches
        // the highest generation first, so switching models mid-fetch
        // puts the model now on screen ahead of the one that left rather
        // than behind its backlog.
        this._loadGeneration = (this._loadGeneration || 0) + 1;
        if (isEffectPath(src)) {
            // The asset pump holds the effect's bytes until these are in.
            this._shaderFamily('fx');
            await this._ready.promise;
            this._module._wf_tick(this._handle, 0);
            return this._loadEffectImpl(src, pathSolver, model, log);
        }
        // The download starts now, during boot if need be.
        const fetched = this._fetchModel(src, pathSolver, log);
        this._modelFetches += 1;
        const ended = () => { this._modelFetches -= 1; this._noteBootBytes(); };
        fetched.then(ended, ended);
        await this._ready.promise;
        const mdxBytes = await fetched;
        // Drain any deferred cleanup before spawning.
        this._module._wf_tick(this._handle, 0);
        return this._spawnModel(src, pathSolver, model, log, mdxBytes);
    }

    async _fetchModel(src, pathSolver, log) {
        // Back to the bootstrap mode before the MDX fetch below, so the probe
        // further down is what decides HD and not whatever was loaded last.
        // The mode picks the CASC overlay, so a viewer left in HD (by an
        // earlier HD model, or by a `.pkb`, which pins it) would fetch this
        // model's MDX out of `_hd.w3mod` — and Hive hands back the Reforged
        // variant of a model the user asked for in SD, which then probes HD
        // and pins the viewer for good. Reforged Graphics stays pinned:
        // `_forceHd` IS the baseline when it's on.
        this.setHdMode(this._forceHd);
        this.game = /\.m3$/i.test(String(src).split(/[?#]/)[0]) ? 'sc2' : 'wc3';
        this._skipDirect = false;

        // The solver may hand back a single URL or a fallback chain (local
        // object URL → Hive direct → /casc-contents/), same as the asset pump.
        // A directory pick resolves to a chain, so a bare fetch(chain) would
        // stringify the array into a bogus URL and 404 — try each in order.
        let mdxCands = await Promise.resolve(pathSolver(src));
        if (!mdxCands) throw new Error('pathSolver returned no URL for src: ' + src);
        if (!Array.isArray(mdxCands)) mdxCands = [mdxCands];
        this._progress('model', { src, loaded: 0, total: 0, done: false });
        let mdxBytes = null;
        let mdxFrom = '';
        for (const url of mdxCands) {
            if (!url) continue;
            log('load: fetching model ' + url);
            try {
                const r = await fetch(url, this._fetchInit());
                if (!r.ok) continue;
                mdxBytes = new Uint8Array(await r.arrayBuffer());
                mdxFrom = r.url || url;
                break;
            } catch (_) { /* try next candidate */ }
        }
        if (!mdxBytes) throw new Error('fetch model failed for all candidates: ' + src);
        this._skipDirect = outsideDirectMod(mdxFrom);
        mark('model-bytes-in');
        this._progress('model', { src, loaded: mdxBytes.byteLength, total: mdxBytes.byteLength, done: true });
        log('load: fetched model ' + mdxFrom);
        return mdxBytes;
    }

    // A model fetch's RequestInit: dispose() aborts it, and `options.cache`
    // picks its cache mode.
    _fetchInit() {
        const init = { signal: this._abort.signal };
        if (this._fetchCache) init.cache = this._fetchCache;
        return init;
    }

    async _spawnModel(src, pathSolver, model, log, mdxBytes) {
        const M = this._module;
        // An HD model would draw nothing until HD's bundles are in.
        if (this.hdMode) {
            await this._needShaderFamily('hd');
            if (this._disposed) throw new Error('viewer disposed');
        }
        // Push the bytes under a stable key so SpawnUnit's provider lookup
        // hits. An `.m3` rides the same route: the loader sniffs the magic
        // rather than the name, and reads the file back through the provider.
        const mdxKey = String(src).split(/[\\/]/).pop();
        this._putBytes(mdxKey, mdxBytes);

        // A World of Warcraft `.m2` is not self-contained the way an MDX/M3 is:
        // its skin profiles (the actual drawable geometry) live in sibling
        // `.skin` files that the parser reads *synchronously* during
        // SpawnUnit. The asset pump only runs after spawn, so unless those
        // siblings are already in the provider the parse finds no skin, the
        // model has no geometry, and it renders nothing. Pre-fetch them here.
        if (mdxKey.toLowerCase().endsWith('.m2'))
            await this._prefetchM2Skins(mdxKey, pathSolver, log);

        // PE1 emitter-child-MDX search base. Informational for Hive solvers.
        const srcDir = String(src).substring(0, String(src).lastIndexOf('/') + 1);
        if (srcDir) this._setPe1Base(srcDir.replace(/^\.?\/?/, ''));

        // Texture slots start on a white placeholder; bytes swap in via
        // the per-frame asset-pump as they arrive.
        log('spawn: ' + mdxKey);
        const keyPtr = this._cstr(mdxKey);
        let handle = 0;
        try {
            handle = M._wf_spawn_unit(this._handle, keyPtr);
            if (handle) handle = await this._reconcileRenderMode(handle, keyPtr, log);
            // Drop MDX bytes once SpawnUnit's template parse consumed them.
            // After the reconcile, not before: a respawn re-enters SpawnUnit
            // and would need them back if the template cache had dropped it.
            M._wf_provider_evict(this._handle, keyPtr);
        } finally {
            M._free(keyPtr);
        }
        if (!handle) {
            model.error = new Error(this._disposed ? 'viewer disposed' : 'SpawnUnit returned 0');
            throw model.error;
        }
        if (/\.m3$/i.test(String(src).split(/[?#]/)[0])) model._m3Bytes = mdxBytes;
        model.loaded = true;
        const inst = new Instance(this, model, handle);
        model._instances.push(inst);
        mark('spawned');
        this._frameMark = 'model-frame';

        // Start fetches before the next rAF.
        pumpAssetNeeds(this);
        return model;
    }

    // Standalone `.pkb` / `.pkfx`: no MDX to fetch and no template to key on.
    // The renderer's CornEffectSource asks the AssetManager for the effect
    // itself, so the bytes arrive through the same needs pump that serves a
    // model's corn-fx dependencies — we only have to spawn and let it drain.
    async _loadEffectImpl(src, pathSolver, model, log) {
        const M = this._module;
        if (!M._wf_spawn_effect) {
            throw new Error('this wf-core build has no wf_spawn_effect export');
        }
        // Corn effects are Reforged-only content, so one always renders
        // through the HD pipeline regardless of the previous model's mode —
        // same rule as the editor's LoadEffectIntoActiveScene.
        this.setHdMode(true);
        this.game = 'wc3';

        const rel = String(src).replaceAll('\\', '/');
        // Textures the effect names resolve against its own directory.
        const dir = rel.substring(0, rel.lastIndexOf('/') + 1);
        if (dir) this._setPe1Base(dir.replace(/^\.?\/?/, ''));
        // The pump will see this path lower-cased; alias it back so a
        // case-sensitive source URL still resolves.
        this._needAliases.set(rel.toLowerCase(), src);

        log('spawn effect: ' + rel);
        const keyPtr = this._cstr(rel);
        let handle = 0;
        try {
            handle = M._wf_spawn_effect(this._handle, keyPtr);
        } finally {
            M._free(keyPtr);
        }
        if (!handle) {
            model.error = new Error('SpawnEffect returned 0: ' + this._lastErr());
            throw model.error;
        }
        model.loaded = true;
        const inst = new Instance(this, model, handle);
        model._instances.push(inst);
        mark('spawned');
        this._frameMark = 'model-frame';

        pumpAssetNeeds(this);
        this._armEffectFraming(handle);
        return model;
    }

    // A `.pkb` has no mesh bounds, so the camera can only be framed on the
    // particle cloud once the effect has emitted one — and the .pkb itself
    // is still in flight through the asset pump at this point. Retry from
    // the render loop over a bounded window, warming up first so the AABB
    // reflects the steady-state spread rather than the first puff.
    _armEffectFraming(actorHandle) {
        this._effectFrameActor = actorHandle;
        this._effectFrameTicks = 0;
    }
    _tickEffectFraming() {
        if (!this._effectFrameActor) return;
        const WARMUP_TICKS = 12;
        const MAX_TICKS = 600; // ~10 s at 60 Hz; covers a slow CASC fetch
        if (++this._effectFrameTicks < WARMUP_TICKS) return;
        const M = this._module;
        const framed = !!M._wf_camera_frame_effect
            && M._wf_camera_frame_effect(this._handle, this._effectFrameActor) === 1;
        if (framed) this._cameraFramedByEffect = true;
        if (framed || !M._wf_camera_frame_effect || this._effectFrameTicks >= MAX_TICKS) {
            this._effectFrameActor = 0;
        }
    }

    // Adopt the actor's own HD/SD preference — the JS analogue of
    // the editor's ViewerApp::LoadModel HD-probe. WASM reports HD when
    // any material layer carries a non-zero BLS shaderId (the same test
    // viewer_app.cpp runs on Layer::ShaderType). Running an HD pipeline on
    // SD data mis-blends multi-layer materials, and fetching deps from the
    // wrong overlay pulls the wrong texture set, so the mode has to move
    // the render pipeline and the asset overlay together.
    //
    // Two things make this subtler than "probe, then set".
    //
    // The probe cannot fire for a CASC-resolved model, and that is
    // structural rather than a bug to chase. `setHdMode(this._forceHd)`
    // runs before the MDX fetch — it has to, since the mode picks the
    // overlay the MDX itself comes from — so Hive is asked with
    // `context=sd` and returns the SD variant, whose layers are all
    // shaderId 0. The probe then says SD, which is the answer the fetch
    // already assumed. For CASC sources the host's preference (Reforged
    // Graphics) IS the authority, and this is a no-op. Where the probe
    // genuinely decides something is a load-table or local-directory
    // source, whose bytes did not come from a mode-parameterised URL.
    //
    // And by the time there is an actor to probe, the spawn has already
    // Acquired every texture, child model and effect it needs, stamping
    // each slot with the mode live at that instant — AssetManager::Acquire
    // captures `acquireGamma` (a decode policy) and `acquireTier` (which
    // bytes the path resolves to) and makes both part of slot identity.
    // Flipping the mode afterwards leaves those slots stamped for the mode
    // we just left, so the bytes arrive from one overlay and decode under
    // the other's colour-space rule.
    //
    // So on disagreement we start over rather than patch it up. The
    // respawn costs no network and no parse (ModelTemplateManager has the
    // template cached), and the first spawn's needs have not gone out yet
    // — pumpAssetNeeds runs after this — so discarding them costs nothing
    // either. Returns the handle to keep.
    async _reconcileRenderMode(actorHandle, keyPtr, log) {
        const M = this._module;
        if (!this._handle || !actorHandle) return actorHandle;
        // Reforged Graphics pins HD; skip the per-model probe entirely.
        if (this._forceHd) return actorHandle;
        if (!M._wf_actor_preferred_render_mode) return actorHandle; // older wasm
        const wantHd = M._wf_actor_preferred_render_mode(this._handle, actorHandle) === 1;
        if (wantHd === !!this.hdMode) return actorHandle;

        log('render mode: probe says ' + (wantHd ? 'HD' : 'SD') + ' but slots were '
            + 'stamped ' + (this.hdMode ? 'HD' : 'SD') + ' — respawning');
        M._wf_actor_destroy(this._handle, actorHandle);
        // Draining IS discarding: DrainNeeds swaps the queue out, and we
        // simply do not pump the result. Those needs were stamped for the
        // mode we are leaving, and most of them name slots the destroy has
        // just taken with it.
        M._wf_assets_needs_count(this._handle);
        // Not respawned in HD before HD's bundles are in: it would draw nothing.
        if (wantHd) {
            await this._needShaderFamily('hd');
            if (this._disposed) return 0;
        }
        this.setHdMode(wantHd);
        const respawned = M._wf_spawn_unit(this._handle, keyPtr);
        // Not all of them, though — `PrefetchEventAssetsForActor` hands its
        // SPL/UBR/SPN slots to the event-data cache, which holds them for
        // the session, so they survive the actor and their needs went into
        // the batch we just dropped. Nothing would ever ask again: the
        // drain is consumptive and Acquire on a live slot only bumps a
        // refcount. Re-surface everything still without bytes.
        if (M._wf_assets_retry_unloaded) M._wf_assets_retry_unloaded(this._handle);
        if (!respawned) {
            // Keep the mode we just moved to — the pipeline is already on
            // it — but report the load as failed rather than handing back
            // a destroyed handle.
            console.warn('[wf] respawn after render-mode probe failed');
        }
        return respawned;
    }

    // ---- WASM helpers (used by sibling modules) -----------------------

    // Allocates a NUL-terminated UTF-8 buffer. Caller MUST free or the
    // WASM heap fragments fast under the asset pump.
    _cstr(s) {
        const M = this._module;
        const bytes = M.lengthBytesUTF8(s) + 1;
        const p = M._malloc(bytes);
        M.stringToUTF8(s, p, bytes);
        return p;
    }
    _putBytes(path, u8) {
        const M = this._module;
        const pathPtr = this._cstr(path);
        const dataPtr = M._malloc(u8.byteLength);
        M.HEAPU8.set(u8, dataPtr);
        try {
            M._wf_provider_put(this._handle, pathPtr, dataPtr, u8.byteLength);
        } finally {
            M._free(dataPtr);
            M._free(pathPtr);
        }
    }
    // Pre-Legion `.m2` models name their skin profiles positionally,
    // `<stem>00.skin` upward; the header's profile count is the manifest, but
    // it isn't known until the base file is parsed, so try a small fixed range
    // and push whatever resolves. Keyed by the exact basename the parser's file
    // system requests (relative to the model, which in the browser has no
    // directory component). Legion+ models name skins by fileDataID in SFID and
    // need a listfile the browser cannot resolve — those still won't render.
    async _prefetchM2Skins(mdxKey, pathSolver, log) {
        const dot = mdxKey.lastIndexOf('.');
        const stem = dot >= 0 ? mdxKey.slice(0, dot) : mdxKey;
        for (let i = 0; i < 4; ++i) {
            const skinName = stem + String(i).padStart(2, '0') + '.skin';
            let cands = await Promise.resolve(pathSolver(skinName));
            if (!cands) continue;
            if (!Array.isArray(cands)) cands = [cands];
            for (const url of cands) {
                if (!url) continue;
                try {
                    const r = await fetch(url, this._fetchInit());
                    if (!r.ok) continue;
                    this._putBytes(skinName, new Uint8Array(await r.arrayBuffer()));
                    log('load: m2 skin ' + skinName);
                    break;
                } catch (_) { /* try next candidate */ }
            }
        }
    }
    _setPe1Base(p) {
        const M = this._module;
        const pathPtr = this._cstr(p);
        try {
            M._wf_set_pe1_base(this._handle, pathPtr);
        } finally {
            M._free(pathPtr);
        }
    }
    // The engine's creation counters at a named moment of the boot, for the
    // boot gate. Absent on a wasm without wf_boot_stat.
    _snapshotBootStats(label) {
        const M = this._module;
        if (!M || !M._wf_boot_stat) return;
        if (!this.bootStats) this.bootStats = {};
        const s = (i) => M._wf_boot_stat(this._handle, i);
        this.bootStats[label] = {
            shaderModules: s(0), renderPipelines: s(1),
            shaderMs: s(2) / 1000, pipelineMs: s(3) / 1000, inflatedBytes: s(4),
        };
    }

    // Surfaces the C++ what() string instead of Emscripten's `{excPtr:…}`.
    _lastErr() {
        if (!this._module || !this._module._wf_last_error) return '<no module>';
        const ptr = this._module._wf_last_error();
        return ptr ? this._module.UTF8ToString(ptr) : '<empty>';
    }

    // ---- canvas / camera input ----------------------------------------

    _onResize() {
        if (!this._handle) return;
        const { w, h } = this._computeBackingSize();
        if (w === this.canvas.width && h === this.canvas.height) return;
        this.canvas.width = w;
        this.canvas.height = h;
        this._module._wf_resize(this._handle, w, h);
    }

    // CSS box × backingPixelRatio.
    _computeBackingSize() {
        const dpr = this.backingPixelRatio || 1;
        const cssW = this.canvas.clientWidth || this.canvas.width || 800;
        const cssH = this.canvas.clientHeight || this.canvas.height || 600;
        return {
            w: Math.max(1, Math.floor(cssW * dpr)),
            h: Math.max(1, Math.floor(cssH * dpr)),
        };
    }

    _installCameraControls() {
        const c = this.canvas;
        // Focusable + no touch-pan so wheel/gesture captures don't scroll
        // or bounce-zoom the host page on a phone.
        c.style.touchAction = 'none';
        c.tabIndex = 0;

        // Live pointers, in down order. A mouse contributes exactly one; a
        // touchscreen contributes one per finger, which is what separates
        // one-finger orbit from two-finger pan/pinch.
        const pointers = new Map();
        let dragging = 0;    // 0=none, 1=rotate, 2=pan
        let lastX = 0, lastY = 0;
        // Two-finger gesture state: centroid + spread at the last move.
        let gestureX = 0, gestureY = 0, gestureSpan = 0;
        let lastTapMs = 0;

        const touches = () => [...pointers.values()];
        const centroid = (pts) => {
            let x = 0, y = 0;
            for (const p of pts) { x += p.x; y += p.y; }
            return { x: x / pts.length, y: y / pts.length };
        };
        const span = (pts) => Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
        // Seed the gesture baseline so the first move after a finger goes
        // down or up measures against the new configuration, not the old.
        const armGesture = () => {
            const pts = touches();
            if (pts.length < 2) return;
            const cen = centroid(pts);
            gestureX = cen.x; gestureY = cen.y;
            gestureSpan = span(pts);
        };

        c.addEventListener('pointerdown', (e) => {
            c.setPointerCapture(e.pointerId);
            pointers.set(e.pointerId, { x: e.clientX, y: e.clientY, type: e.pointerType });
            if (pointers.size === 1) {
                // Mouse: left orbits, every other button pans (matching the
                // desktop viewer). Touch: a lone finger orbits.
                dragging = (e.pointerType !== 'mouse' || e.button === 0) ? 1 : 2;
                lastX = e.clientX; lastY = e.clientY;
            } else {
                dragging = 0; // two-finger gesture takes over from here
                armGesture();
            }
            e.preventDefault();
        });

        c.addEventListener('pointermove', (e) => {
            if (!this._handle) return;
            const p = pointers.get(e.pointerId);
            if (!p) return;
            p.x = e.clientX; p.y = e.clientY;

            if (pointers.size >= 2) {
                // Pinch to zoom, slide to pan — both read off the same two
                // fingers, so a diagonal gesture does a bit of each.
                const pts = touches().slice(0, 2);
                const cen = centroid(pts);
                const sp = span(pts);
                // Ignore sub-pixel jitter; a stationary pinch shouldn't drift.
                if (gestureSpan > 0 && sp > 0 && Math.abs(sp - gestureSpan) > 0.5) {
                    this.zoomScale(sp / gestureSpan);
                }
                const dx = cen.x - gestureX;
                const dy = cen.y - gestureY;
                if (dx || dy) {
                    this._module._wf_camera_pan(this._handle, -Math.round(dx), Math.round(dy));
                }
                gestureX = cen.x; gestureY = cen.y; gestureSpan = sp;
                e.preventDefault();
                return;
            }

            if (!dragging) return;
            const dx = e.clientX - lastX;
            const dy = e.clientY - lastY;
            lastX = e.clientX; lastY = e.clientY;
            if (dragging === 1) this._module._wf_camera_rotate(this._handle, dx, dy);
            // Negate dx for grab-and-slide pan; +dy is already down-on-screen.
            else                this._module._wf_camera_pan(this._handle, -dx, dy);
        });

        const endDrag = (e) => {
            pointers.delete(e.pointerId);
            try { c.releasePointerCapture(e.pointerId); } catch (_) {}
            if (pointers.size >= 2) {
                armGesture(); // dropped to a different pair — rebaseline
            } else if (pointers.size === 1) {
                // Lifting one of two fingers hands control back to orbit,
                // starting from where the remaining finger actually is.
                const [only] = touches();
                lastX = only.x; lastY = only.y;
                dragging = 1;
                gestureSpan = 0;
            } else {
                dragging = 0;
                gestureSpan = 0;
            }
        };
        c.addEventListener('pointerup',     endDrag);
        c.addEventListener('pointercancel', endDrag);
        // NB: no pointerleave handler. With pointer capture the pointer never
        // truly leaves, and a touch that grazes the canvas edge fires it —
        // which used to drop the drag mid-gesture.

        // Wheel zoom — 16 detents/notch, scroll-up zooms in.
        const ZOOM_STEPS_PER_NOTCH = 16;
        c.addEventListener('wheel', (e) => {
            if (!this._handle) return;
            e.preventDefault();
            const notches = Math.max(1, Math.round(Math.abs(e.deltaY) / 100));
            const steps = -Math.sign(e.deltaY) * notches * ZOOM_STEPS_PER_NOTCH;
            this._module._wf_camera_zoom(this._handle, steps);
        }, { passive: false });

        c.addEventListener('dblclick', () => {
            if (this._handle) this._module._wf_camera_reset(this._handle);
        });
        // Double-tap resets too — a touchscreen synthesises dblclick only
        // erratically, and it's the one recovery gesture worth having when
        // a pinch has flung the camera somewhere useless.
        c.addEventListener('pointerup', (e) => {
            if (e.pointerType === 'mouse' || pointers.size) return;
            const now = e.timeStamp || performance.now();
            if (now - lastTapMs < 300 && this._handle) {
                this._module._wf_camera_reset(this._handle);
                lastTapMs = 0;
            } else {
                lastTapMs = now;
            }
        });
        // Suppress context menu — interrupts right-drag pan, and a long
        // press on a touchscreen would otherwise pop it mid-gesture.
        c.addEventListener('contextmenu', (e) => e.preventDefault());
    }
}
