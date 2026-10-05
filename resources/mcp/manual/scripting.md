# Scripting

How to run many edits, reads and sums in one call with `script_run`.

## The model

- `script_run {code, args?}` runs a Lua 5.4 chunk inside the editor. Every command it runs is the same registry command a tool call runs, checked against the same schema.
- The whole script is **one undo step**, labelled `MCP: script <label>`. An error rolls everything back (`atomic: false` keeps what ran before it). `dry_run: true` reports what it would do and keeps nothing. `check_only: true` only compiles.
- A script runs while the editor waits: **2 s** by default, 4 s at most with the editor open (`timeout_ms`), 64 MB (`memory_mb`). Past either, or on Stop, it ends and nothing is kept.
- `return` a value to get it back as JSON in `result`. `print(...)` lines come back in `log`.

## Calling commands

- `cmd.<name>{...}` runs a registry command and returns its result as a table; the result's `summary` is the sentence a tool call would say. A failure raises the command's own message at your line: `script:12: cmd.pose_key: ...`.
- `cmd.try.<name>{...}` returns `ok, result_or_message` instead of raising.
- `return cmd.x{...}` is a Lua tail call: its error has no line of yours to point at. `local r = cmd.x{...} return r` keeps it.
- `tool.<name>{op = "...", ...}` runs a router or a direct tool: `tool.node_edit{op = "rename", node = "Bone_Head", name = "Head"}`.
- Every command is listed at `whiteout://manual/lua-api`, with its arguments; `command_find {name}` shows one's whole schema.
- Not inside a script: `history`, `doc_*`, `render`, `edit_batch`, `command_run`, files, and jobs (heat skinning, a bake, retopology). Return, then call those as tools.

## Values

- Numbers: an integer stays an integer up to 2^53; anything else is a float. NaN and infinity are refused. Inside the editor every number is exact, but the reply prints numbers to 9 significant digits: return an integer past a billion as a string when every digit matters.
- A table with keys `1..n` is a JSON array; one with string keys is an object; mixed keys are refused, and the error names the path (`bones.hand.rotate[2]`).
- An empty table takes the shape the command's schema gives that argument. Where it gives none, `wf.array{}` or `wf.object{}` decides.
- JSON `null` reads as `nil` in an object, and as `wf.null` in an array, so the array keeps its length.
- Reads are copies taken when they ran. A read after a write sees the write.

## Helpers

- `args`: this call's `args`, so one script can be run again with other inputs.
- `progress(done, total, text)` sends a progress notification while the script runs.
- `wf.clock()`: seconds since the script started.
- `wf.math` (also `require("wf_math")`) works in the tools' conventions: +X forward, +Y left, +Z up; quaternions `{x, y, z, w}`; Euler XYZ in degrees, as `rotate` reads.
  - vec3: `add`, `sub`, `scale`, `dot`, `cross`, `length`, `distance`, `normalize`, `lerp`;
  - quat: `quat_from_euler`, `euler_from_quat`, `quat_axis_angle`, `quat_mul`, `quat_conjugate`, `quat_between`, `rotate`, `slerp`;
  - mat4 (row vectors): `mat4_compose`, `mat4_mul`, `transform_point`; and `near` for comparing.

## An example

```lua
-- args = {clip = "Attack", bone = "bone_arm_right", times = {0, 200, 400}, angle = 30}
for i, ms in ipairs(args.times) do
  cmd.pose_key{clip = args.clip, ms = ms, bones = {[args.bone] = {rotate = {0, 0, args.angle * i}}}}
end
local pose = cmd.pose_query{clip = args.clip, ms = args.times, nodes = {args.bone}}
return {keyed = #args.times, last = pose.samples[#pose.samples].nodes[1].rotation_deg}
```

## Notes

- One script, one answer: the seed of `math.random` is `seed` (1 by default), and table order is fixed. Iterating a table keyed by tables still follows their addresses: sort when order matters.
- A pattern like `.-.-.-x` on a very long string can run for a long time in C, past the budget; keep patterns simple.
- No `io`, `os`, `debug`, `package` or `coroutine`; `load` takes text only; `require` loads only the shipped modules.
