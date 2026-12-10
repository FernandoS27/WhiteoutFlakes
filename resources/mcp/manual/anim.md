# Animation

How to make and fix clips with `clip_edit`, `pose_key`, `ik_reach` and `pose_query`.

## Clips

- `clip_edit {op: "add", name, duration_ms, looping}` makes a clip.
- Warcraft III plays sequences by the first word of the name: Stand, Walk, Attack, Spell, Death, Birth, Portrait, and so on. Variants add words, like "Stand 2" or "Attack Slam".
- A model holds at most 255 sequences.
- Times are milliseconds inside the clip.
- `duration {clip, duration_ms, stretch?, trim?}`: `stretch` (the default) scales the keys with the clip; without it a shorter clip erases the keys past its new end, unless `trim: false` keeps them (they never play). The result counts `keys_past_end` either way.
- `swap {clip, with}` exchanges what two clips play; each keeps its name, so an Attack and an Attack 2 trade places without a rename.

## Posing

- `pose_key {clip, ms, bones: {handle: {rotate | translate | scale}}}` keys a whole pose in one undo step.
  - Rotations are degrees, Euler XYZ, in the bone's parent frame.
  - Document space is +X forward, +Y left and +Z up. A leg swings forward with a negative turn about Y, and a left arm rises with a positive turn about X.
- `space: "world"` reads rotate as the bone's world orientation and translate as the world point its joint should reach.
- `mirror: true` keys the other side's bones too.
- `ik_reach {clip, ms, end, target}` puts a hand or foot on a point by turning its limb, and keys the limb. With `plant: {from_ms, to_ms}` the end holds still for the whole range: a foot through its stance. The result says how far the end still misses; a large miss means the point is out of reach.
  - `pole: [x, y, z]` is a world point the knee or elbow swings toward; `orientation` is the end's world rotation (as `rotate` reads it).
  - The result names the joints it keyed, says `reached` or `clamped`, and gives the miss per time and the end's rotation.
- `prop_hold {clip, prop, hands, grip_ms}` (through `command_run`) keeps two hands on a weapon. Each hand's grip is its frame in the prop's at `grip_ms` (or `grips: {hand: {at, rotate}}` in the prop's frame). At every time the prop or an arm is keyed (or within `from_ms`..`to_ms`, or at `ms`), each arm reaches for its grip, and the forearm's twist is spread over its twist bones (0.4 and 0.8 by default, `twist_shares` to change).
  - A hand the prop hangs from or rides carries it and is left alone.
  - The result gives each hand's miss per time, its forearm twist and its wrist bend and twist. A miss that grows over a range means the prop goes where the arm cannot follow: move the prop's keys, not the arm's.

## Cycles

`clip_edit` has three helpers for loops:

- `seamless`: the last pose becomes the first, and the keys just before the end ease toward it.
- `mirror_pose {ms}`: the pose at that time is copied onto the other side.
- `offset_half {side}`: one side runs half a cycle later, so one leg's step becomes the other's.

A walk is quickest built from one leg's swing: key it, `mirror_pose` it onto the other leg, `offset_half` the other side, then `seamless`.

## More from clips

- `clip_edit {op: "from_pose", name, from_clip, ms}` makes a clip keyed with another clip's pose: a Death's last frame as a Decay's first.
- `copy_pose {from_clip, from_ms, clip, ms, nodes?, mirror?}` keys a pose from one time onto another; `mirror: true` lands it on the other side. `from_clip` may be a global loop: it gives the channels it runs, an animation the rest.
- `mirror {clip}` plays a whole clip with the sides swapped: a left-handed Attack from a right-handed one.
- `reduce {clips?, percent?}` drops every key the curves do not need, within `percent` of the model's height (0.1 by default).
- `fit_curves {clips?, nodes?, percent?, curve?, worth_percent?, refine?, dry_run?}` lifts a StarCraft II or Warcraft III model's lines of keys to Hermite or Bezier curves that play the same within `percent` of its height (0.5 by default); a track is lifted only where its curve stores at most `worth_percent` (75) of its keys' numbers; `refine` trades time for some fewer keys. Under Warcraft III a track runs through every clip, so both work on all of them and `clips` is refused. `bake_curves {clips?, nodes?}` turns curves back into lines.
- `set {record: {clip}, fields}` writes a clip's own fields as `record_get` reads them: `moveSpeed`, `rarity`, the extents.

## Any track

`track_edit` keys every animated track, not only a bone's translate, rotate and scale:

- `key {clip, ms, target, value}`: `target` is the track as `scene_query {kind: "tracks"}` lists it, such as `{node: "Bone_Head", channel: "visibility"}`, `{material, layer: 0, channel: "alpha"}`, `{mesh, section: 0, channel: "color"}` or a light's `intensity`. The value is the track's own: alpha 0 to 1, visibility 0 or 1, a colour `[r, g, b]` from 0 to 1, a rotation in degrees.
- `animate {clip, target, controller}` sets the interpolation: step, linear, hermite, tcb or bezier (a rotation takes no Bezier). A keyed track converts in every clip; under StarCraft II, in `clip` alone.
- `tangents {in, out}` and `tcb {tension, continuity, bias}` shape one key; `flatten` and `linearize` shape many.
- `move`, `copy {by_ms}` and `scale {what: time | value, factor}` work on a track's keys, or a node's (`node` and `channels` instead of `target`).
- `default {target, value, name_contains?, replace?}` holds one value through every animation, or through those whose name contains a word: `value: 0` everywhere, then `value: 1, name_contains: "Alternate"`, sets up a part only the alternate form shows. An animation whose keys change the value keeps them unless `replace: true`.
- `clear {target, clip? | name_contains?}` erases every key of a track: in every clip, global loops included, which leaves it animated nowhere and playing its rest (the way to stop animating a transform, which takes no None); in one `clip`; or in the animations whose name contains a word.

## Events

An event node fires a sound, a splat or a spawn at a time. `node_edit {op: "add", kind: "event", name}` makes one, named as the game's event tables name them. `clip_edit {op: "event_add", clip, node, ms}` fires it; `event_move {by_ms}` and `event_remove` change the firings.

## Checking

- `pose_query {clip, frames | ms, nodes}` gives world positions and rotations. It also measures:
  - `foot_slide {node, from_ms, to_ms}`: how far a planted foot moves on the ground;
  - `loop_seam`: how far the last frame is from the first;
  - `metrics: ["bend", "twist", "reach", "inside"]`: each node's swing and twist from rest against its parent (degrees), a limb end's reach (1 is straight), and its signed distance to the body's surface (negative is inside: a hand through the chest);
  - `pairs: [[a, b], ...]`: the distance between two nodes at each time, such as two hands on one hilt.
- `validate {domains: ["anim"]}` reports empty clips, keys past the end, loop seams, names the game does not play, and the 255 cap.
- `render {clip, frames: 8, bones: true}` draws a filmstrip on the agent's own copy. Rendering never moves the user's playback.
  - `focus: [hands]` closes the camera in on those nodes over every frame.
  - `trail: {node, offset?}` draws where a node, or a point it carries, goes over the clip: `offset` in the node's frame reaches a blade's tip (`scene_query`'s `conventions` give its axis).
  - `clips: [a, b]` draws a row per clip, such as a clip above its edited copy.
  - `compare: "cp1"` draws a checkpoint taken with `snapshot: "document"` above the clip as it is now, from the same camera.
- `physics_sim {op: "test", render: true}` adds a strip of the run it measured.
