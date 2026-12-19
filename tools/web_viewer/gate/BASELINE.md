# Web asset-pipeline baseline

Numbers the gates produce against live hiveworkshop.com, recorded so a
change can be judged as a delta rather than an impression. Every row is
`node tools/web_viewer/gate/asset-gate.mjs …` with the dev server up
(`cd build-web/web && python ../../tools/web_viewer/serve_nocache.py 8080`).

Load wall-clock is the noisiest number here — it is a live third-party
service over a home connection, and it moves ±50 % run to run. **Request
counts and slot counters are stable to the unit** and are what the gates
should be judged on.

---

## W0 — post-D0, pre-W1

Recorded 2026-09-14. `render_service.cpp`'s `#ifndef __EMSCRIPTEN__` guard
is in; nothing else from `WEB_ASSET_PIPELINE_PLAN.md` has landed.

| run | flags | requests | direct HIT/MISS | casc | relative probes | acq | live/loaded |
|---|---|---|---|---|---|---|---|
| SD archmage | — | **89** | 0 / 0 | 36 | **26** | 4 | 4 / 4 |
| SD archmage (repeat) | — | **89** | 0 / 0 | 36 | **26** | 4 | 4 / 4 |
| HD archmage | `--hd` | **152** | 6 / **31** | 62 | **26** | 48 | 36 / 36 |
| 4-model SD session | 4 models | **97** | 0 / 0 | 44 | **26** | 12 | 9 / 9 |
| HD soak | `--hd --soak 60` | 152, **flat from t=20 s** | 6 / 31 | 62 | 26 | 48 | 36 / 36 |

Direct-probe outcome by extension, HD archmage — the D1 signature:

```
.mdx HIT  1     .blp MISS  3
.pkb HIT  5     .tif MISS 28
```

Slowest individual requests, every run:

```
~1540 ms  ./UI/SoundInfo/AmbientMusic.slk      <- D2: guaranteed 404
~1540 ms  ./UI/SoundInfo/Music.slk             <- D2: guaranteed 404
~2400 ms  /casc-contents/?path=…_main_diffuse.tif&context=hd
```

Aborts are **0** and `failed` is empty in every run: D0's fix holds, and
the soak shows no runaway re-fetch loop (net frozen at 152 for 40 s).

### Resolution rule (`resolve-gate.mjs`)

Paths drained from the renderer's own solver, predicted direct URL vs the
`/casc-contents/` 303 target:

| arm | unique paths | agree | cascOnly | mismatch | bothMiss | hit rate |
|---|---|---|---|---|---|---|
| HD (4 models) | 34 | 33 | 0 | 0 | 1 | **100.0 %** |
| SD (4 models) | 9 | 9 | 0 | 0 | 0 | **100.0 %** |

`bothMiss` is `units/orc/heroblademaster/1_heroblademasterspin.mdl` — a
child model neither route carries. It says nothing about the rule and is
excluded from the rate.

**A layer-prefix defect was found by this gate on its first run** and is
folded into `hive-resolve.js`: six acquired paths arrive already carrying
`_hd.w3mod/`, and joining the HD base onto them produced
`…/_hd.w3mod/_hd.w3mod/…`. `/casc-contents/` collapses the repetition
server-side, so nothing had ever noticed. `directUrl` now strips leading
layer segments the base already provides, and returns `null` — falling
through to the backstop — for a layer it does not serve (`_de.w3mod`, or
`_hd.w3mod` while in SD). Before the fix the HD arm scored 87.2 %.

---

## W1 — one resolver (`hive-resolve.js` wired into all three call sites)

| run | requests | direct HIT/MISS | casc | rel. probes | hive calls | hive **round trips** |
|---|---|---|---|---|---|---|
| SD archmage | 63 (was 89) | **31 / 0** | 5 (was 36) | **0** (was 26) | 36 | **41** (was 72) |
| SD blademaster | 67 | 35 / 0 | 5 | 0 | 40 | 45 |
| HD archmage | 95 (was 152) | **63 / 0** | 5 (was 62) | **0** | 68 (was 99) | **73** (was 161) |
| 4-model SD session | 71 (was 97) | 39 / 0 | 5 | 0 | 44 | 49 (was 88) |
| HD soak 60 s | 95, flat | 63 / 0 | 5 | 0 | 68 | 73 |

Round trips are the honest number: a `/casc-contents/` hit is a 303 *and*
the GET it points at, two hops behind one `fetch()`. `asset-gate.mjs`
reports both since W1.

- **HD direct misses 31 → 0.** Every `.tif`/`.blp` reference now asks for
  the `.dds` the mirror actually stores.
