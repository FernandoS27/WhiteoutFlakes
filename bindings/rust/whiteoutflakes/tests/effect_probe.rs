// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Fernando Sahmkow
//
// `EffectView` against a real effect. Unlike smoke.rs these need a gfx
// device: a corn effect simulates inside the render, so every step here is an
// `advance` plus a render into an off-screen target. No window opens.
//
// The effect is the repository's `tests/data/m2_corn/plane_world` bundle,
// built with cornsyrup.exe (`WDX_TEST_CORNSYRUP`, else the usual install
// path). A test skips, saying why, when the bundle, cornsyrup, a backend or
// the shader pack is not there. Its renderer names `test_fx/texture0.dds`,
// which nothing ships, so it doubles as the missing-texture case.

use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::{Mutex, OnceLock};

use whiteoutflakes::{EffectAssetKind, EffectAssetState, EffectView, RenderMode, Renderer};

const STEP: f32 = 1.0 / 30.0;

// One device at a time: the renderer is single-threaded, and the test harness
// runs tests on parallel threads.
static DEVICE: Mutex<()> = Mutex::new(());

fn repo_root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

fn cornsyrup() -> Option<PathBuf> {
    let exe = std::env::var_os("WDX_TEST_CORNSYRUP")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("C:/Tools/CornSyrup Mill/cornsyrup.exe"));
    exe.is_file().then_some(exe)
}

fn copy_dir(from: &Path, to: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(to)?;
    for entry in std::fs::read_dir(from)? {
        let entry = entry?;
        std::fs::copy(entry.path(), to.join(entry.file_name()))?;
    }
    Ok(())
}

/// The bundle, built once per process into a folder of its own (the process
/// id keeps two test runs from sharing one).
fn built_effect() -> Option<PathBuf> {
    static BUILT: OnceLock<Option<PathBuf>> = OnceLock::new();
    BUILT
        .get_or_init(|| {
            let root = repo_root();
            let bundle = root.join("tests/data/m2_corn/plane_world");
            let library = root.join("tools/basic_viewer/export/cfxlib/wow");
            if !bundle.is_dir() || !library.is_dir() {
                eprintln!("skipped: the repository's test bundle is not here");
                return None;
            }
            let Some(tool) = cornsyrup() else {
                eprintln!("skipped: no cornsyrup.exe (set WDX_TEST_CORNSYRUP)");
                return None;
            };
            let dir = std::env::temp_dir()
                .join("wf_effect_probe")
                .join(std::process::id().to_string());
            let _ = std::fs::remove_dir_all(&dir);
            // The bundle imports its library from beside it.
            copy_dir(&bundle, &dir.join("plane_world.cfxb")).ok()?;
            copy_dir(&library, &dir.join("cfxlib/wow")).ok()?;
            let out = Command::new(tool)
                .args(["build", "plane_world.cfxb", "plane_world.pkb"])
                .current_dir(&dir)
                .output()
                .ok()?;
            let pkb = dir.join("plane_world.pkb");
            assert!(
                out.status.success() && pkb.is_file(),
                "cornsyrup failed to build the bundle:\n{}{}",
                String::from_utf8_lossy(&out.stdout),
                String::from_utf8_lossy(&out.stderr)
            );
            Some(pkb)
        })
        .clone()
}

struct Probe {
    renderer: Renderer,
    target: u32,
    actor: u32,
}

