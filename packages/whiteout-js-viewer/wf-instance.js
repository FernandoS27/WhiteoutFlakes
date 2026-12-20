// Per-actor / per-model / per-scene host-side classes. mdx-m3-viewer
// shape so host code keeps working unchanged.

import { composeTRS, identityMat } from './wf-math.js';

// Warcraft III corn-effect containers. A `.pkb` is one baked particle effect,
// not a model — no geometry, no animation list — so it spawns through
// wf_spawn_effect instead of wf_spawn_unit. Mirrors the editor's
// ViewerApp::IsEffectPath. Lives here rather than in wf-viewer.js because
// Model needs it and wf-viewer already imports this.
//
// `.pkfx` is the editor-side name for the same effect and is NOT a format we
// read. It stays in the list so a row naming one is still routed as an effect
// rather than as a model; the solver then asks CASC for the baked `.pkb`.
export const EFFECT_EXTENSIONS = ['.pkb', '.pkfx'];
export function isEffectPath(src) {
    if (typeof src !== 'string') return false;
    // Drop any query/fragment first — a load-table URL can carry either.
    const clean = src.split(/[?#]/)[0].toLowerCase();
    return EFFECT_EXTENSIONS.some(e => clean.endsWith(e));
}

// Everything else the loader spawns as an actor: Warcraft III's own two,
// StarCraft II / Heroes `.m3`, and World of Warcraft `.m2`. The C++ side picks
// the parser off the file's magic, so an extension here only ever decides what
// a host offers.
export const MODEL_EXTENSIONS = ['.mdx', '.mdl', '.m3', '.m2'];
export function isModelPath(src) {
    if (typeof src !== 'string') return false;
    const clean = src.split(/[?#]/)[0].toLowerCase();
    return MODEL_EXTENSIONS.some(e => clean.endsWith(e));
}

// WC3 player team-color palette (0-23). Hex lifted from Hive's
// `ratory_wc3model_preview` so the swatch grid matches their viewer.
export const TEAM_COLORS = [
    [0xff, 0x04, 0x02], [0x00, 0x42, 0xff], [0x1b, 0xe6, 0xba], [0x54, 0x00, 0x81],
    [0xff, 0xfc, 0x00], [0xff, 0x8a, 0x0d], [0x20, 0xc0, 0x00], [0xe4, 0x5b, 0xb0],
    [0x94, 0x96, 0x97], [0x7e, 0xbf, 0xf1], [0x10, 0x62, 0x47], [0x4f, 0x2a, 0x05],
    [0x9c, 0x00, 0x00], [0x00, 0x00, 0xc3], [0x00, 0xeb, 0xff], [0xbd, 0x00, 0xff],
    [0xec, 0xcd, 0x86], [0xf7, 0xa4, 0x8b], [0xc0, 0xff, 0x80], [0xdc, 0xb9, 0xec],
    [0x4f, 0x4f, 0x55], [0xec, 0xf0, 0xff], [0x00, 0x78, 0x1e], [0xa4, 0x6f, 0x33],
];
export const TEAM_COLOR_NAMES = [
    'Red',     'Blue',       'Teal',      'Purple',
    'Yellow',  'Orange',     'Green',     'Pink',
    'Gray',    'Light blue', 'Dark green','Brown',
    'Maroon',  'Navy',       'Turquoise', 'Violet',
    'Wheat',   'Peach',      'Mint',      'Lavender',
    'Coal',    'Snow',       'Emerald',   'Peanut',
];

// Scratch matrix shared across instances — TRS push is synchronous and
// single-threaded so the scratch can't race.
const _mat = new Float32Array(16);

async function fetchFaceFile(pathSolver, paths, init) {
    for (const path of paths) {
        init.signal.throwIfAborted();
        const resolved = await pathSolver(path);
        const urls = Array.isArray(resolved) ? resolved : [resolved];
        for (const url of urls) {
            if (!url) continue;
            try {
                const response = await fetch(url, init);
                if (!response.ok) continue;
                const bytes = new Uint8Array(await response.arrayBuffer());
                if (bytes.length) return { path, bytes };
            } catch (_) {
                if (init.signal.aborted) throw init.signal.reason;
            }
        }
    }
    throw new Error('Could not download face resource: ' + paths.join(', '));
}

function faceAudioPath(documentPath, audio) {
    if (!audio || !/\.wfd(?:\.json)?$/i.test(documentPath) || /^(?:[a-z][\w+.-]*:|[/\\])/i.test(audio))
        return audio;
    const path = documentPath.replaceAll('\\', '/');
    return path.slice(0, path.lastIndexOf('/') + 1) + audio;
}

function faceSetCandidates(path) {
    const pattern = /\.animset(?:_ingame)?(?=[?#]|$)/i;
    if (!pattern.test(path)) return [path];
    return /\.animset_ingame(?=[?#]|$)/i.test(path)
        ? [path, path.replace(pattern, '.animset')]
        : [path.replace(pattern, '.animset_ingame'), path];
}

export class Instance {
    constructor(viewer, model, actorHandle) {
        this._viewer = viewer;
        this._model = model;
        this._handle = actorHandle;
        this._M = viewer._module;
        this._vh = viewer._handle;
        this._location = new Float32Array(3);
        this._rotation = new Float32Array([0, 0, 0, 1]);
        this._scale = new Float32Array([1, 1, 1]);
        this._visible = true;
        this._timeScale = 1;
        this._teamColor = 0;
    }

    // hide() pushes a zero-scale matrix so the actor stays alive but
    // contributes nothing; detach() destroys it.
    _pushTransform() {
        if (!this._handle) return;
        if (this._visible) {
            composeTRS(_mat, this._location, this._rotation, this._scale);
        } else {
            identityMat(_mat);
            _mat[0] = _mat[5] = _mat[10] = 0;
        }
        const M = this._M;
        const ptr = M._malloc(64);
        M.HEAPF32.set(_mat, ptr >> 2);
        M._wf_actor_set_transform(this._vh, this._handle, ptr);
        M._free(ptr);
    }

    setLocation(loc) {
        this._location[0] = loc[0]; this._location[1] = loc[1]; this._location[2] = loc[2];
        this._pushTransform();
        return this;
    }
    move(d) {
        this._location[0] += d[0]; this._location[1] += d[1]; this._location[2] += d[2];
        this._pushTransform();
        return this;
    }
    setRotation(q) {
        this._rotation[0] = q[0]; this._rotation[1] = q[1];
        this._rotation[2] = q[2]; this._rotation[3] = q[3];
        this._pushTransform();
        return this;
    }
    setScale(s) {
        if (typeof s === 'number') {
            this._scale[0] = this._scale[1] = this._scale[2] = s;
        } else {
            this._scale[0] = s[0]; this._scale[1] = s[1]; this._scale[2] = s[2];
        }
        this._pushTransform();
        return this;
    }
    setUniformScale(s) {
        this._scale[0] = this._scale[1] = this._scale[2] = +s;
        this._pushTransform();
        return this;
    }
    setTransformation(loc, rot, scale) {
        if (loc) { this._location[0] = loc[0]; this._location[1] = loc[1]; this._location[2] = loc[2]; }
        if (rot) { this._rotation[0] = rot[0]; this._rotation[1] = rot[1];
                   this._rotation[2] = rot[2]; this._rotation[3] = rot[3]; }
        if (scale) {
            if (typeof scale === 'number') {
                this._scale[0] = this._scale[1] = this._scale[2] = scale;
            } else {
                this._scale[0] = scale[0]; this._scale[1] = scale[1]; this._scale[2] = scale[2];
            }
        }
        this._pushTransform();
        return this;
    }
    resetTransformation() {
        this._location[0] = this._location[1] = this._location[2] = 0;
        this._rotation[0] = this._rotation[1] = this._rotation[2] = 0;
        this._rotation[3] = 1;
        this._scale[0] = this._scale[1] = this._scale[2] = 1;
        this._pushTransform();
        return this;
    }

    setSequence(idOrName) {
        if (!this._handle) return this;
        let idx = idOrName;
        if (typeof idOrName === 'string') {
            idx = this.getSequences().indexOf(idOrName);
            if (idx < 0) return this;
        }
        this._M._wf_actor_set_sequence(this._vh, this._handle, idx | 0);
        return this;
    }
    setSequenceLoopMode(mode) {
        if (this._handle) this._M._wf_actor_set_loop_mode(this._vh, this._handle, mode | 0);
        return this;
    }
    setTeamColor(id) {
        this._teamColor = id | 0;
        const c = TEAM_COLORS[this._teamColor] || TEAM_COLORS[0];
        if (this._handle) this._M._wf_actor_set_team_color(this._vh, this._handle, c[0], c[1], c[2]);
        return this;
    }
    setAnimationTimeMs(ms) {
        if (this._handle) this._M._wf_actor_set_anim_time(this._vh, this._handle, ms | 0);
        return this;
    }

    set timeScale(s) {
        this._timeScale = +s;
        if (this._handle) this._M._wf_actor_set_playback_speed(this._vh, this._handle, +s);
    }
    get timeScale() { return this._timeScale; }

    show() { this._visible = true;  this._pushTransform(); return this; }
    hide() { this._visible = false; this._pushTransform(); return this; }
    shown()  { return this._visible; }
    hidden() { return !this._visible; }

    // 'pbr' or 'legacy': which DEBUG_VIEWS menu describes this model.
    debugFamily() {
        if (!this._handle || !this._M._wf_actor_debug_family) return 'legacy';
        return this._M._wf_actor_debug_family(this._vh, this._handle) === 1 ? 'pbr' : 'legacy';
    }

    detach() {
        if (!this._handle) return;
        this._faceLoad?.abort();
        this._M._wf_actor_destroy(this._vh, this._handle);
        this._handle = 0;
        const arr = this._model._instances;
        const i = arr.indexOf(this);
        if (i >= 0) arr.splice(i, 1);
    }

    supportsFaces() {
        return !!(this._handle && this._viewer._handle && !this._model.isEffect && this._M._wf_face_load);
    }

    getFaceRigCandidates() {
        const paths = [];
        if (!this.supportsFaces()) return paths;
        for (let index = 0; ; ++index) {
            const path = this._M.ccall('wf_face_rig_candidate', 'string',
                ['number', 'number', 'number'], [this._vh, this._handle, index]);
            if (!path) return paths;
            paths.push(path);
        }
    }

    getFaceRig() {
        return this._faceRig?.info ?? null;
    }

    getGameDialogueSets() {
        if (!this.supportsFaces() || !this._M._wf_face_dialogue_sets) return [];
        return this._M.ccall('wf_face_dialogue_sets', 'string', ['number'], [this._vh])
            .split('\n').filter(Boolean);
    }

    // With no rig override, try the actor paths named by the MDX.
    async loadFace({ rig, set } = {}) {
        const M = this._M;
        const viewer = this._viewer;
        if (!this._handle || !viewer._handle || this._model.isEffect) return [];
        if (!M._wf_face_load) throw new Error('Facial animation is disabled in this build');

        this._faceLoad?.abort();
        const load = new AbortController();
        this._faceLoad = load;
        const init = viewer._fetchInit();
        const signal = AbortSignal.any([load.signal, init.signal]);
        init.signal = signal;
        const paths = rig ? [rig] : this.getFaceRigCandidates();
        const previous = this._faceRig;
        const solver = this._model._pathSolver;
        try {
            if (!paths.length) throw new Error('This model does not reference a face rig. Choose a rig file.');
            const rigFile = previous?.source === (rig || '') ? previous.file
                : await fetchFaceFile(solver, paths, init);
            const setFile = set ? await fetchFaceFile(solver, faceSetCandidates(set), init) : null;
            if (signal.aborted || !this._handle || !viewer._handle) return [];
            const rigSize = rigFile.bytes.length;
            const setSize = setFile?.bytes.length || 0;
            const rigPath = rigFile.path.split(/[?#]/, 1)[0];
            const setPath = setFile ? setFile.path.split(/[?#]/, 1)[0] : '';
            const ptr = M._malloc(rigSize + setSize) >>> 0;
            if (!ptr) throw new Error('Could not allocate memory for face resources');
            let count;
            try {
                M.HEAPU8.set(rigFile.bytes, ptr);
                if (setFile) M.HEAPU8.set(setFile.bytes, ptr + rigSize);
                count = M.ccall('wf_face_load', 'number',
                    ['number', 'number', 'string', 'number', 'number', 'string', 'number', 'number'],
                    [this._vh, this._handle, rigPath, ptr, rigSize,
                        setPath, setFile ? ptr + rigSize : 0, setSize]);
            } finally {
                M._free(ptr);
            }
            if (count < 0) throw new Error(viewer._lastErr());
            const name = M._wf_face_rig_name
                ? M.ccall('wf_face_rig_name', 'string', ['number', 'number'], [this._vh, this._handle]) : '';
            this._faceRig = { source: rig || '', file: rigFile, info: { path: rigFile.path, name } };
            this._faceSetPath = setFile?.path || '';
            const lines = [];
            for (let index = 0; index < count; ++index) {
                const read = (field) => M.ccall('wf_face_line', 'string',
                    ['number', 'number', 'number', 'number'], [this._vh, this._handle, index, field]);
                lines.push({ group: read(1), name: read(0), label: M._wf_face_rig_name ? read(3) : '',
                    audio: faceAudioPath(setPath || rigPath, read(2)) });
            }
            return lines;
        } catch (error) {
            if (signal.aborted || !this._handle || !viewer._handle) return [];
            throw error;
        } finally {
            if (this._faceLoad === load) this._faceLoad = null;
        }
    }

    playFace(index, voice = null) {
        if (!this.supportsFaces() || !Number.isSafeInteger(index) || index < 0 || index > 0xffffffff)
            return false;
        const M = this._M;
        let voiceId = 0;
        if (voice) {
            M.wfFaceVoices ??= new Map();
            voiceId = M.wfFaceVoiceSerial = (M.wfFaceVoiceSerial || 0) + 1;
            M.wfFaceVoices.set(voiceId, voice);
        }
        const playing = !!M._wf_face_play(this._vh, this._handle, index, voiceId);
        if (!playing && voiceId) M.wfFaceVoices.delete(voiceId);
        return playing;
    }

    stopFace() {
        if (this._handle && this._viewer._handle) this._M._wf_face_stop?.(this._vh, this._handle);
    }

    attachAnimationFile(label, bytes) {
        if (!this._handle || !this._viewer._handle || typeof label !== 'string' ||
            !label || label.includes('\0') || !(bytes instanceof Uint8Array) || !bytes.length)
            return false;
        const M = this._M;
        const ptr = M._malloc(bytes.length);
        if (!ptr) return false;
        try {
            M.HEAPU8.set(bytes, ptr);
            return !!M.ccall('wf_actor_attach_animation_file', 'number',
                ['number', 'number', 'string', 'number', 'number'],
                [this._vh, this._handle, label, ptr, bytes.length]);
        } finally {
            M._free(ptr);
        }
    }

    getSequences() {
        if (!this._handle) return [];
        const M = this._M;
        const n = M._wf_actor_get_sequence_count(this._vh, this._handle);
        if (!n) return [];
        const CAP = 128;
        const buf = M._malloc(CAP);
        const out = [];
        for (let i = 0; i < n; ++i) {
            M._wf_actor_get_sequence_name(this._vh, this._handle, i, buf, CAP);
            out.push(M.UTF8ToString(buf));
        }
        M._free(buf);
        return out;
    }

    // MDX SEQS rarity weights, parallel to getSequences().
    // Lower = more common; hosts use this to pick the default idle.
    getSequenceRarities() {
        if (!this._handle) return [];
        const M = this._M;
        const n = M._wf_actor_get_sequence_count(this._vh, this._handle);
        const out = new Array(n);
        for (let i = 0; i < n; ++i) {
            out[i] = M._wf_actor_get_sequence_rarity(this._vh, this._handle, i);
        }
        return out;
    }

    getCameraPresets() {
        if (!this._handle) return [];
        const M = this._M;
        const n = M._wf_actor_camera_preset_count(this._vh, this._handle);
        if (!n) return [];
        const CAP = 128;
        const buf = M._malloc(CAP);
        const out = [];
        for (let i = 0; i < n; ++i) {
            M._wf_actor_camera_preset_name(this._vh, this._handle, i, buf, CAP);
            out.push(M.UTF8ToString(buf));
        }
        M._free(buf);
        return out;
    }

    // `-1` drops back to orbital free-camera.
    activateCameraPreset(idx) {
        if (this._handle) this._M._wf_camera_activate_preset(this._vh, this._handle, idx | 0);
        return this;
    }
}

// Loaded MDX asset. The renderer caches the template after the first
// successful SpawnUnit; addInstance() cheaply re-spawns from it.
//
// A standalone corn effect (`.pkb`) rides the same class so
// hosts don't branch: it just spawns through wf_spawn_effect, and keys on
// its full path rather than a basename because nothing pre-pushed its
// bytes into the provider — the AssetManager fetches it by path.
export class Model {
    constructor(viewer, src, pathSolver) {
        this._viewer = viewer;
        this._src = src;
        this._pathSolver = pathSolver;
        this.isEffect = isEffectPath(src);
        this._mdxKey = this.isEffect
            ? String(src).replaceAll('\\\\', '/')
            : String(src).split(/[\\/]/).pop();
        this._instances = [];
        this._m3Bytes = null;
        this.loaded = false;
        this.error = null;
        this._loadPromise = null;
    }

    addInstance() {
        if (!this.loaded) throw new Error('Model.addInstance() before load resolved');
        const M = this._viewer._module;
        const spawn = this.isEffect ? M._wf_spawn_effect : M._wf_spawn_unit;
        const fn = this.isEffect ? 'wf_spawn_effect' : 'wf_spawn_unit';
        const keyPtr = this._viewer._cstr(this._mdxKey);
        let handle = 0;
        try {
            // M3 spawns parse the source again, unlike cached MDX templates.
            if (this._m3Bytes) this._viewer._putBytes(this._mdxKey, this._m3Bytes);
            handle = spawn(this._viewer._handle, keyPtr);
        } finally {
            if (this._m3Bytes) M._wf_provider_evict(this._viewer._handle, keyPtr);
            M._free(keyPtr);
        }
        if (!handle) throw new Error('addInstance: ' + fn + ' returned 0');
        const inst = new Instance(this._viewer, this, handle);
        this._instances.push(inst);
        return inst;
    }

    whenLoaded() { return this._loadPromise; }
}

// Housekeeping bucket for API parity — renderer has only one real scene.
export class Scene {
    constructor(viewer) {
        this._viewer = viewer;
        this._instances = [];
    }

    addInstance(modelOrInstance) {
        const inst = modelOrInstance instanceof Model
            ? modelOrInstance.addInstance() : modelOrInstance;
        if (inst && this._instances.indexOf(inst) < 0) this._instances.push(inst);
        return inst;
    }

    removeInstance(inst) {
        const i = this._instances.indexOf(inst);
        if (i >= 0) this._instances.splice(i, 1);
        if (inst) inst.detach();
    }

    clear() {
        // Cheaper than wf_clear_all when the scene owns only a subset.
        for (const inst of this._instances) {
            inst._faceLoad?.abort();
            if (inst._handle) this._viewer._module._wf_actor_destroy(this._viewer._handle, inst._handle);
            inst._handle = 0;
        }
        this._instances.length = 0;
    }
}
