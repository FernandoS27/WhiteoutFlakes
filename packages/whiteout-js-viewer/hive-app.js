// UI shell that imitates hiveworkshop.com's "View in 3D" panel on top of
// WhiteoutViewer. Owns directory picking, sidebar population, and the
// pathSolver chain (local index → Hive direct asset → /casc-contents/).

import { WhiteoutViewer, TEAM_COLORS, debugViewsFor,
         EFFECT_EXTENSIONS, MODEL_EXTENSIONS, isModelPath } from './wf-viewer.js';
import { WebAudioBridge } from './web-audio.js';
import { buildOverrideMap, tableModels, isAbsoluteUrl } from './load-table.js';

// Standalone corn effects are listed alongside models — the viewer spawns them
// through their own path (see isEffectPath), so a row is a row as far as the
// sidebar is concerned.
const LISTABLE = [...MODEL_EXTENSIONS, ...EFFECT_EXTENSIONS];

// The viewer's boot phases the progress bar follows (WhiteoutViewer.onProgress):
// the ones init() waits for.
const BOOT_PHASES = ['device', 'core', 'shaders'];

// Extension off, whatever it was. Beats a fixed alternation now that the list
// of openable formats is a shared constant.
function stripExt(name) {
    const dot = name.lastIndexOf('.');
    return dot > 0 ? name.slice(0, dot) : name;
}

const DIALOGUE_SET = /\.(?:animset(?:_ingame)?|fxe|wfd(?:\.json)?)$/i;
const FACE_RIG = /\.(?:facefx(?:_ingame)?|fxa|wfd(?:\.json)?)$/i;

function facePathName(path) {
    return path.toLowerCase().replaceAll('\\', '/').split('/').pop()
        .replace(/\.(?:facefx(?:_ingame)?|animset(?:_ingame)?|fxa|fxe|wfd(?:\.json)?|mdx|mdl|m3)$/, '')
        .replace(/\.(?:sd|hd)$/, '').replace(/_portrait$/, '');
}

// `els` carries the DOM nodes HiveApp drives. `canvas` is required;
// every other slot is optional — if a host omits it, the corresponding
// UI feature is simply disabled (no model list, no FPS readout, etc.).
// `options` carries non-DOM behaviour toggles.
export class HiveApp {
    constructor(els = {}, options = {}) {
        if (!els.canvas) throw new Error('HiveApp: els.canvas is required');
        this.canvas       = els.canvas;
        this.modelList    = els.modelList    || null;
        this.animList     = els.animList     || null;
        this.cameraList   = els.cameraList   || null;
        this.faceControls = els.faceControls || null;
        this._facePlayRequest = 0;
        this.teamSwatches = els.teamSwatches || null;
        this.bgSwatches   = els.bgSwatches   || null;
        this.bgPicker     = els.bgPicker     || null;
        this.openDirBtn   = els.openDirBtn   || null;
        this.dirInput     = els.dirInput     || null;
        // Optional `Open model…` affordance — picks model files themselves
        // rather than a tree, and loads the first one straight away. The only
        // way in for a format Hive's CASC does not carry (a StarCraft II
        // `.m3`); picking its textures in the same dialog is what gives them
        // a chance to resolve.
        this.openModelBtn = els.openModelBtn || null;
        this.modelInput   = els.modelInput   || null;
        // Optional `Load JSON…` affordance — triggers loadFromTable() on a
        // user-picked file matching the load-table schema (see load-table.js).
        this.loadJsonBtn  = els.loadJsonBtn  || null;
        this.jsonInput    = els.jsonInput    || null;
        this.camReset     = els.camReset     || null;
        // On-screen zoom, for touch hosts: a phone has no scroll wheel, and
        // a pinch needs two fingers the user may not have free.
        this.zoomInBtn    = els.zoomInBtn    || null;
        this.zoomOutBtn   = els.zoomOutBtn   || null;
        this.closeBtn     = els.closeBtn     || null;
        this.progress     = els.progress     || null;
        this.volSlider    = els.volSlider    || null;
        this.lightingSel  = els.lightingSel  || null;
        this.debugVisSel  = els.debugVisSel  || null;
        this.gridToggle   = els.gridToggle   || null;
        this.dayNightToggle = els.dayNightToggle || null;
        this.todSlider    = els.todSlider    || null;
        this.reforgedToggle = els.reforgedToggle || null;
        this.fpsReadout   = els.fpsReadout   || null;
        this.emptyModels  = this.modelList ? this.modelList.querySelector('.empty') : null;
        if (this.progress) {
            this.progress.setAttribute('role', 'progressbar');
            this.progress.setAttribute('aria-label', 'Loading');
            this.progress.setAttribute('aria-valuemin', '0');
            this.progress.setAttribute('aria-valuemax', '100');
        }
        this._bootParts = {};
        this._barPct = 0;

        // `initialModel`: a path (or `{ name, path }` / `{ name, url }`) to
        // open at start(), downloading alongside the viewer's boot.
        const first = options.initialModel;
        this.initialModel = typeof first === 'string' && first
            ? { name: first.split('/').pop(), path: first }
            : (first && typeof first === 'object' ? first : null);

        // `null` disables service-worker registration entirely (e.g. for
        // hosts embedding HiveApp inside an existing SW-managed page).
        this.serviceWorkerUrl = options.serviceWorkerUrl !== undefined
            ? options.serviceWorkerUrl
            : './sw.js';

        // Last-mile URL rewriter applied to every URL that flows out of
        // _resolve and to the src passed to viewer.load. Hosts use it to
        // bounce cross-origin/auth-gated URLs through a same-origin
        // proxy (e.g. mapping beta2.hiveworkshop.com -> /hive-proxy/).
        // Returning a falsy value leaves the URL untouched.
        this.urlRewriter = typeof options.urlRewriter === 'function'
            ? options.urlRewriter
            : null;

        // HD initialisation:
        //   1. Host option `forceHd: true` wins (programmatic embeds).
        //   2. Otherwise read the page URL's `?forceHD=1` query (or `=true`).
        //      Case-insensitive so a typo-tolerant `forcehd=1` also works.
        // The flag flows into WhiteoutViewer's `hdMode` at construction,
        // which makes every Hive fetch resolve against the `_hd.w3mod`
        // overlay and primes the WASM renderer in HD before the first spawn.
        this.forceHd = false;
        if (options.forceHd === true) {
            this.forceHd = true;
        } else if (typeof window !== 'undefined' && window.location && window.location.search) {
            const params = new URLSearchParams(window.location.search);
            const raw = params.get('forceHD') ?? params.get('forcehd');
            if (raw === '1' || (raw && raw.toLowerCase() === 'true')) {
                this.forceHd = true;
            }
        }

        this.viewer = null;
        // Keyed by both full relative path and basename — dependency
        // lookups may use either shape.
        this.index = new Map();
        // Override map sourced from a load-table JSON; null when none is
        // active. Consulted before this.index in _resolve so an active
        // table beats a stale local directory pick.
        this._overrides = null;
        this.models = [];
        this.currentModel = null;
        this.currentInstance = null;
        this.currentTeamColor = 0;
        this._objectUrls = [];
    }