- **HD round trips 161 → 73, −55 %.** SD 72 → 41, −43 %.
- **Relative probes 26 → 0**, with `provider entries` unchanged at 57 —
  every engine asset still arrives, just through the route that works.
- The 5 remaining `casc-contents` calls are exactly the backstop-only set:
  3 IBL probes + 2 DNC layers.
- Slots, applies and misses unchanged; aborts 0; `failed` empty.

Rule agreement after the change, on a larger sample: HD 68/69 (100 % of
resolvable), SD 12/12 (100 %).

**Looked at it** (`--shot`): HD Reforged archmage renders with full PBR —
horse, armour, fur, staff crystal, the blue aura and the red team splat.
SD blademaster renders skin, armour, team-coloured cloth, sword ribbon.
Both lit, so the DNC rig still resolves through its backstop-only path.

---

## W2 — scheduler (durable queue, concurrency cap, priority)

Cap sweep, HD archmage, **time to all-loaded** (two runs each):

| cap | 4 | 6 | 12 | 16 | 24 | uncapped |
|---|---|---|---|---|---|---|
| ms | 1643 | 1820 / 1299 | **896 / 1101** | 1534 / 1183 | 970 / 1524 | 1411 / 983 |

Everything from 12 up is inside the run-to-run noise of uncapped; only 6
is consistently slower. **Default is 12.**

**W2.3 — flood tolerance**, the gate that matters most here. D0's guard
disabled in a scratch build, HD archmage:

| | pre-W1 baseline (recorded before this work) | now, cap 12 | now, uncapped |
|---|---|---|---|
| acquires | 339 | 353 | 353 |
| slots loaded | **39 / 149** | **146 / 156** | 146 / 156 |
| aborts | **67** | **0** | **0** |
| the model's own 36 | starved | all loaded, fully textured | all loaded |

The 10 unloaded slots are catalogue junk that exists in neither route
(`init`, `_`, `bugger.mdx`, six `spawnmodels/*dissipate*`), not the
model's.

**The cap is not what removed the aborts — W1 is.** Capped and uncapped
score identically under the flood, because a direct-URL fetch is one hop
to a static file where the old path was a 303 plus a GET, and it was the
303 hop that timed out under saturation. The cap is retained as bounded
insurance (a 300-request burst throttled 25-fold at no measurable cost),
not as the fix. Recorded because it is the opposite of what the design
predicted.

Rapid model switching (4 models, 400 ms apart): `live 9 / loaded 9`,
aborts 0, `failed` empty, 57 round trips.

## W3 — durable retry + `RetryUnloaded`

| gate | measured |
|---|---|
| W3.1 | one texture blocked 45 s → 5 attempts, then **recovered 18.3 s after unblock, no reload**. Old behaviour: gave up permanently at 3. |
| W3.2 | blocked **120 s → 6 attempts** (2/4/8/16/32/60 s), i.e. converging to 1 per minute |
| W3.3 | `retryUnloadedAssets()` re-queued exactly **1** slot; recovered in 518 ms instead of waiting out the backoff |
| W3.4 | desktop `renderer_api.cpp` compiles; C ABI links and exports `whiteout_flakes_FlakesAssetsView_RetryUnloaded`; `scripts/build-rust.ps1` green (fmt + clippy + 3 tests) after two emitter fixes — see below |

## W4 — mode before bytes

| arm | result |
|---|---|
| CASC | `hdMode=false`, **0 respawns**, acquire/release untouched — the probe cannot fire here and does not |
| local Reforged `.mdx` | `hdMode=true`, **exactly 1 respawn**, **37/37 slots loaded**, 13 releases, deps fetched from the HD overlay |

---

## Gate summary

| gate | target | measured | |
|---|---|---|---|
| W1.1 | HD direct MISS ≤ 2 (from 31) | **0**; round trips 161 → 73 (−55 %) | ✅ |
| W1.2 | SD direct hit rate ≥ 70 %; total < 89 | **100 %**; 63 | ✅ |
| W1.3 | relative probes 0; provider entries 57 | **0**; **57** | ✅ |
| W1.4 | rule agreement unchanged | 100 % both arms | ✅ |
| W1.5/6 | looked at it; DNC lights the scene | SD + HD render correctly | ✅ |
| W2.1 | cap knee chosen from a sweep | 12 | ✅ |
| W2.2 | no worse than W1 by >10 % | within noise | ✅ |
| W2.3 | flood: aborts 0, model's own slots load | **0 aborts**, 146/156 | ✅ |
| W2.4 | soak flat | 95 requests, flat 40 s+, 0 failed | ✅ |
| W2.5 | rapid switch leaves nothing stuck | 9/9, 0 failed | ✅ |
| W3.1 | recovers with no reload | 18.3 s | ✅ |
| W3.2 | ≤ 1 request/min at steady state | 6 attempts / 120 s | ✅ |
| W3.3 | explicit re-drive re-queues | 1 | ✅ |
| W3.4 | Rust crate builds | fmt + clippy + tests green | ✅ |
| W4.1 | CASC: acquire/release unchanged | 0 respawns | ✅ |
| W4.2 | local Reforged: one respawn, HD deps | 1 respawn, 37/37 | ✅ |