impl Probe {
    fn new() -> Option<Self> {
        let pkb = built_effect()?;
        let mut renderer = Renderer::new();
        let Some(api) = renderer.preferred_backend() else {
            eprintln!("skipped: no usable gfx backend in this build");
            return None;
        };
        if !renderer.use_bundled_shaders() {
            eprintln!("skipped: no bundled shader pack");
            return None;
        }
        let mut pipeline = renderer.pipeline()?;
        pipeline.init_device(api);
        if !pipeline.is_device_ready() {
            eprintln!("skipped: the {api:?} device did not come up");
            return None;
        }
        let target = pipeline.create_offscreen_target(64, 64);
        drop(pipeline);

        let dir = pkb.parent()?.to_string_lossy().into_owned();
        renderer.scene()?.set_pe1_base_path(&dir);
        let actor = renderer.loader()?.spawn_effect(&pkb.to_string_lossy());
        assert_ne!(actor, 0, "the effect did not spawn");
        renderer.settings()?.set_render_mode(RenderMode::HD);
        // Close, so the layers that scale emission by LOD emit in full.
        let mut cam = renderer.camera()?;
        cam.reset();
        cam.set_target(0.0, 0.0, 60.0);
        cam.set_distance(210.0);
        cam.set_pitch(0.25);
        drop(cam);
        Some(Probe {
            renderer,
            target,
            actor,
        })
    }

    fn effect(&mut self) -> EffectView {
        self.renderer.effect(self.actor, 0).expect("live renderer")
    }

    fn step(&mut self, frames: u32) {
        for _ in 0..frames {
            self.renderer.advance(STEP);
            self.renderer
                .pipeline()
                .expect("live renderer")
                .render_viewport(self.target, 0);
        }
    }

    /// Step until the effect has spawned, then restart it under @p seed, so a
    /// run starts from its first frame with the seed in place.
    fn start(&mut self, seed: u32) {
        for _ in 0..30 {
            if self.effect().layer_count() > 0 {
                break;
            }
            self.step(1);
        }
        assert!(self.effect().is_valid(), "the effect has no emitter 0");
        assert!(self.effect().layer_count() > 0, "the effect never spawned");
        let mut e = self.effect();
        e.set_fixed_seed(seed);
        e.restart();
    }

    /// The layer with the most particles alive: the drawn one. A baked `.pkb`
    /// keeps no layer names, so this is how a test finds it.
    fn busiest_layer(&mut self) -> u32 {
        let e = self.effect();
        (0..e.layer_count())
            .max_by_key(|&l| e.alive_count(l))
            .expect("no layers")
    }

    fn alive(&mut self) -> u32 {
        let e = self.effect();
        (0..e.layer_count()).map(|l| e.alive_count(l)).sum()
    }
}

#[test]
fn counts_and_bounds() {
    let _device = DEVICE.lock().unwrap_or_else(|e| e.into_inner());
    let Some(mut p) = Probe::new() else { return };
    p.start(7);
    p.step(30);

    let busiest = p.busiest_layer();
    let e = p.effect();
    assert!(e.layer_count() > 0);
    assert!(e.is_running());
    assert!(e.effect_age() > 0.0);
    assert!(e.alive_count(busiest) > 0, "nothing alive after a second");
    assert!(e.spawned_total(busiest) >= u64::from(e.alive_count(busiest)));
    assert!(e.pool_size(busiest) >= e.alive_count(busiest));

    let layer = e.layer_bounds(busiest).unwrap();
    let all = e.bounds().unwrap();
    assert!(layer.valid(), "layer {busiest} has particles and no bounds");
    assert!(all.valid(), "the effect has particles and no drawn bounds");
    // The whole effect is padded by each particle's size; a layer's box is
    // the bare positions, so it lies inside.
    let eps = 0.01;
    assert!(layer.min_x() >= all.min_x() - eps && layer.max_x() <= all.max_x() + eps);
    assert!(layer.min_y() >= all.min_y() - eps && layer.max_y() <= all.max_y() + eps);
    assert!(layer.min_z() >= all.min_z() - eps && layer.max_z() <= all.max_z() + eps);
}