    async start() {
        // Register before init so first-load fetches go through the cache.
        // Don't await: blocking on claim() would just delay viewer init.
        if (this.serviceWorkerUrl && 'serviceWorker' in navigator) {
            // updateViaCache:'none' makes the browser bypass the HTTP cache
            // when fetching sw.js — without it a stale-but-still-valid
            // entry can keep an old worker installed across reloads.
            navigator.serviceWorker
                .register(this.serviceWorkerUrl, { updateViaCache: 'none' })
                .then(reg => reg.update().catch(() => {}))
                .catch((e) => {
                    console.warn('[hive] SW registration failed:', e);
                });
        }
        // Everything below may run before the engine exists: the viewer keeps
        // what needs it until init() is done, and the first model downloads
        // alongside the boot.
        this.viewer = new WhiteoutViewer(this.canvas, { forceHd: this.forceHd });
        this._booting = true;
        this._bootInBar = true;
        this.viewer.onProgress = (e) => this._onViewerProgress(e);
        this._updateProgress();
        const booted = this.viewer.init();
        this.viewer.setFetchHooks({
            start: () => this._bump(+1),
            end:   () => this._bump(-1),
        });
        // Matches the first chip in the Background list.
        this.viewer.setBackground(0x3e, 0x3e, 0x3e);
        // Guarded here, not only inside _setActiveChip: the argument is
        // evaluated first, so an omitted `bgSwatches` threw before the
        // helper's own null check could run — and threw out of start()
        // before the path solver below was installed, so nothing loaded.
        this._setActiveChip(this.bgSwatches,
            this.bgSwatches ? this.bgSwatches.firstElementChild : null);

        // Persistent solver — covers deps the renderer surfaces lazily
        // (corn-fx textures, child models) after load() returned.
        this.viewer.setPathSolver((name) => this._resolve(name));

        // Routes wfWebAudioPlay* EM_JS calls to the browser's AudioContext.
        // Gated on first user gesture by browser autoplay policy.
        this.audio = new WebAudioBridge((name) => this._resolve(name));
        this.audio.install();

        this._wireTeamSwatches();
        this._wireBgSwatches();
        this._wireUi();

        if (this.initialModel) this._selectModel(this.initialModel, null);
        try {
            await booted;
        } finally {
            this._booting = false;
            this._updateProgress();
        }
    }

    // Boot's share of the bar: the device, the core and the shader bundles,
    // a third each.
    _onViewerProgress(e) {
        // One more unit while the browser compiles a model's pipelines: its
        // files may all be in, and it still draws nothing.
        if (e.phase === 'pipelines') {
            if (e.done === !this._compiling) return;
            this._compiling = !e.done;
            this._bump(e.done ? -1 : +1);
            return;
        }
        if (!this._booting || !BOOT_PHASES.includes(e.phase)) return;
        const f = e.done ? 1 : (e.total > 0 ? Math.min(1, e.loaded / e.total) : 0);
        this._bootParts[e.phase] = Math.max(this._bootParts[e.phase] || 0, f);
        this._updateProgress();
    }

