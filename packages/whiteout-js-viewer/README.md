# whiteout-js-viewer

A WebGPU viewer for Blizzard game models, in the browser. The heavy lifting —
parsing, skinning, materials, particles, the whole render pipeline — is the
[WhiteoutFlakes](https://github.com/FernandoS27/WhiteoutFlakes) C++ engine
compiled to WebAssembly (`wf-core.wasm`). This package is the JavaScript around
it: a viewer API shaped like mdx-m3-viewer's, plus an optional drop-in UI shell.

## What it opens

| Format | Game |
| --- | --- |
| `.mdx` / `.mdl` | Warcraft III — classic and Reforged, HD detected per model |
| `.m3` with optional `.m3a` animations | StarCraft II / Heroes of the Storm |
| `.m2` | World of Warcraft — its `.skin` siblings must resolve through the same `pathSolver` |
| `.pkb` | Warcraft III corn effects — standalone, with no model around them |

The web build keeps Diablo texture decoding and disables the Diablo game loaders.

Assets stream in as the renderer discovers them. You hand the viewer a
`pathSolver`, and it calls back for every texture, child model, sound and effect
a load turns out to need.

## Requirements

WebGPU — Chromium 113+, or a recent Firefox or Safari — **in a secure context**.
`https://` and `localhost` qualify; a plain-HTTP LAN address does not, and there
`navigator.gpu` is undefined and the viewer will not start.

## Install

```
npm install whiteout-js-viewer
```

ESM only. `wf-core.js`, `wf-core.wasm` and `shaders/webgpu/*.bls` are fetched
at run time relative to the module's own URL. Each is named as a literal
(`import('./wf-core.js')`, `new URL('./wf-core.wasm', import.meta.url)`, and
one `new URL` per bundle in `wf-build.js`), which bundlers follow.

## The UI shell

`HiveApp` wires a viewer to DOM elements you provide and drives the whole panel:
model list, animation list, camera presets, team colours, background, load
progress. Everything but the canvas is optional — omit an element and that
feature simply turns off.

```js
import { HiveApp } from 'whiteout-js-viewer';

const app = new HiveApp({
  canvas:       document.getElementById('wf-canvas'),
  modelList:    document.getElementById('model-list'),
  animList:     document.getElementById('anim-list'),
  openModelBtn: document.getElementById('open-model'),   // opens files directly
  modelInput:   document.getElementById('model-input'),  // <input type=file multiple>
});
await app.start();

await app.loadFromTable({ models: [
  { name: 'Footman', url: 'units/human/footman/footman.mdx' },
  { name: 'Marine',  url: 'assets/units/terran/marine/marine.m3' },
]});
```

Paths that no local pick resolves fall through to Hiveworkshop's public CASC
mirror, which carries StarCraft II content as well as Warcraft III — which is
why both rows above load, textures and all, with nothing on disk.

Other element slots: `cameraList`, `teamSwatches`, `bgSwatches`, `bgPicker`,
`openDirBtn` + `dirInput`, `loadJsonBtn` + `jsonInput`, `camReset`, `zoomInBtn`,
`zoomOutBtn`, `progress`, `volSlider`, `lightingSel`, `debugVisSel`,
`gridToggle`, `dayNightToggle`, `todSlider`, `reforgedToggle`, `fpsReadout`.
Options: `forceHd`, `serviceWorkerUrl`, `urlRewriter`, and `initialModel` — a
path to open at `start()`, which then downloads alongside the viewer's own
start-up instead of after it.

`serviceWorkerUrl` defaults to `./sw.js`, resolved against your page — a
worker that caches mirror downloads across visits. The package does not ship
one, so either serve your own there or pass `serviceWorkerUrl: null`; if
neither, registration fails with a console warning and everything else works.

## The raw API

```js
import { WhiteoutViewer } from 'whiteout-js-viewer';

const viewer = new WhiteoutViewer(document.querySelector('canvas'));
await viewer.init();
viewer.setPathSolver(name => `/assets/${name}`);

const model = await viewer.load('units/human/footman/footman.mdx');
model.addInstance().setSequence('Stand - 1').setTeamColor(0);
```

`load()` resolves once the model has spawned; its textures keep arriving after
that, swapping in as they land. A `pathSolver` may return a single URL or an
array of candidates, tried in order until one answers.

`init()` starts the core's download, the GPU device and the shader bundles side
by side. It waits only for the bundles a classic model draws with; Reforged's,
crystal materials' and effects' download once it is up, and a load that needs
one waits for it. `load()` and the setters may be called before it resolves:
the model downloads at once and spawns when the engine is up, and settings
apply in the order they were made. `WhiteoutViewer.preload()` starts the core and the
bundles with no canvas at all — on page load, or when a visitor hovers a model
link — and `init()` takes over what it began.

The engine's Warcraft III files (the day-night light, the event and sound
tables, the tree textures; with Reforged's shaders, the reflection probes) are
not waited for either: a model draws at once, and each group takes effect the
frame after it lands. The browser keeps them for 30 days in Cache Storage
(`wf-engine-1`, where the page is a secure context), so a repeat visit fetches
none of them.

`viewer.onProgress = ({ phase, loaded, total, done }) => …` reports the start-up
(`device`, `core` in bytes, `shaders` in files), the `engine` files, each
`model` (with its `src`), the `dependencies` the asset pump fetches and the
`pipelines` the browser compiles: a StarCraft II model draws nothing until its
own are ready, which takes a second or two the first time. `total` is 0 when
unknown, and `loaded` never goes down within a phase. Constructor
options: `forceHd`, `cache` (the model fetch's `RequestInit.cache`; the
browser's default when unset), `cacheBust` (development: no file is reused),
`prefetchShaders` (`false`: the bundles past the first frame's download only
when a load needs them) and `engineCache` (`false`: the engine files are not
kept in Cache Storage).

**Viewer** — `init` · `preload` (static) · `load` · `loadModel` · `setPathSolver` · `setBackground` ·
`setHdMode` / `setForceHd` · `setLightingMode` · `setShowGrid` ·
`setShadowsEnabled` · `setBloomEnabled` · `setAoEnabled` · `setDebugView` ·
`setTimeOfDay` · `setDayNightAnimate` · `setIblMode` · `resetCamera` · `zoomBy` ·
`zoomScale` · `clearSplats` · `retryUnloadedAssets` · `getFps` · `toBlob` ·
`dispose`

On an integrated GPU (`viewer.integratedGpu`, named by `viewer.adapterInfo`)
`init()` turns bloom and ambient occlusion off and caps `backingPixelRatio` at
1; the setters, or assigning `backingPixelRatio` after `init()`, undo it.

**Instance** — `setLocation` · `move` · `setRotation` · `setScale` ·
`setUniformScale` · `setTransformation` · `resetTransformation` ·
`setSequence(idOrName)` · `setSequenceLoopMode` · `setAnimationTimeMs` ·
`setTeamColor` · `getSequences` · `getSequenceRarities` · `getCameraPresets` ·
`activateCameraPreset` · `show` · `hide` · `detach`

### Facial animation

The demo's **Face & dialogue** panel shows the rig referenced by the model.
Select **Load lines** to download and bind it. The panel shows the file that
loaded, including when the rig has no embedded lines. **Dialogue sets** lists
sets from Warcraft III's available dialogue tables, indexed local files, and
load-table overrides. It puts matching sets first and downloads a set when you
select it. **Browse face files** opens loose rigs and sets directly. The rig and
set path fields also accept paths or URLs.

Choose a dialogue line and use **Play** and **Stop**.
If a line names a voice file, the viewer downloads it on Play and uses its
audio clock for the face animation. Enter a **Voice file** to override the
line's audio or supply audio for a line that only has facial animation.
The **Open model** picker can index local face and audio files alongside a
model. Enter their filenames in the panel.

`loadFace()` resolves and downloads face files through the model's path
solver. It returns the available lines as `{ group, name, label, audio }`
objects. `getFaceRig()` reports the bound rig's path and name.
Pass the selected line's index to `playFace(index)` and call `stopFace()` to
stop it. Hosts using `WebAudioBridge` can pass the result of
`await audio.openVoice(path)` as the second argument to `playFace()`.
Loading a model alone makes no face-file requests.

```js
const instance = model.addInstance();
// An MDX can supply its own .facefx path. Specify a separate line set if needed.
const lines = await instance.loadFace({ set: 'faces/footman.animset_ingame' });
if (lines.length) instance.playFace(0);
```

Pass `rig` to select an explicit `.facefx`, `.facefx_ingame`, `.fxa`, `.wfd`
or `.wfd.json` resource. Leave out `set` to use the rig's embedded lines, or
pass the path of a separate `.animset`, `.animset_ingame`, `.fxe` or WFD.
Serve the files at URLs the model's solver resolves. Cross-origin servers need
to allow the viewer's origin. When a voice file is unavailable, the viewer
can still play the face animation.

The npm package links FrostFaceLib into `wf-core.wasm` and includes its license.

## StarCraft II animation files

For models with separate `.m3a` files, fetch the files and pass their bytes
to `instance.attachAnimationFile(label, bytes)`. Use a distinct label for
each file. The method returns `true` when it attaches the file. The added
sequences appear in the instance's `getSequences()`.

```js
const response = await fetch('/assets/Marine_Anims.m3a');
if (response.ok && instance.attachAnimationFile('Marine_Anims', new Uint8Array(await response.arrayBuffer()))) {
    console.log(instance.getSequences());
}
```

Also exported: `Model`, `Scene`, `TEAM_COLORS`, `TEAM_COLOR_NAMES`,
`DEBUG_VIEWS` / `debugViewsFor` (with `Instance.debugFamily()`), `MODEL_EXTENSIONS` / `isModelPath`, `EFFECT_EXTENSIONS` /
`isEffectPath`, `WebAudioBridge`, the load-table helpers, and the Hive URL
helpers below.

## Asset loading

Every asset a load discovers is queued and fetched at most
`viewer.maxConcurrentFetches` at a time (default 12; `0` removes the cap). An
asset for which no candidate returns bytes is retried on its own, backing off
to once a minute rather than giving up. When something changes what a path
can resolve to, such as a directory the user has just picked, call
`viewer.retryUnloadedAssets()` to re-request everything still missing at once.
`HiveApp` does this for you on a directory pick and on `loadFromTable`.

**Hiveworkshop's mirror.** A path nothing local resolves is tried in two ways,
in order: the mirror's static file URL, which is one round trip, then its
`/casc-contents/` endpoint, which redirects and also finds files the path
names in the wrong directory or, for StarCraft II, in a mod the static URL
does not guess. Both are assignable on the viewer if you need
to route them elsewhere, and everything that fetches — the asset pump, the
startup prefetch and `HiveApp` — goes through them:

```js
const hive = viewer.cascUrl;
viewer.cascUrl = (...args) =>
  hive(...args).replace('https://www.hiveworkshop.com', '/my-proxy');
viewer.cascDirectUrl = () => null;   // skip the static-file fast path
```

Wrap the original rather than rebuilding the URL, and pass every argument
through: it carries the SD/HD `context` that keeps a classic model from being
handed Reforged textures, the `game=sc2` that an `.m3`'s files are only found
under, and, for the engine's own files, a layer that does not follow the
model shown (`cascUrl(path, withContext, { hd, game })`,
`cascDirectUrl(path, { hd, game })`).

The same rules are exported for a `pathSolver` of your own:
`hiveCandidates(path, { hd, game })` returns the ordered URL list (`game` is
`'wc3'` or `'sc2'`, the game of the model being read), and `directUrl`,
`cascContentsUrl`, `mirrorName`, `requestName` and `normalizePath` are its
parts.

## Hosting

- Serve `.wasm` as `application/wasm`: the core is compiled while it
  downloads, and browsers allow that only for this type.
- Compress `.wasm` and `.js` (brotli or gzip). The shader bundles are
  compressed inside already.
- The viewer asks for `wf-core.wasm`, `wf-core.js` and the bundles with their
  build hash as `?v=`, so those responses may be cached for a year as
  `immutable`. The other `.js` modules have no hash: let them revalidate
  (`Cache-Control: no-cache` with an `ETag`), which most static hosts do. A
  facade and a core from different versions refuse to start, with a message
  naming both.
- To start the downloads before your own scripts run, preload them:

```html
<link rel="modulepreload" href="/node_modules/whiteout-js-viewer/wf-viewer.js">
<link rel="preload" as="fetch" crossorigin href="/node_modules/whiteout-js-viewer/wf-core.wasm">
```

  A `preload` without the `?v=` the viewer adds is a different URL and is not
  reused, so copy it from `wf-build.js` or call `WhiteoutViewer.preload()`
  instead.

## Camera

Mouse: left-drag orbits, any other button pans, wheel zooms, double-click
recentres. Touch: one finger orbits, two pinch to zoom and slide to pan,
double-tap recentres — the same page works on a phone.

## License

BSD-3-Clause. Game assets belong to Blizzard Entertainment and are not included
here or fetched from anywhere but the sources you point the viewer at.