### W3.4 — two emitter fixes were needed

`scripts/build-rust.ps1` failed at `cargo fmt`, and failed the same way at
HEAD, for two gaps in `externals/WhiteoutLib/tools/codegen/emit_rust.py`
that `RetryUnloaded` merely happened to reach:

1. **Rust keywords were not escaped in parameter names.**
   `ActorView::Play(..., bool loop, ...)` emitted `loop: i32`, which does
   not parse. The emitter already escapes method names (`_method_name`)
   and field names (`_field_name`) with a trailing `_`; parameters had no
   equivalent. Added `_param_name` and routed all 13 parameter-spelling
   sites through it — the extern declaration, the wrapper signature and
   the call-through have to agree or the three drift apart.

   The knock-on: the emitter pipes its output through `rustfmt` and falls
   back to unformatted text when rustfmt cannot parse it. So `flakes.rs`
   had been shipping **unformatted** ever since `Play` landed, which is
   exactly why `cargo fmt --check` failed. Fixing the keyword let rustfmt
   run for the first time in a while, hence the ~1,680-line reformat in
   the regenerated file. It is whitespace; the only semantic changes are
   `loop_` and the new method.

2. **`std::size_t` was not a known return type.** `_rust_prim` strips a
   `whiteout::` prefix but the table had only the bare `size_t`, so the
   qualified spelling fell through and the method was skipped with
   `(return std::size_t)`. Added `'std::size_t': 'u64'` — **u64, not
   usize**, because that is what the C emitter already spells it as
   wherever it crosses today (every `std::size_t` field on a value object
   is a `uint64_t` getter), and the two sides have to agree on width.

`AssetsView::RetryUnloaded` is now bound as `retry_unloaded(&mut self) ->
u64`. The emitter's skip list went from 17 entries to 16; the other 16 are
untouched, and the C ABI output is byte-identical to before these fixes.

---

## Boot — `WEB_VIEWER_LOAD_TIME_PLAN.md` Milestone A

`node tools/web_viewer/gate/boot-gate.mjs`, recorded 2026-12-18. **L0** is the
tree before L1 with the L0 marks and counters in (snapshot served with
`--root`); **A** is L0, L1, L2, L3 and L7. Milliseconds from navigation,
median of 3, local server, no throttling. Hive's engine files and models
come from the live mirror, so a cold row moves with it (B1's engine files
arrived at 539 ms in one full run and 1,434 ms in the next); the `wf_init`
rows and the counts are the stable ones.

| row | L0 cold | A cold | L0 warm | A warm |
|---|---|---|---|---|
| B1 first frame | 3,819 | **1,975** | 1,971 | **951** |
| B2 model frame (SD archmage) | 4,737 | **1,629** | 2,161 | **1,042** |
| B3 model frame (HD archmage) | 6,257 | **1,675** | 2,539 | **900** |
| B3 all loaded | 8,410 | 3,151 | 2,833 | 1,153 |
| B4 model frame (`.m3` marine) | 4,338 | **1,636** | 1,892 | **547** |
| B4 all loaded | 17,850 | 15,310 | 1,974 | 593 |
| `wf_init`, B1 | 2,325 | **465** | 1,587 | **461** |
| shader modules made in `wf_init` | 2,939 | **69** | 2,939 | 69 |
| their creation time | 1,832 | **10** | 1,790 | 10 |
| wasm + glue + bundles on a repeat visit | — | — | 2.34 MB | **0 B** |

B4's cold `all loaded` comes long after its model frame in both trees: it is
the marine's own assets from Hive (with 14 `lightdata.xml` paths the mirror
does not have), not the boot.

The 69 modules are the game services' embedded shaders (L6). `wf_init`
inflates 41.6 MB of bundles. By the model's first frame, 94 to 100 modules
and 14 to 21 pipelines exist, made in about 20 ms and 3 ms.

**A slow first visit.** 20 Mbit/s with a 60 ms round trip (`--net 20,60
--no-sw`), cold, median of 2. Without `--no-sw` the L0 tree's Hive files go
through `sw.js`, which Chrome does not slow, and it looks faster than it is.