    _wireUi() {
        this._wireFaces();
        if (this.openDirBtn) {
            this.openDirBtn.addEventListener('click', () => this._pickDirectory());
        }
        if (this.dirInput) {
            this.dirInput.addEventListener('change',
                (e) => this._adoptFileList(e.target.files));
        }
        if (this.openModelBtn) {
            this.openModelBtn.addEventListener('click', () => {
                if (this.modelInput) this.modelInput.click();
            });
        }
        if (this.modelInput) {
            this.modelInput.addEventListener('change', (e) => {
                this._adoptModelFiles(e.target.files);
                // Reset so re-picking the same file fires `change` again.
                e.target.value = '';
            });
        }
        if (this.loadJsonBtn) {
            this.loadJsonBtn.addEventListener('click', () => {
                if (this.jsonInput) this.jsonInput.click();
            });
        }
        if (this.jsonInput) {
            this.jsonInput.addEventListener('change', (e) => {
                const f = e.target.files && e.target.files[0];
                if (f) this._adoptJsonFile(f);
                // Reset so re-picking the same file fires `change` again.
                e.target.value = '';
            });
        }
        if (this.camReset) {
            this.camReset.addEventListener('click', (e) => {
                e.preventDefault();
                // -1 = clear preset slot, fall back to orbital free-camera.
                if (this.currentInstance) this.currentInstance.activateCameraPreset(-1);
                else this.viewer.resetCamera();
                this._setActiveChip(this.cameraList, this.camReset);
            });
        }
        // One wheel notch is 16 steps in WhiteoutViewer's wheel handler;
        // match it so a button press and a scroll click feel the same.
        const ZOOM_BUTTON_STEPS = 16;
        if (this.zoomInBtn) {
            this.zoomInBtn.addEventListener('click',
                () => this.viewer && this.viewer.zoomBy(ZOOM_BUTTON_STEPS));
        }
        if (this.zoomOutBtn) {
            this.zoomOutBtn.addEventListener('click',
                () => this.viewer && this.viewer.zoomBy(-ZOOM_BUTTON_STEPS));
        }
        if (this.closeBtn) {
            // Symbolic — no parent modal in the standalone page.
            this.closeBtn.addEventListener('click', () => {});
        }
        if (this.volSlider) {
            const apply = () => {
                const v = (Number(this.volSlider.value) || 0) / 100;
                if (this.audio) this.audio.setVolume(v);
            };
            this.volSlider.addEventListener('input', apply);
            apply();
        }
        if (this.lightingSel) {
            const apply = () =>
                this.viewer.setLightingMode(Number(this.lightingSel.value) | 0);
            this.lightingSel.addEventListener('change', apply);
            apply();
        }
        if (this.debugVisSel) {
            // Filled per model — see _fillDebugViews — and refilled whenever
            // the list is opened, since a model's material table lands a few
            // frames after its spawn.
            this._fillDebugViews();
            this.debugVisSel.addEventListener('focus', () => this._fillDebugViews());
            this.debugVisSel.addEventListener('mousedown', () => this._fillDebugViews());
            this.debugVisSel.addEventListener('change', () =>
                this.viewer.setDebugView(Number(this.debugVisSel.value) | 0));
        }
        if (this.gridToggle) {
            const apply = () => this.viewer.setShowGrid(this.gridToggle.checked);
            this.gridToggle.addEventListener('change', apply);
            apply();
        }
        // "Reforged Graphics" — force the HD pipeline regardless of the model's
        // detected SD/HD preference, then reload the current model so its deps
        // re-fetch under the new (HD vs auto) asset overlay.
        if (this.reforgedToggle) {
            this.reforgedToggle.checked = this.forceHd;
            this.reforgedToggle.addEventListener('change', () => {
                this.forceHd = this.reforgedToggle.checked;
                this.viewer.setForceHd(this.forceHd);
                if (this._currentModelM)
                    this._selectModel(this._currentModelM, this._currentModelRow);
            });
        }
        // Day-night cycle: the checkbox runs the 60 s animation; the slider
        // sets time-of-day manually (and seeds the animation's start point).
        // The Day/Night IBL probe set is the default (matching the engine's
        // RenderSettings and the editor) so HD reflections track the DNC
        // sun whether or not the cycle is animating.
        this.viewer.setIblMode(1);
        if (this.todSlider) {
            this.todSlider.addEventListener('input', () => {
                this.viewer.setTimeOfDay(Number(this.todSlider.value));
            });
            this.viewer.setTimeOfDay(Number(this.todSlider.value));
        }
        if (this.dayNightToggle) {
            // The checkbox only runs the animation. The probe set stays on
            // Day/Night (set once above) the way the editor keeps it an
            // independent setting — swapping to the portrait studio probe
            // whenever the cycle paused made a still frame light differently
            // from the same time-of-day mid-cycle.
            const apply = () => this.viewer.setDayNightAnimate(this.dayNightToggle.checked);
            this.dayNightToggle.addEventListener('change', apply);
            apply();
            // While animating, mirror the engine's advancing TOD onto the
            // slider so the handle tracks the cycle.
            if (this.todSlider) {
                setInterval(() => {
                    if (this.dayNightToggle.checked && this.viewer)
                        this.todSlider.value = String(this.viewer.getTimeOfDay());
                }, 200);
            }
        }
        if (this.fpsReadout) {
            // 2 Hz — the dt EMA is already smooth.
            setInterval(() => {
                if (!this.viewer) return;
                const fps = this.viewer.getFps();
                this.fpsReadout.textContent = fps > 0 ? fps.toFixed(0) : '—';
                if (this.viewer.adapterInfo) {
                    this.fpsReadout.title = 'GPU: ' + this.viewer.adapterInfo +
                        (this.viewer.integratedGpu ? ' (integrated: bloom and AO off)' : '');
                }
            }, 500);
        }
    }

