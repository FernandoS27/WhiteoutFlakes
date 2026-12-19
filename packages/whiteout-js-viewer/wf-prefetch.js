// The files the engine reads besides a model's: the shader bundles, which
// wf_init reads, and the engine's Warcraft III files (the DNC unit, the IBL
// probes, the event-data SLKs, the replaceable trees), which it reads only
// once a model is there. They go into FetchContentProvider via
// _wf_provider_put.

import { FILES, SHADER_FAMILIES } from './wf-build.js';

// The engine's Warcraft III files come in groups, each put into the provider
// whole once its requests have settled, so the engine never reads half of
// one; then wf_engine_data_changed tells the engine, with the group's bit.
export const ENGINE_GROUPS = { dnc: 1, ibl: 2, events: 4, trees: 8 };

// Their layer, whatever model is shown: Warcraft III's base, which holds every
// one of them (Hive's `_hd.w3mod` tree has none; measured 2026-12-19).
const BASE_LAYER = { hd: false, game: 'wc3' };

// The IBL probes of each IblMode (0 Portrait, 1 DayNight, 2 Dungeon, 3
// Sunset; RenderPipeline::ApplyIblMode). Mode-agnostic files that live in one
// layer, so they skip the mode-derived direct URL and resolve through
// /casc-contents/ only.
const PORTRAIT_PROBE = 'Environment/EnvironmentMap/Portraits/PortraitDefault_IBL.dds';
const IBL_PROBES = [
    [PORTRAIT_PROBE],
    ['Environment/EnvironmentMap/LordaeronSummer/Day_IBL.dds',
     'Environment/EnvironmentMap/LordaeronSummer/Night_IBL.dds'],
    ['Environment/EnvironmentMap/Dungeon/Night_IBL.dds'],
    ['Environment/EnvironmentMap/Northrend/Sunset_IBL.dds'],
];

// DNC rig — the directional sun + ambient for BOTH pipelines.
//
// DncService pins its catalog path to a mod layer before asking the provider
// (`war3.w3mod:` in SD, `war3.w3mod:_hd.w3mod:` in HD — dnc_service.cpp's
// ReacquireAsset), so the provider must be keyed WITH the mount or the lookup
// misses and the scene loses its light entirely. The two layers are different
// files with different curves (HD ambientIntensity 0 vs SD 0.3), and the
// renderer switches between them with the render mode, so both are fetched.
const DNC_UNIT = 'Environment/DNC/DNCLordaeron/DNCLordaeronUnit/DNCLordaeronUnit.mdl';
const DNC_VARIANTS = [
    { context: 'sd', mount: 'war3.w3mod:' },
    { context: 'hd', mount: 'war3.w3mod:_hd.w3mod:' },
];

const GROUP_FILES = {
    // Replaceable tree textures (IDs 31-36), and the table naming the cliff
    // texture (ID 11). The renderer's ReplaceableTextureManager resolves
    // these via ContentProvider::Request (synchronous, not the AssetManager
    // needs pump that JS drains), so they have to be pre-pushed or every
    // tree-textured weapon / club shows up with the white stub. Paths from
    // src/io/replaceable_paths.cpp.
    trees: [
        'ReplaceableTextures/LordaeronTree/LordaeronSummerTree.blp',
        'ReplaceableTextures/AshenvaleTree/AshenTree.blp',
        'ReplaceableTextures/BarrensTree/BarrensTree.blp',
        'ReplaceableTextures/NorthrendTree/NorthTree.blp',
        'ReplaceableTextures/Mushroom/MushroomTree.blp',
        'ReplaceableTextures/RuinsTree/RuinsTree.blp',
        'TerrainArt/CliffTypes.slk',
    ],
    // Event-data SLKs — SPN/SPL/UBR resolution + SndEntry lookups
    // (src/io/event_data.cpp).
    events: [
        'Splats/SpawnData.slk',
        'Splats/SplatData.slk',
        'Splats/UberSplatData.slk',
        'UI/SoundInfo/DialogueCreepsBase.slk',
        'UI/SoundInfo/DialogueDemonBase.slk',
        'UI/SoundInfo/DialogueHumanBase.slk',
        'UI/SoundInfo/DialogueNagaBase.slk',
        'UI/SoundInfo/DialogueNightElfBase.slk',
        'UI/SoundInfo/DialogueOrcBase.slk',
        'UI/SoundInfo/DialogueUndeadBase.slk',
        'UI/SoundInfo/SoundAssetCombat.slk',
        'UI/SoundInfo/UnitAckSounds.slk',
        'UI/SoundInfo/UnitCombatSounds.slk',
        'UI/SoundInfo/UISounds.slk',
        'UI/SoundInfo/AmbienceSounds.slk',
        'UI/SoundInfo/AnimSounds.slk',
        'UI/SoundInfo/AbilitySounds.slk',
        'UI/SoundInfo/DialogSounds.slk',
        'UI/SoundInfo/AmbientMusic.slk',
        'UI/SoundInfo/Music.slk',
        'UI/SoundInfo/CinematicSounds.slk',
    ],
};

