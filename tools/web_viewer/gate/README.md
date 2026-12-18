# Web asset-pipeline gates

Headless measurement for the web viewer's asset pipeline. No npm install —
Node's global `WebSocket` and `fetch` drive Chrome over CDP directly.

Both gates need the dev server up and a build staged into it:

```sh
cmake --build build-web --target wf_web
cd build-web/web && python ../../tools/web_viewer/serve_nocache.py 8080
```

Neither gate pops a window. `--headless=new --enable-unsafe-webgpu` is
what yields a real WebGPU adapter; **do not add `--use-angle=vulkan`**,
which makes `requestAdapter()` return null and looks like a missing
browser feature.

## `asset-gate.mjs` — what a session costs

```sh
node tools/web_viewer/gate/asset-gate.mjs
node tools/web_viewer/gate/asset-gate.mjs --hd --soak 60
node tools/web_viewer/gate/asset-gate.mjs m1.mdx m2.mdx --switch-ms 400
```

Reports per-model load wall-clock, the `wf_assets_stat` counters, and
every fetch split by route (direct hit / direct miss / `casc-contents` /
local / relative probe), plus aborts, stuck assets and the slowest
requests. `--soak <s>` samples every 5 s afterwards, which is the only way
to see a runaway re-fetch loop.

Load times move ±50 % run to run against a live service. Judge request
counts and slot counters, which are stable to the unit.

## `resolve-gate.mjs` — is the mirror still shaped the way we think?

```sh
node tools/web_viewer/gate/resolve-gate.mjs --hd
```

Drains the paths the renderer actually acquires, asks `hive-resolve.js` to
predict each one's direct URL, and compares against the URL
`/casc-contents/` redirects to.

This is a canary, not a correctness test. The direct URL is a fast path;
a wrong one costs a 404 and falls through to the authoritative route, so
nothing breaks when this gate drops — only speed does, silently. Exit
status is 2 on a genuine mismatch (both routes 200, different targets),
which is the shape a layout change would take.

`bothMiss` rows are paths neither route carries; they say nothing about
the rule and are excluded from the hit rate.

## `boot-gate.mjs` — how long until the first frame

```sh
node tools/web_viewer/gate/boot-gate.mjs
node tools/web_viewer/gate/boot-gate.mjs --scenarios B1,B3 --runs 1 --cold-only
node tools/web_viewer/gate/boot-gate.mjs --net 20,60 --json out.json
```

Needs only the staged build: it serves `build-web/web` itself, the way a
production host would (brotli, `no-cache` with an ETag, a year of
`immutable` for a `?v=` URL). Each scenario runs cold (a new browser
profile) and warm (one profile, primed once), and prints the medians of:

- the `wf:<phase>` marks of `wf-viewer.js`, from navigation to `all-loaded`;
- bytes and requests per kind (page, package modules, glue, wasm, bundles,
  Hive), and when each kind's first request went out;
- the shader modules and pipelines created inside `wf_init`, by the model's
  first frame and at the end, from `wf_boot_stat`;
- the paths the engine asked for and was never given (provider misses);
- the viewer's `onProgress` events: how soon the first came after `init`,
  that `loaded` never went down, that every boot phase ended.

`X1` disposes the viewer 150 ms after `init` and lists any request still
pending two seconds later; `X2` disposes it in the first task after
`wf_init`, with no model. Both fail when the end mark never comes, and an
uncaught page error is listed with the console errors. `--net <Mbit/s>,<ms>`
emulates a network; add `--no-sw` when comparing builds, since the service
worker's own fetches are not slowed. As with the other gates, Hive's own
times move with the live service; the engine's marks and the counts are what
to compare.

Baseline numbers: [BASELINE.md](BASELINE.md).