    // Progress bar — _bump(+1) on dep queued, _bump(-1) on resolved.
    // New deps surfacing mid-load grow the denominator.
    _bump(delta) {
        if (delta > 0) {
            this._started   = (this._started   || 0) + delta;
            this._inflight  = (this._inflight  || 0) + delta;
        } else {
            const sub = -delta;
            this._completed = (this._completed || 0) + sub;
            this._inflight  = Math.max(0, (this._inflight || 0) - sub);
        }
        this._updateProgress();
    }
    // While the viewer boots, the boot is one more unit of the bar, filled
    // by _onViewerProgress; it stays counted, full, until the bar empties.
    // The bar never moves back: a file surfacing mid-load holds it still.
    _updateProgress() {
        if (!this.progress) return;
        if (this._booting || this._inflight > 0) {
            this.progress.classList.add('active');
            this.progress.classList.add('determinate');
            const boot = this._bootInBar ? 1 : 0;
            const bootDone = this._booting
                ? BOOT_PHASES.reduce((s, p) => s + (this._bootParts[p] || 0), 0) / BOOT_PHASES.length
                : boot;
            const total = (this._started || 0) + boot || 1;
            const pct = Math.max(this._barPct,
                                 Math.min(100, (((this._completed || 0) + bootDone) / total) * 100));
            this._barPct = pct;
            this.progress.style.setProperty('--pct', pct.toFixed(2) + '%');
            this.progress.setAttribute('aria-valuenow', String(Math.round(pct)));
        } else {
            this.progress.classList.remove('active');
            // Defer reset until the fade-out finishes, otherwise the
            // bar snaps to 0 before disappearing.
            setTimeout(() => {
                if (this._inflight === 0 && !this._booting) {
                    this.progress.classList.remove('determinate');
                    this.progress.style.removeProperty('--pct');
                    this.progress.removeAttribute('aria-valuenow');
                    this._started = 0;
                    this._completed = 0;
                    this._barPct = 0;
                    this._bootInBar = false;
                }
            }, 220);
        }
    }
    _addInflight(n = 1) { this._bump(+n); }
    _subInflight(n = 1) { this._bump(-n); }

    // Hive's CSS uses `.active`, not `.selected`.
    _setActiveChip(container, target) {
        if (!container) return;
        for (const el of container.querySelectorAll('.active'))
            el.classList.remove('active');
        if (target) target.classList.add('active');
    }

    async _pickDirectory() {
        if (typeof window.showDirectoryPicker === 'function') {
            try {
                const dir = await window.showDirectoryPicker({ id: 'wf-models' });
                this.index = await this._indexFromDirHandle(dir);
            } catch (e) {
                if (e && e.name !== 'AbortError') console.error(e);
                return;
            }
        } else {
            // Firefox/Safari fallback — webkitdirectory FileList.
            if (this.dirInput) this.dirInput.click();
            return;
        }
        this._indexChanged();
    }

    _adoptFileList(files) {
        if (!files || files.length === 0) return;
        this.index = this._indexFromFileList(files);
        this._indexChanged();
    }

    // Every change to the local index goes through here. Beyond refreshing
    // the list, a new index changes what paths RESOLVE to, so anything the
    // model on screen is still missing may be findable now — and nothing
    // re-asks on its own: the renderer's needs queue is consumptive, so a
    // slot whose fetch failed before the pick stays white until the model
    // is reloaded. A top-up pick of the missing textures is exactly the case.
    _indexChanged() {
        this._populateModels();
        this.viewer.retryUnloadedAssets();
        this._fillFaceSets();
    }

    // One-shot open: index whatever was picked and load the first model in it.
    // Merges rather than replaces, so a second pick can add the textures a
    // model already on screen is still missing.
    _adoptModelFiles(files) {
        if (!files || files.length === 0) return;
        const picked = this._indexFromFileList(files);
        for (const [key, rec] of picked) this.index.set(key, rec);
        this._indexChanged();

        const first = [...picked.values()].find(rec => isModelPath(rec.path));
        if (!first) return; // textures only — the open was a top-up
        const idx = this.models.findIndex(m => m.path === first.path);
        if (idx < 0) return;
        const rows = this.modelList ? this.modelList.querySelectorAll('a') : null;
        this._selectModel(this.models[idx], rows ? rows[idx] : null);
    }

    async _adoptJsonFile(file) {
        let table;
        try {
            const text = await file.text();
            table = JSON.parse(text);
        } catch (e) {
            console.error('[hive] load-table parse failed:', e);
            return;
        }
        await this.loadFromTable(table);
    }

    // Programmatic entry point: install a load-table JSON and repopulate
    // the model list. Overrides take precedence over the local index.
    async loadFromTable(table) {
        if (!table || typeof table !== 'object') {
            console.warn('[hive] loadFromTable: not an object');
            return;
        }
        this._overrides = buildOverrideMap(table);
        // Same as a directory pick: the override map changes what a path
        // resolves to, so give anything still unloaded another chance
        // rather than leaving it white until the next model load.
        this.viewer.retryUnloadedAssets();
        this.models = tableModels(table).map(m => ({
            name: m.name, url: m.url
        }));
        this._renderModelList(this.models, '(load-table has no models)');
        this._fillFaceSets();
    }