| row | L0 | A |
|---|---|---|
| B1 first frame | 12,312 | **8,635** |
| B2 model frame | 12,354 | **8,785** |
| B3 model frame | 13,467 | **10,346** |

This is the 10 s users report. Before the first frame both trees fetch the
same 18.3 MB: the wasm (2.29 MB), 26 bundles (6.18 MB) and 31 Hive engine
files (9.79 MB). At 20 Mbit/s that alone is about 7.3 s. L0 fetched them one
group after another and then spent 2.3 s in `wf_init`. A fetches them side
by side and draws 0.5 to 0.7 s after the last byte. What remains is the
bytes: L4 (only the first frame's bundles block it) and L5 (no engine file on
the path) take up to 16 of the 18.3 MB off it.

**Exit gates.**

| gate | target | measured | |
|---|---|---|---|
| L0 | B1 to B5 recorded; the 10 s explained | B1 to B4 (B5 dropped: no `.m2` on Hive's mirror); above | ✅ |
| L1 | at most 20 modules in `wf_init` | **69** (the game services' own, L6) | ❌ |
| L1 | desktop goldens bit-identical | WC3 SD/HD × D3D11/D3D12/Vulkan, D3 35, D4 55 | ✅ |
| L1 | web frames match L0, looked at | B2 and B3 match but for the animation's phase | ✅ |
| L2 | repeat visit: wasm, glue and bundles 0 B | 0.00 MB; the wasm and 26 bundles from cache | ✅ |
| L2 | scratch Vite and webpack apps | not run (needs `npm install`) | — |
| L3 | wasm, device, bundles, model start ≤ 50 ms after `init` | wasm +0, bundles +1, Hive +4, model **+8 to +11**, every run | ✅ |
| L3 | `load()` before `init()` resolves gets its model | B2 to B4 (`initialModel`) | ✅ |
| L3 | dispose mid-boot leaves nothing pending | X1 cold: 32 aborted, 0 pending; X2: 0 pending | ✅ |
| L7 | first event ≤ 100 ms; never backwards; `done` | 3 to 4 ms; yes; every phase | ✅ |

X2 (dispose in the first task after `wf_init`) found a trap that was already
in the L0 tree: `dispose()` on a viewer that had drawn a frame failed in
`~ShadowService`, through a device `wf_destroy` had destroyed. Fixed with
`ShadowService::SetDevice`; all 12 dispose runs end cleanly.

wasm: 11.71 MB raw, 2.29 MB brotli; code 5.81 MB, data 5.86 MB.

---

## Boot — Milestone B (P0, L4, L5, L6)

Recorded 2026-12-19, same gate and method as Milestone A. **L4** is A with P0
and L4 in; **L5** adds L5; **B** is the milestone as it stands: L6, and
what no frame waits for downloading after the boot's bytes (`_bootBytes`).
Two scenarios are new: B5 (`.pkb`, gyrocopter) and B6 (crystal, frozen
throne), and A has one cold run of each. B7 holds every Hive engine file for
3 s (`holdEngineMs`) on the HD archmage and waits for every group to land.
Since L5 the engine files are their own transfer group; through the service
worker the gate sees their count but not their bytes. L4 and L5 are medians
of 3, B's local rows too.

**P0.** D3, D2R and D4 are off in the web build. The wasm went from 11.71 MB
raw (2.29 MB brotli) to 8.35 MB (1.61 MB); `npm pack` from 19.39 MB in 74
files to 6.59 MB in 29.

| row | A cold | L4 cold | L5 cold | B cold | A warm | L5 warm | B warm |
|---|---|---|---|---|---|---|---|
| `wf_init`, B1 | 465 | 386 | 429 | **42** | 461 | 413 | **37** |
| B1 first frame | 1,975 | 2,007 | 989 | **575** | 951 | 966 | **577** |
| B2 model frame (SD archmage) | 1,629 | 1,488 | 1,145 | **672** | 1,042 | 868 | **647** |
| B3 model frame (HD archmage) | 1,675 | 3,576 | 1,494 | **948** | 900 | 613 | 667 |
| B3 all loaded | 3,151 | 6,991 | 2,811 | 2,912 | 1,153 | 892 | 952 |
| B4 model frame (`.m3` marine) | 1,636 | 1,153 | 1,158 | **649** | 547 | 801 | **328** |
| B5 model frame (`.pkb`) | 2,531 | 1,019 | 1,022 | **671** | — | 387 | 309 |
| B6 model frame (crystal) | 2,181 | 1,497 | 1,235 | 1,242 | — | 555 | **446** |
| B3 to B6 engine requests, warm | — | — | — | — | 31 | 0 | 0 |

The cold rows still move with Hive's mirror: L4's B3 waited 2.9 s for its
engine files, which is the wait L5 removed. Before B, `wf_init` took either
about 160 ms or about 420 ms whatever the scenario; it now takes 22 to 42 ms
(L6, below), and the first frame follows the device and the wasm. The B1 warm
run fetches two engine files, the IBL probes, which an SD session asks for
once the `hd` family is in.

**L6, what `wf_init` spent.** A CPU profile (`Profiler` over CDP, a scratch
link with `--profiling-funcs`) of B1 put about 250 ms in zeroing the WebGPU
backend's 64 MB constant-buffer shadow (`std::vector<u8>::assign`, one call
per byte under the web's `-fno-inline-functions`) and about 120 ms in the
split-sum LUT, which only HD reads. The first is one allocation now; the
second is made by the first HD frame, in about 70 ms there. The 69 shader
modules `wf_init` makes take 3 to 7 ms. A Warcraft III frame no longer makes
StarCraft II's lens-flare shaders: 73 modules at B1's end, was 96.

**A slow first visit.** `--net 20,60 --no-sw`, cold, median of 2.

| row | A | L4 | L5 | B |
|---|---|---|---|---|
| B1 first frame | 8,635 | 5,761 | 3,249 | **1,355** |
| B2 model frame | 8,785 | 5,899 | 3,501 | **1,465** |
| B3 model frame | 10,346 | 9,551 | 8,599 | **4,936** |
| bytes B1's first frame waits for | 18.3 MB | 11.6 MB | 1.8 MB | 1.8 MB |

In L5 B1 waited for nothing but the wasm, yet the wasm shared the line with
3.51 MB of engine files and compiled at 2.7 s. In B the engine groups, the
probes and the families fetched ahead start once the wasm and the models
asked for so far are in: the wasm compiles at 1.3 s. B3 is held by its own
bytes: the model (5.2 MB) beside HD's bundles (3.3 MB) and the wasm.

**Exit gates.**

| gate | target | measured | |
|---|---|---|---|
| P0 | a web build without D3, D2R, D4; `npm pack` smaller | 8.35 MB wasm; 6.59 MB pack | ✅ |
| P0 | `bundle-check.mjs`: every manifest entry staged, no stray | passes | ✅ |
| L4 | only `core` and `sd` block `wf_init` | 85 KB asked for before `wf_init` in SD; HD adds `hd` (3,284 KB) | ✅ |
| L4 | a model whose family arrives late draws once it does | B5 (`fx` after `wf_init`), B6 (`crystal`) render | ✅ |
| L5 | no engine file between the page and `wf_init` | none is waited for; on a slow line none starts before the wasm is in | ✅ |
| L5 | the first model draws before any engine file | B7: model frame 797; groups land by 7,513 | ✅ |
| L5 | the late files take effect | B7: 0 provider misses, `wf_assets_stat` equal to B3's, frames equal to B3's but for the phase | ✅ |
| L5 | warm visit fetches no engine file | B3 to B6 warm: 0 | ✅ |
| L5 | no IBL fallback warning while the probes are on their way | 0 in every run | ✅ |
| L6 | about 12 modules inside `wf_init` | 69, in 3 to 7 ms; not pursued (plan, section 11) | — |
| L6 | no StarCraft II module in a Warcraft III session | the lens flares' 23 are gone | ✅ |
| all | desktop goldens bit-identical | WC3 SD/HD × D3D11/D3D12/Vulkan, D3 35, D4 55 | ✅ |
| all | `mode-gate`, `asset-gate` (SD, `--hd`), X1, X2 | pass; 0 left pending after dispose | ✅ |

**Notes.**

- B4's cold `all loaded` (13 to 15 s) is Hive's `casc-contents` for the
  marine's textures, in every tree. Its 14 `lightdata.xml` misses are paths
  Hive's mirror does not have.
- In L4, under load, B4's background shader families once arrived at 13.9 s:
  they queued behind those Hive requests. Since L5 they land in about 1 s.
- An SD session that has not loaded the `hd` family lists the two Day/Night
  probes as provider misses: the HD pass asks for them before their
  low-priority group lands. They take effect when it does. A slow run also
  ends before the later families and, for B2, the `events` group land, and
  lists what they hold; nothing is missing once they do.
- `resolve-gate --hd` (rc 2) and `retry-gate` (rc 1) fail in the L0 tree too.
- In the warm runs the gate counts a request made through the service worker
  twice; B1's 32 engine requests are 32 files.
