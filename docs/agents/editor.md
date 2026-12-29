# Editor rules

Rules for work in `tools/editor/` and the guide. [`AGENTS.md`](../../AGENTS.md)
holds the rules most tasks need and says when to read this file.

## Commands

- **A new edit verb registers a command** in `tools/editor/edit/commands/`
  (a schema, a summary, one undo step). The MCP server reaches it through the
  registry (`command_run`, `edit_batch`, `?ext=all`); only a curated tool needs
  MCP code. See [`MCP.md`](../../specs/MCP.md).

## Viewport options

- **A workspace's display option is a row of its viewport profile**
  (`tools/editor/edit/viewport_profile.h`): the viewport bar draws it,
  and the workspace's wheel repeats it at the pointer. Never a ribbon button
  or a panel checkbox, and a row a workspace has no use for is absent from its
  list, not greyed. Each workspace remembers its own view, and
  `ViewerApp::ApplyViewport` alone tells the renderer what the main view
  draws. See [`VIEWPORT_MENU_REDESIGN.md`](../../specs/VIEWPORT_MENU_REDESIGN.md).

## Headers and the precompiled header

- **Headers stay narrow** ([`COMPILE_TIME_PLAN.md`](../../specs/COMPILE_TIME_PLAN.md)). A
  header includes what it holds by value and forward-declares the rest.
  `edit_session.h`, `documents/document.h`, `edit_document.h` and
  `app/viewer_app.h` name their parts and include none of them: a file that
  reads a part includes that part's header. So a workspace's state goes in its
  own header (`edit/skin_state.h`, `edit/uv_state.h`, …) — or, when new, in a
  session slot, `EditSession::State<T>()`, with no edit to the session at all —
  and a feature's per-tab state is a struct `DocumentState` points at. A new
  edit kind is its header, its place in `EditStep`, and its `Commit` line in
  `edit_session.cpp`. `python scripts/include-graph.py check` (the
  `include_budget` test) fails when one of those headers grows back.
- **The precompiled header holds only what this repo does not edit**: the STL
  and Dear ImGui (`WDX_VIEWER_PCH`). Never a project or WhiteoutLib header.

## Interface colours

- **The interface is dark or light** (Preferences ▸ Themes: Midnight and Carbon
  are dark, with any colour theme). A colour written into UI code is right under one of the two at most.
  On a panel, take the style's colours, or pass an ink picked for dark through
  `ui::ChromeInk` (`tools/common/imgui_palette.h`). Where a view draws in a
  colour theme's colours (a timeline's keys, a curve, a strip of bars), its
  ground is a well from the same header, which stays dark under both. Shoot a
  new panel with `--ui-shot-interface light` and `carbon` as well.

## Icons

`ICON_ART_DIRECTION.md` says what an icon looks like and when it has a colour.
A new one:

- Its enumerator goes at the end of `Icon` (`tools/common/icon.h`), with a
  comment that says what it shows; its row at the end of `kIcons`
  (`tools/common/icons/draw_icon.cpp`), with its `IconRole`; its drawing in the
  family's file beside it, declared in `drawings.h`.
- It is drawn with the pen (`icons/pen.h`) and nothing else, in the pen's three
  tones. Ink is a thin outline; the mark, one at most, is solid and is the part
  the command acts on. No part to point at means no mark and `IconRole::None`.
- `icon_rules_test` holds the size, the room, the weight, the gap round the mark
  and that no two are alike. It cannot see what a shape reads as: look at it at
  16, 20 and 30 px, in ink alone, beside the icons it will stand next to
  (`--ui-shot-panel icons` draws them all).
- A command shares another's icon only when both have the same role and they
  never stand in the same ribbon group or panel section.

## Corn fitter

- **The corn fitter is a pipeline of stages** (`tools/editor/export/corn_fit/`,
  [`CORN_FIT_REDESIGN.md`](../../specs/CORN_FIT_REDESIGN.md)). A new step of the fit is a
  function over a draft in a file of its own, and a row in its table
  (`corn_fit.cpp` for an effect, `fit_layer.cpp` for a layer, `layer_looks.cpp`
  for a renderer, `host_cross.cpp` for a host's node); what it hands on is a
  documented field of the draft, and a choice between whole ways of doing one
  thing is a strategy (`LayerRole`, `BirthSource`). A reading of a layer is a
  member of `LayerClassifier` (`corn_dag/classifier.h`) and its call in
  `Classify`; a form a stream may take is a row of `kFormRules`. A number with
  a meaning has a name (`kPascalCase`, its literal's type and value), in a
  header once two files hold it. Never forty more lines in an old stage:
  `python scripts/corn-fit-budget.py check` (the `corn_fit_budget` test) fails
  when a file or function passes its ceiling. A change that should not change
  what is exported is proved with `corn_sc2_export_test "[.corn-fit-digest]"`,
  which hashes every corpus effect's fit and export: the same file before and
  after.

## User guide

`guide/` is the viewer's user guide, as sources; `AGENTS.md` says how it is
built and what `guide_check` tests.

- Its prose is `guide/strings/<lang>/` in the same 11 languages with the same
  keys: a string edited in English is edited in all 11, each in the words its
  `_shell.json` lists under `_terms`.