    // Shared between _populateModels (local directory) and loadFromTable
    // (JSON). Each entry must have `name`; either `path` (local) or `url`
    // (load-table) — _selectModel picks the right field.
    _renderModelList(list, emptyMsg) {
        if (!this.modelList) return;
        for (const a of [...this.modelList.querySelectorAll('a')]) a.remove();
        if (this.emptyModels) { this.emptyModels.remove(); this.emptyModels = null; }
        if (list.length === 0) {
            const span = document.createElement('span');
            span.className = 'empty';
            span.textContent = emptyMsg;
            this.modelList.appendChild(span);
            this.emptyModels = span;
            return;
        }
        for (const m of list) {
            const a = document.createElement('a');
            a.textContent = m.name;
            if (m.path) a.dataset.path = m.path;
            if (m.url)  a.dataset.url  = m.url;
            a.addEventListener('click', () => this._selectModel(m, a));
            this.modelList.appendChild(a);
        }
    }

    async _indexFromDirHandle(dirHandle) {
        const out = new Map();
        async function* walk(dir, prefix) {
            for await (const entry of dir.values()) {
                const path = prefix + entry.name;
                if (entry.kind === 'file') yield { path, handle: entry };
                else                       yield* walk(entry, path + '/');
            }
        }
        for await (const { path, handle } of walk(dirHandle, '')) {
            const norm = path.toLowerCase();
            const base = path.split('/').pop().toLowerCase();
            const rec  = { kind: 'fsa', handle, path };
            out.set(norm, rec);
            if (!out.has(base)) out.set(base, rec);
        }
        return out;
    }

    _indexFromFileList(files) {
        const out = new Map();
        for (const f of files) {
            const rel = (f.webkitRelativePath || f.name).replaceAll('\\', '/');
            // Strip the root-folder prefix the input adds.
            const stripped = rel.includes('/') ? rel.substring(rel.indexOf('/') + 1) : rel;
            const norm = stripped.toLowerCase();
            const base = stripped.split('/').pop().toLowerCase();
            const rec  = { kind: 'legacy', file: f, path: stripped };
            out.set(norm, rec);
            if (!out.has(base)) out.set(base, rec);
        }
        return out;
    }

    _populateModels() {
        const seen = new Set();
        const list = [];
        for (const entry of this.index.values()) {
            if (seen.has(entry.path)) continue;
            const lp = entry.path.toLowerCase();
            if (!LISTABLE.some(e => lp.endsWith(e))) continue;
            seen.add(entry.path);
            const name = stripExt(entry.path.split('/').pop());
            list.push({ name, path: entry.path, entry });
        }
        list.sort((a, b) => a.name.localeCompare(b.name));
        this.models = list;
        // A new local-directory pick supersedes any active load-table.
        this._overrides = null;
        this._renderModelList(list, '(no model files in directory)');
    }

    // The debug views the current model's materials can answer. A view the
    // new list lacks falls back to Shaded rather than lingering unlisted.
    _fillDebugViews() {
        const sel = this.debugVisSel;
        if (!sel) return;
        const family = this.currentInstance ? this.currentInstance.debugFamily() : 'legacy';
        if (sel.dataset.family === family && sel.options.length) return;
        const current = Number(sel.value) | 0;
        const views = debugViewsFor(family);
        sel.innerHTML = '';
        for (const v of views) {
            // The geometry views start at Wireframe; the desktop menu
            // separates them too. Browsers without <hr> in <select> skip it.
            if (v.value === 20) sel.appendChild(document.createElement('hr'));
            const opt = document.createElement('option');
            opt.value = String(v.value);
            opt.textContent = v.label;
            sel.appendChild(opt);
        }
        sel.dataset.family = family;
        const keep = views.some((v) => v.value === current);
        sel.value = String(keep ? current : 0);
        this.viewer.setDebugView(keep ? current : 0);
    }

    async _selectModel(m, row) {
        // Remember the selection so the Reforged-Graphics toggle can reload it
        // under the new render mode / asset overlay.
        this._currentModelM = m;
        this._currentModelRow = row;
        this._setActiveChip(this.modelList, row);

        if (this.currentInstance) {
            this.currentInstance.detach();
            this.currentInstance = null;
        }
        this.currentModel = null;
        this._revokeObjectUrls();
        this._clearAnimations();
        this._clearCameras();
        this._resetFaces();
        if (this.viewer) this.viewer.clearSplats();

        this._addInflight();
        const solver = (name) => this._resolve(name);
        try {
            // Load-table rows carry a `url`; local-directory rows carry a
            // relative `path` the solver translates. URLs flow through the
            // host's rewriter (e.g. beta2 -> /hive-proxy/) before the load.
            const src = this._rewrite(m.url || m.path);
            const model = await this.viewer.load(src, solver);
            this.currentModel = model;
            this.currentInstance = model._instances[0];
            this._fillDebugViews();
            this.currentInstance.setTeamColor(this.currentTeamColor);
            // mode 0 = SetIgnoreNonLooping(true) — preview ergonomics.
            this.currentInstance.setSequenceLoopMode(0);
            this._populateSequences();
            this._populateCameras();
            this._resetFaces();
        } catch (e) {
            console.error('[hive] load failed:', e);
        } finally {
            this._subInflight();
        }
    }

