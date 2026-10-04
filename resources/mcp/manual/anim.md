# Animation

How to make and fix clips with `clip_edit`, `pose_key`, `ik_reach` and `pose_query`.

## Clips

- `clip_edit {op: "add", name, duration_ms, looping}` makes a clip.
- Warcraft III plays sequences by the first word of the name: Stand, Walk, Attack, Spell, Death, Birth, Portrait, and so on. Variants add words, like "Stand 2" or "Attack Slam".
- A model holds at most 255 sequences.
- Times are milliseconds inside the clip.

## Posing

- `pose_key {clip, ms, bones: {handle: {rotate | translate | scale}}}` keys a whole pose in one undo step.
  - Rotations are degrees, Euler XYZ, in the bone's parent frame.
  - Document space is +X forward, +Y left and +Z up. A leg swings forward with a negative turn about Y, and a left arm rises with a positive turn about X.
- `space: "world"` reads rotate as the bone's world orientation and translate as the world point its joint should reach.
- `mirror: true` keys the other side's bones too.
- `ik_reach {clip, ms, end, target}` puts a hand or foot on a point by turning its limb, and keys the limb. With `plant: {from_ms, to_ms}` the end holds still for the whole range: a foot through its stance. The result says how far the end still misses; a large miss means the point is out of reach.

## Cycles

`clip_edit` has three helpers for loops:

- `seamless`: the last pose becomes the first, and the keys just before the end ease toward it.
- `mirror_pose {ms}`: the pose at that time is copied onto the other side.
- `offset_half {side}`: one side runs half a cycle later, so one leg's step becomes the other's.

A walk is quickest built from one leg's swing: key it, `mirror_pose` it onto the other leg, `offset_half` the other side, then `seamless`.

## Checking

- `pose_query {clip, frames | ms, nodes}` gives world positions and rotations. It also measures:
  - `foot_slide {node, from_ms, to_ms}`: how far a planted foot moves on the ground;
  - `loop_seam`: how far the last frame is from the first.
- `validate {domains: ["anim"]}` reports empty clips, keys past the end, loop seams, names the game does not play, and the 255 cap.
- `render {clip, frames: 8, bones: true}` draws a filmstrip on the agent's own copy. Rendering never moves the user's playback.