#[test]
fn a_seed_replays_and_another_does_not() {
    let _device = DEVICE.lock().unwrap_or_else(|e| e.into_inner());
    let Some(mut p) = Probe::new() else { return };

    fn run(p: &mut Probe, seed: u32) -> (Vec<u64>, Vec<u64>, u64) {
        p.start(seed);
        p.step(45);
        let e = p.effect();
        let spawned = (0..e.layer_count()).map(|l| e.spawned_total(l)).collect();
        let layers = (0..e.layer_count()).map(|l| e.digest_layer(l)).collect();
        (spawned, layers, e.digest_combined())
    }
    let first = run(&mut p, 7);
    let again = run(&mut p, 7);
    let other = run(&mut p, 8);
    assert_ne!(first.2, 0);
    assert_eq!(first, again, "the same seed did not replay the same effect");
    assert_ne!(first.2, other.2, "a different seed gave the same effect");
}

#[test]
fn a_stopped_effect_lives_out_and_ends() {
    let _device = DEVICE.lock().unwrap_or_else(|e| e.into_inner());
    let Some(mut p) = Probe::new() else { return };
    p.start(7);
    p.step(30);
    assert!(p.alive() > 0);
    assert!(!p.effect().is_finished());

    p.effect().stop();
    p.step(1);
    assert!(!p.effect().is_running());
    // The dying instance is still counted: what was emitted lives out.
    assert!(p.alive() > 0, "the tail vanished with the stop");

    let mut frames = 0;
    while !p.effect().is_finished() && frames < 300 {
        p.step(1);
        frames += 1;
    }
    assert!(p.effect().is_finished(), "the effect never ended");
    assert_eq!(p.alive(), 0);
    assert!(
        frames > 3,
        "it ended at once rather than living out ({frames} frames)"
    );

    // A restart runs it again.
    p.effect().restart();
    p.step(10);
    assert!(p.effect().is_running());
    assert!(!p.effect().is_finished());
}

#[test]
fn an_attribute_outlives_the_tick() {
    let _device = DEVICE.lock().unwrap_or_else(|e| e.into_inner());
    let Some(mut p) = Probe::new() else { return };
    p.start(7);
    p.step(1);

    let mut e = p.effect();
    let names: Vec<String> = (0..e.attribute_count())
        .map(|i| e.attribute_name(i))
        .collect();
    assert!(
        names.iter().any(|n| n == "Game.Scale"),
        "attributes: {names:?}"
    );
    assert!(e.set_attribute("Game.Scale", 2.5, 0.0, 0.0, 0.0));
    assert!(!e.set_attribute("Game.NoSuchThing", 1.0, 0.0, 0.0, 0.0));

    // The emitter sends Game.Scale = 1 on every tick; the held value wins.
    p.step(20);
    let particles = p.busiest_layer();
    let scale_of_a_live_one = |p: &mut Probe| -> String {
        let e = p.effect();
        (0..e.pool_size(particles))
            .map(|slot| e.inspect_particle(particles, slot))
            .find(|json| json.contains("\"dead\":false"))
            .expect("no live particle")
    };
    let held = scale_of_a_live_one(&mut p);
    assert!(held.contains("\"__a_Game.Scale\":[2.5,"), "{held}");

    p.effect().clear_attributes();
    p.step(2);
    let back = scale_of_a_live_one(&mut p);
    assert!(back.contains("\"__a_Game.Scale\":[1,"), "{back}");
}

#[test]
fn a_missing_texture_is_reported() {
    let _device = DEVICE.lock().unwrap_or_else(|e| e.into_inner());
    let Some(mut p) = Probe::new() else { return };
    p.start(7);
    p.step(10);

    let e = p.effect();
    let report: Vec<(String, EffectAssetKind, EffectAssetState)> = (0..e.asset_count())
        .map(|i| (e.asset_path(i), e.asset_kind(i), e.asset_state(i)))
        .collect();
    assert!(
        report.contains(&(
            "test_fx/texture0.dds".to_owned(),
            EffectAssetKind::Texture,
            EffectAssetState::Missing
        )),
        "asset report: {report:?}"
    );
}