    // Returns one URL or a fallback chain consumed by the asset pump in
    // order (first 2xx response wins). Priority:
    //   0. Absolute-URL pass-through (e.g. viewer.load(url) re-entered).
    //   1. Load-table override (full path or basename hit) — if it 404s
    //      or errors we fall through to the rest of the chain rather
    //      than failing the asset outright.
    //   2. Local picked-dir blob URL on hit.
    //   3+. The Hive chain from hive-resolve.js — the computable direct
    //      asset URL, then the /casc-contents/ backstop.
    _rewrite(url) {
        if (!this.urlRewriter || typeof url !== 'string') return url;
        const out = this.urlRewriter(url);
        return (typeof out === 'string' && out) ? out : url;
    }

    async _resolve(name) {
        // Pass-through: full URLs, and root-relative URLs (which a host
        // rewriter may have produced, e.g. /hive-proxy/...). Both are
        // resolvable by fetch() without help from the CASC chain.
        if (isAbsoluteUrl(name)) return this._rewrite(name);
        if (typeof name === 'string' && name.startsWith('/')) {
            return this._rewrite(name);
        }
        const norm = String(name).toLowerCase().replaceAll('\\', '/');
        const base = norm.split('/').pop();

        const chain = [];
        if (this._overrides) {
            const hit = this._overrides.get(norm) || this._overrides.get(base);
            if (hit) chain.push(hit);
        }
        const entry = this.index.get(norm) || this.index.get(base);
        if (entry) {
            const file = entry.kind === 'fsa'
                ? await entry.handle.getFile()
                : entry.file;
            const url = URL.createObjectURL(file);
            this._objectUrls.push(url);
            chain.push(url);
        }
        // The Hive tail: computable direct URL first, /casc-contents/
        // behind it. hive-resolve.js owns the whole policy, including the
        // `.pkfx` -> `.pkb` and bare-name rewrites that used to live here.
        for (const url of this.viewer.cascCandidates(norm)) chain.push(url);
        // Object URLs (createObjectURL output) don't need rewriting and
        // would be left alone by the host's rewriter anyway, but cycling
        // every entry keeps the contract uniform.
        return chain.map(u => this._rewrite(u));
    }

    _revokeObjectUrls() {
        for (const u of this._objectUrls) {
            try { URL.revokeObjectURL(u); } catch (_) {}
        }
        this._objectUrls.length = 0;
    }

    _clearAnimations() {
        if (!this.animList) return;
        this.animList.innerHTML = '';
    }

    _resetFaces() {
        ++this._facePlayRequest;
        const form = this.faceControls;
        if (!form) return;
        const { rig, set, voice, line, loadFace, playFace, stopFace, status, rigStatus, setBrowser } = form.elements;
        form.querySelector('fieldset').disabled = !this.currentInstance?.supportsFaces();
        rig.value = set.value = voice.value = '';
        setBrowser.value = '';
        line.replaceChildren();
        line.disabled = voice.disabled = playFace.disabled = stopFace.disabled = true;
        loadFace.disabled = false;
        const instance = this.currentInstance;
        const candidate = instance?.getFaceRigCandidates()[0];
        rigStatus.value = candidate ? 'Rig candidate: ' + candidate : '';
        this._fillFaceSets();
        if (instance?.supportsFaces()) {
            const events = this.viewer._engineGroups.get('events');
            if (events) events.then(() => {
                if (this.currentInstance === instance) this._fillFaceSets();
            }, () => {});
        }
        status.value = !this.currentInstance ? 'Open a model to load dialogue.'
            : this.currentModel.isEffect ? 'Select a model to load dialogue.'
            : this.currentInstance.supportsFaces() ? 'Load lines from the model or enter resource paths.'
            : 'Facial animation is unavailable in this build.';
    }

    _fillFaceSets() {
        const instance = this.currentInstance;
        const select = this.faceControls?.elements.setBrowser;
        if (!select) return [];
        const selected = select.value;
        select.replaceChildren(new Option('Lines in the rig', ''));
        if (!instance?.supportsFaces()) return [];
        const loaded = instance.getFaceRig();
        const paths = [...instance.getGameDialogueSets(), ...(this._overrides?.keys() || [])];
        for (const entry of this.index.values()) paths.push(entry.path);
        const names = new Set([loaded?.name, loaded?.path, this.currentModel._src,
            ...instance.getFaceRigCandidates()].filter(Boolean).map(facePathName));
        const unique = new Map();
        for (const path of paths) {
            if (!DIALOGUE_SET.test(path) || path === loaded?.path) continue;
            const normalized = path.replaceAll('\\', '/').toLowerCase();
            const key = normalized.replace(/\.animset_ingame$/, '.animset');
            if (!unique.has(key) || normalized.endsWith('.animset_ingame')) unique.set(key, path);
        }
        const matching = document.createElement('optgroup');
        matching.label = 'For this model';
        const others = document.createElement('optgroup');
        others.label = 'Other dialogue sets';
        const tier = this.viewer.hdMode ? /\.hd\.animset/i : /\.sd\.animset/i;
        const preferredTier = (path) => Number(tier.test(path));
        const sorted = [...unique.values()].sort((a, b) =>
            preferredTier(b) - preferredTier(a) || a.localeCompare(b));
        for (const path of sorted) {
            const label = path.replaceAll('\\', '/');
            const slash = label.lastIndexOf('/');
            const group = names.has(facePathName(path)) ? matching : others;
            group.append(new Option(slash < 0 ? label : label.slice(slash + 1) + ' — ' + label.slice(0, slash), path));
        }
        if (matching.children.length) select.append(matching);
        if (others.children.length) select.append(others);
        if ([...select.options].some(option => option.value === selected)) select.value = selected;
        return [...matching.children].map(option => option.value);
    }