// One boot phase's progress, `{ phase, loaded, total, done }`, told to every
// listener. A listener that joins late hears the state at once, and `loaded`
// only grows.
export class PhaseProgress {
    constructor(phase, total = 0) {
        this.state = { phase, loaded: 0, total, done: false };
        this._listeners = new Set();
    }
    listen(fn) {
        this._listeners.add(fn);
        fn({ ...this.state });
        return () => this._listeners.delete(fn);
    }
    add(n) { this._set({ loaded: this.state.loaded + n }); }
    finish() { this._set({ done: true }); }
    _set(patch) {
        if (this.state.done) return;
        Object.assign(this.state, patch);
        for (const fn of this._listeners) fn({ ...this.state });
    }
}

// A file of the package with its build hash as `?v=`, so a browser may keep
// it until it changes; `cacheBust` (development) puts a timestamp there
// instead. The caller passes a literal `new URL('./x', import.meta.url)` where
// it can, which is what lets a bundler see the file.
export function packageUrl(url, rel, cacheBust = false) {
    if (cacheBust) url.searchParams.set('t', String(Date.now()));
    else if (FILES[rel]) url.searchParams.set('v', FILES[rel].hash);
    return url.href;
}

export function putFiles(viewer, files) {
    const M = viewer._module;
    for (const [path, u8] of files) {
        const pathPtr = viewer._cstr(path);
        const dataPtr = M._malloc(u8.byteLength);
        M.HEAPU8.set(u8, dataPtr);
        try {
            M._wf_provider_put(viewer._handle, pathPtr, dataPtr, u8.byteLength);
        } finally {
            M._free(dataPtr);
            M._free(pathPtr);
        }
    }
}

async function fetchResult(url, signal, priority = 'auto') {
    try {
        const r = await fetch(url, { signal, priority });
        if (!r.ok) return null;
        return { bytes: new Uint8Array(await r.arrayBuffer()), finalUrl: r.url };
    } catch (_) { return null; }
}

function extOf(s) {
    const dot = s.lastIndexOf('.');
    return dot >= 0 ? s.slice(dot).toLowerCase() : '';
}

// If Hive served e.g. foo.dds for our foo.blp request, store under
// the served ext so FetchContentProvider's alt-ext walk hits and the
// renderer parses with the right decoder.
function pathWithServedExt(originalPath, finalUrl) {
    let servedExt = extOf(originalPath);
    try {
        const finalPath = new URL(finalUrl).pathname.toLowerCase();
        const ext = extOf(finalPath);
        if (ext) servedExt = ext;
    } catch (_) { /* opaque URL — keep original */ }
    const dot = originalPath.lastIndexOf('.');
    return (dot >= 0 ? originalPath.slice(0, dot) : originalPath) + servedExt;
}

// The browser keeps the engine files 30 days in Cache Storage `wf-engine-1`,
// so a repeat visit asks the network for none of them. They still come only
// from the URLs the host points at, which key the entries. null where there
// is no Cache Storage (outside a secure context) or it refuses.
const ENGINE_CACHE_MS = 30 * 24 * 3600 * 1000;
let engineCache = null;
function openEngineCache() {
    if (!engineCache) {
        engineCache = globalThis.caches
            ? caches.open('wf-engine-1').catch(() => null) : Promise.resolve(null);
    }
    return engineCache;
}

