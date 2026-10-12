# Soft bodies

How to make part of a model soft (a belly, a slime, a creature of water), give it effects, and bake them into clips. The tool is `soft_body`; pick an `op`.

## How it works

- A soft body is a set of the model's points, made by `make {meshes | bones | materials | model}`. Its points are moved by **lumps**: a bone, a copy that hangs from a bone, or a frame on the surface (`detail` asks for those).
- **Effects** drive the lumps. Nothing shows until a clip is **baked**, and `render` draws the baked keys. So the loop is: `effect_set`, `bake {clips}`, `render {clip, ms}`. A bake of one clip takes about a second.
- A change to an effect sends the clips it acts in back to unbaked. `bake {}` then bakes those that need it.
- `to_bones {}` makes the lumps real bones, one way: the baked tracks become their keys and the bodies go. A clip that needs the bake is baked first, so what the effects do stays.
- `query` lists the bodies, their effects (the record fields `fields` takes), and in `spans` where each effect acts.

## Which points

- Meshes that lie over one another (a shell over a body) go in **one** body: two bodies swing apart and the shell reads as a ghost of the body.
- Hard parts (a bracelet, a saddle) are `riders_meshes`: they move with the body and never stretch.
- `region {mode: add | remove | set}` changes a made body's points and keeps its effects.
- `paint {value, bones}` sets softness, 0 (the model's own skin) to 1. A point under 1 takes every effect by that share only, and at 0 it stays where its animation has it: fingers at 0.4 stay a fist through an attack, and stand out of the puddle when the body melts. A bone with a point painted down is copied (one more bone in a file), and a clip baked with the body goes back to unbaked.
- Two bodies on the same bones each copy them: a file gets a bone per lump (`bones_added_in_a_file`).

## Units, and where to start

**The size** is the largest side of the box round the body's points: an arm span as often as a height. Most amounts are a share of it, so they are small numbers: on a creature 300 units across, 0.05 is 15 units, which is most of a wrist.

| Effect | Amount is | Start at | Its own settings |
|---|---|---|---|
| `jiggle` | 1 (a level) | as added | `looseness`: the slowest swing, swings a second (2 to 3 keeps a shape through an attack; under 1 is a pool). `bounce`: 0 is no overshoot. `weight`: gravity's sag (over 0.3 flattens crests). `limit`: the farthest a lump leaves its place, of the size (0.05 to 0.1). |
| `wobble` | how far, of the size | 0.01 to 0.08 | `pattern`: jelly, sway, roll (an S through the body) or random (the body's own ways of swinging). `speed`: swings a second. |
| `ripple` | its height, of the size | 0.008 to 0.03 | `wavelength`, of the size (0.35 is three rings a body; 1 is the whole body swelling). `speed`, sizes a second. `plays`: once or loops. It runs from `place`. |
| `inflate` | a share of the volume | 0.1 to 0.5 | `pulse`: none, breathe, heartbeat or rate, with `rate` in beats a second. |
| `bulge` | its height, of the place's radius | 0.5 to 1 | `place` with a `radius` in model units. `travels` with `chain`: bones it runs along over its span. |
| `squash_stretch` | 1 | as added | `stretch`, `squash`, `drag`, `windUp`: 0.25 each is a clear lean. |
| `blobify` | 0 (the model) to 1 (a blob) | 0.5 to 0.8 | Its span's eases are how it comes and goes. |
| `melt` | 1 | as added | Its span is its progress. `backward`: the body rises out of the puddle. |
| `drip` | 1 | preset water | `thickness`, `length`, of the size. `pinchEvery`: seconds between drops. `sites {sites: [{place}]}` hangs the strands by hand; the ones it finds follow where a liquid would run, and pass over a place too near the ground for a strand to hang. |

- A choice is said by its name (`"pattern": "roll"`, `"along": "bones"`) and a bone by its handle.
- A `place` is `{point: [x, y, z], radius?}`: the face of the body nearest that point of the model. Read points from `scene_query {kind: "nodes", fields: ["handle", "world"]}`.
- On a body with no surface lumps, `inflate`, `bulge` and `ripple` act `along: "bones"`.

## Where an effect acts

- `span {effect, clip | clips | every, from?, to?, ease_in?, ease_out?}`, in seconds. With no `to` it is the whole clip. The eases lie inside the span.
- A looping clip closes: a Wobble, a Ripple and a pulse make whole cycles a loop.
- A Jiggle acts in every clip. In a clip played once it starts at rest and may still swing at the end: `bake` says by how much, over the limit, in `jiggle[].at_end`. A span of the Jiggle in that clip with an `ease_out` ends it at rest (`at_end` 0); a lower `bounce` settles it sooner.
- A Jiggle answers how fast the body's motion changes, so a slow Stand may throw it under a hundredth of the size, which no eye finds. `bake` says how far it swings in each clip: `jiggle[].reach`, a share of the size (`push_over_limit` over 1 is a swing the limit held back). To show more in a quiet clip, lower `looseness` (0.5 to 0.7 fills a 2 s Stand), or add a kick.
- `kick {add: true, clip, at}` lands on the body's front at 10 g unless `place` and `strength` say otherwise. A body swings as a whole by the share of itself a kick reaches: under about 5 g one is hard to see.

## Checking

- `bake` says how the lumps follow the effects, a body: `follows_within` is how far the points end from where the effects ask them, on average, as a share of the effects' largest move, and `worst_point` the same for the one point that is farthest. More `detail` brings them down only where lumps are too few. A wave much shorter than the body, or a swell along the surface of a thin part, is missed at any `detail`: lengthen it, or say it `along: "bones"`, which the lumps carry exactly.
- `render {clip, ms: [...]}` with one fixed view, `{eye, target}`, draws the same camera in every tile. Compare a tile with the same one before the body was made (`history {action: "checkpoint", snapshot: "document"}`, then `render {compare}`).
- Look for: thin parts pinched or ballooned (an amount too large), fingers or fins left behind as threads (`limit` too large, `looseness` too low), a crest laid flat (`weight`), a second outline (two bodies where one was wanted).
- `quick_start {start}` sets a body's effects and clips at once; `water_elemental` is the recipe below.

## A recipe: a creature of water

One body of the body and its shell, the bracelets riding, every point left fully soft. Jiggle `{looseness: 2.2, bounce: 0.6, weight: 0.1, limit: 0.07}`. In the Stands: wobble `roll` at 0.012, ripple at 0.008 with `wavelength` 0.35, inflate `breathe` at 0.12, and a water drip under the fists and the chin. In the Attack: `squash_stretch` at 0.25, and a `bulge` at 0.8 that travels down each arm over the thrust. A `melt` over Death. Over Birth a `melt` that is `backward`, and a `blobify` at 0.7 over its first 0.3 s that eases out. A blobify with a melt at its end breaks the puddle into shards: keep it out of Death.