    _wireFaces() {
        const form = this.faceControls;
        if (!form) return;
        const { rig, set, voice, line, loadFace, playFace, stopFace, status,
            rigStatus, setBrowser, browseFace, faceFiles } = form.elements;
        setBrowser.addEventListener('change', () => {
            set.value = '';
            form.requestSubmit();
        });
        browseFace.addEventListener('click', () => faceFiles.click());
        faceFiles.addEventListener('change', () => {
            const files = Array.from(faceFiles.files);
            faceFiles.value = '';
            if (!files.length) return;
            for (const [key, entry] of this._indexFromFileList(files)) this.index.set(key, entry);
            const rigFile = files.find(f => FACE_RIG.test(f.name) && !DIALOGUE_SET.test(f.name))
                ?? (!rig.value && !this.currentInstance?.getFaceRigCandidates().length
                    ? files.find(f => FACE_RIG.test(f.name)) : null);
            if (rigFile) rig.value = rigFile.name;
            const setFile = files.find(f => f !== rigFile && DIALOGUE_SET.test(f.name));
            if (setFile) set.value = setFile.name;
            this._fillFaceSets();
            form.requestSubmit();
        });
        form.addEventListener('submit', async (event) => {
            event.preventDefault();
            const instance = this.currentInstance;
            if (!instance?.supportsFaces() || loadFace.disabled) return;
            ++this._facePlayRequest;
            instance.stopFace();
            loadFace.disabled = setBrowser.disabled = browseFace.disabled = true;
            line.disabled = voice.disabled = playFace.disabled = stopFace.disabled = true;
            line.replaceChildren();
            status.value = 'Loading face files…';
            try {
                const rigPath = rig.value.trim();
                let setPath = set.value.trim() || setBrowser.value;
                // Load the rig independently so a missing or invalid set cannot hide its status.
                let lines = await instance.loadFace({ rig: rigPath });
                if (instance !== this.currentInstance) return;
                const loaded = instance.getFaceRig();
                rigStatus.value = 'Loaded rig: ' + loaded.path + (loaded.name ? ' (' + loaded.name + ')' : '');
                let matches = this._fillFaceSets();
                if (!setPath && !lines.length && !matches.length) {
                    await this.viewer._engineGroups.get('events')?.catch(() => {});
                    if (instance !== this.currentInstance) return;
                    matches = this._fillFaceSets();
                }
                if (!setPath && !lines.length && matches.length) {
                    setPath = matches[0];
                    setBrowser.value = setPath;
                }
                if (setPath) lines = await instance.loadFace({ rig: rigPath, set: setPath });
                if (instance !== this.currentInstance) return;
                lines.forEach((entry, index) => {
                    const label = entry.label && entry.label !== entry.name ? entry.label
                        : entry.group ? entry.group + ' / ' + entry.name : entry.name;
                    const option = new Option(label, index);
                    option.dataset.audio = entry.audio || '';
                    line.add(option);
                });
                line.disabled = voice.disabled = playFace.disabled = stopFace.disabled = !lines.length;
                status.value = lines.length
                    ? (instance._faceSetPath ? 'Loaded set: ' + instance._faceSetPath : '')
                    : 'This rig has no embedded lines. Choose a dialogue set or browse for one.';
            } catch (error) {
                if (instance === this.currentInstance) status.value = error.message;
            } finally {
                if (instance === this.currentInstance)
                    loadFace.disabled = setBrowser.disabled = browseFace.disabled = false;
            }
        });
        playFace.addEventListener('click', async () => {
            const instance = this.currentInstance;
            const selected = line.selectedOptions[0];
            if (!instance || !selected) return;
            const request = ++this._facePlayRequest;
            instance.stopFace();
            const path = voice.value.trim() || selected.dataset.audio;
            status.value = path ? 'Loading voice…' : '';
            const track = path ? await this.audio.openVoice(path) : null;
            if (request !== this._facePlayRequest || instance !== this.currentInstance) return;
            if (!instance.playFace(Number(selected.value), track)) {
                status.value = 'This line could not play on the current model.';
            } else {
                status.value = path && !track ? 'Voice unavailable. Playing the face animation.' : '';
            }
        });
        stopFace.addEventListener('click', () => {
            ++this._facePlayRequest;
            this.currentInstance?.stopFace();
            status.value = '';
        });
    }
    _populateSequences() {
        this._clearAnimations();
        if (!this.currentInstance) return;
        const seqs = this.currentInstance.getSequences();
        // Even without an animList we still want to auto-pick the default
        // sequence so the model animates; we just skip the DOM population.
        if (!this.animList) {
            const rarities = this.currentInstance.getSequenceRarities();
            const preferredIdx = this._pickDefaultSequence(seqs, rarities);
            if (seqs.length > 0) this._selectSequence(preferredIdx, null);
            return;
        }
        if (seqs.length === 0) {
            const span = document.createElement('span');
            span.className = 'empty';
            span.textContent = '(no sequences)';
            this.animList.appendChild(span);
            return;
        }
        const rarities = this.currentInstance.getSequenceRarities();
        const preferredIdx = this._pickDefaultSequence(seqs, rarities);
        let preferredRow = null;
        seqs.forEach((name, idx) => {
            const a = document.createElement('a');
            a.textContent = name;
            a.dataset.seq = String(idx);
            a.addEventListener('click', () => this._selectSequence(idx, a));
            this.animList.appendChild(a);
            if (idx === preferredIdx) preferredRow = a;
        });
        this._selectSequence(preferredIdx, preferredRow);
    }