// One engine file: from `cache` when it holds a fresh copy, else from the
// first of `urls` that serves it, then kept under the last (the
// /casc-contents/ form, which names the file whatever the fast path did).
async function fetchEngineFile(cache, urls, signal, priority) {
    const key = urls[urls.length - 1];
    if (cache) {
        try {
            const hit = await cache.match(key);
            if (hit && Date.now() - Number(hit.headers.get('x-wf-stored-at')) < ENGINE_CACHE_MS) {
                return { bytes: new Uint8Array(await hit.arrayBuffer()),
                         finalUrl: hit.headers.get('x-wf-final-url') || key };
            }
        } catch (_) { /* fall through to the network */ }
    }
    for (const url of urls) {
        const res = await fetchResult(url, signal, priority);
        if (!res) continue;
        if (cache) {
            const headers = { 'x-wf-stored-at': String(Date.now()), 'x-wf-final-url': res.finalUrl };
            cache.put(key, new Response(res.bytes, { headers })).catch(() => {});
        }
        return res;
    }
    return null;
}

// The files `fetchEngineGroup` asks for: `ibl` holds the probes of
// `iblMode`.
export function engineFileCount(groups, iblMode = 1) {
    return groups.reduce((n, g) => n + (g === 'dnc' ? DNC_VARIANTS.length
        : g === 'ibl' ? (IBL_PROBES[iblMode] || []).length : GROUP_FILES[g].length), 0);
}

// Engine group `name` as `[path, bytes]` for putFiles, once every request has
// settled; a file that failed is left out. Needs no module.
//
// Every file resolves through the shared Hive chain, so it gets the same
// direct-URL fast path the asset pump does. (A `viewer.engineAssetRoot ||
// './'` probe used to come first; nothing ever set it, so it could only 404,
// up to 1.5 s per file. A local mirror would come back as an explicit prefix
// a host sets.)
export async function fetchEngineGroup(viewer, name,
                                       { signal, priority, iblMode = 1, cache = true, progress }) {
    const store = cache ? await openEngineCache() : null;
    const files = [];
    const one = async (urls, path) => {
        const res = await fetchEngineFile(store, urls, signal, priority);
        if (progress) progress.add(1);
        if (res) files.push([pathWithServedExt(path, res.finalUrl), res.bytes]);
        else if (!signal.aborted) console.warn('[wf] prefetch FAIL ' + path);
        return !!res;
    };
    if (name === 'dnc') {
        // Both DNC layers, each stored under the mod-pinned key DncService
        // asks for. `context` selects the layer server-side; the request path
        // keeps the plain `war3.w3mod:` mount either way.
        await Promise.all(DNC_VARIANTS.map(({ context, mount }) => one(
            [viewer.cascUrl('war3.w3mod:' + DNC_UNIT, false, BASE_LAYER) + '&context=' + context],
            mount + DNC_UNIT)));
    } else if (name === 'ibl') {
        const probe = (p) => one([viewer.cascUrl(p, false, BASE_LAYER)], p);
        const got = await Promise.all((IBL_PROBES[iblMode] || []).map(probe));
        // DayNight falls back to the portrait probe when one of its own is missing.
        if (iblMode === 1 && got.includes(false)) await probe(PORTRAIT_PROBE);
    } else {
        await Promise.all(GROUP_FILES[name].map((p) =>
            one(viewer.cascCandidates(p, { withContext: false, ...BASE_LAYER }), p)));
    }
    return files;
}

// The shader families init() waits for: the fullscreen passes and SD's. The
// rest (`hd`, `crystal`, `fx`) come after, when something needs them or in
// the background (wf-viewer.js, _shaderFamily).
export const BOOT_FAMILIES = ['core', 'sd'];

// The bundles of `families`, as `[path, literal URL]`.
export function familyBundles(families) {
    return families.flatMap((name) => SHADER_FAMILIES[name] || []);
}

// The bundles of `families`, as `[path, bytes]`, and whether every one came.
// `path` doubles as the key the BLS cache queries through the wasm provider,
// while the URL is module-relative so the package keeps working when mounted
// under any subpath (e.g. /whiteout-js-viewer/).
export async function fetchShaders(families, { signal, cacheBust, progress, priority }) {
    const bundles = familyBundles(families);
    const files = await Promise.all(bundles.map(async ([path, literal]) => {
        const url = packageUrl(new URL(literal), path, cacheBust);
        const res = await fetchResult(url, signal, priority);
        if (progress) progress.add(1);
        if (!res) {
            if (!signal.aborted) console.warn('[wf] prefetch FAIL ' + path);
            return null;
        }
        return [path, res.bytes];
    }));
    if (progress) progress.finish();
    const got = files.filter(Boolean);
    return { files: got, complete: got.length === bundles.length };
}