    // Pick the default idle: any Stand-family sequence with the lowest
    // rarity (MDX SEQS weight; lower = more common). Falls back to the
    // first sequence if the model has no Stand. Matches the in-game pick.
    _pickDefaultSequence(seqs, rarities) {
        let bestIdx = -1;
        let bestRarity = Infinity;
        for (let i = 0; i < seqs.length; ++i) {
            const lower = seqs[i].toLowerCase().trim();
            // "stand", "stand 1", "stand ready 1", "stand work" — anything
            // whose first token is "stand" qualifies as an idle variant.
            if (lower !== 'stand' && !lower.startsWith('stand ')) continue;
            const r = rarities[i] ?? 0;
            if (r < bestRarity) {
                bestRarity = r;
                bestIdx = i;
            }
        }
        return bestIdx >= 0 ? bestIdx : 0;
    }

    _selectSequence(idx, row) {
        this._setActiveChip(this.animList, row);
        if (!this.currentInstance) return;
        // Keep death-trail splats through decay/dissipate cycles.
        const seqs = this.currentInstance.getSequences();
        const name = (seqs[idx] || '').toLowerCase();
        const keep = name.includes('decay') || name.includes('dissipate');
        if (!keep) this.viewer.clearSplats();
        this.currentInstance.setSequence(idx);
    }

    _clearCameras() {
        if (!this.cameraList) return;
        // Keep the static Reset row.
        for (const a of [...this.cameraList.querySelectorAll('a')]) {
            if (a !== this.camReset) a.remove();
        }
    }
    _populateCameras() {
        if (!this.currentInstance || !this.cameraList) return;
        const presets = this.currentInstance.getCameraPresets();
        this._setActiveChip(this.cameraList, this.camReset);
        presets.forEach((name, idx) => {
            const a = document.createElement('a');
            a.textContent = name;
            a.dataset.camera = String(idx);
            a.addEventListener('click', (e) => {
                e.preventDefault();
                this.currentInstance.activateCameraPreset(idx);
                this._setActiveChip(this.cameraList, a);
            });
            this.cameraList.appendChild(a);
        });
    }

    _wireTeamSwatches() {
        if (!this.teamSwatches) return;
        for (const chip of this.teamSwatches.querySelectorAll('.color-chip')) {
            const player = Number(chip.dataset.playerNumber);
            if (Number.isNaN(player)) continue;
            chip.addEventListener('click', (e) => {
                e.preventDefault();
                this.currentTeamColor = player;
                if (this.currentModel) {
                    for (const inst of this.currentModel._instances)
                        inst.setTeamColor(player);
                }
                this._setActiveChip(this.teamSwatches, chip);
            });
        }
        const first = this.teamSwatches.querySelector('.color-chip[data-player-number="0"]');
        if (first) this._setActiveChip(this.teamSwatches, first);
    }

    _wireBgSwatches() {
        if (!this.bgSwatches) return;
        for (const chip of this.bgSwatches.querySelectorAll('.color-chip')) {
            // The <input type=color> picker is wired separately.
            if (chip.tagName === 'INPUT') continue;
            chip.addEventListener('click', (e) => {
                e.preventDefault();
                const hex = chip.dataset.bg;
                if (!hex) return;
                this._applyHexBg(hex);
                this._setActiveChip(this.bgSwatches, chip);
            });
        }
        if (this.bgPicker) {
            const apply = () => {
                this._applyHexBg(this.bgPicker.value);
                this._setActiveChip(this.bgSwatches, this.bgPicker);
            };
            this.bgPicker.addEventListener('input', apply);
            this.bgPicker.addEventListener('change', apply);
        }
    }

    _applyHexBg(hex) {
        let h = String(hex).trim();
        if (h.startsWith('#')) h = h.slice(1);
        if (h.length === 3) h = h.split('').map(c => c + c).join('');
        if (h.length !== 6) return;
        const r = parseInt(h.slice(0, 2), 16);
        const g = parseInt(h.slice(2, 4), 16);
        const b = parseInt(h.slice(4, 6), 16);
        this.viewer.setBackground(r, g, b);
    }
}
