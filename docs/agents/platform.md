# Platform gotchas (learned the hard way)

[`AGENTS.md`](../../AGENTS.md) holds the rules most tasks need and says when to
read this file.

- **Vulkan gfx backend compiles on Windows too** (the viewer offers it beside
  D3D12/D3D11), so the Windows SDK install must include the **VMA** component
  (`com.lunarg.vulkan.vma` → `Include/vma/vk_mem_alloc.h`); the default silent
  install omits it. `vulkan-1.dll` itself is driver-provided, so it isn't
  bundled.
- **CornSyrup is a prebuilt shared library** (`externals/CornsyrupLib`, linked
  by `WhiteoutFlakesConvert`), loaded at start, and its builds read `cfxlib/`
  beside it or the exe. The viewer's POST_BUILD and `wdx_add_test` stage both;
  a new program linking `WhiteoutFlakesConvert` must too, or it will not start.
- **macOS `.app` codesign rejects non-code files under `Contents/MacOS/`.**
  Bundled assets (`lang/`, `fonts/`) must install into `Contents/Resources/`;
  the asset lookup resolves there on macOS.
- **Release exe is GUI-subsystem** (`/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`,
  non-Debug MSVC) so no console window appears for users. Debug keeps the
  console. `stdout`/`stderr` are captured into the in-app **Log Console**
  (Debug menu) via `tools/common/log_console.*`.
- **stdout belongs to the protocol under `--mcp-stdio`.** `main()` calls
  `mcp::TakeStdioFds` first: it keeps fds 0/1 for the transport and points fd 1
  at stderr. The Log Console echoes to whatever stdout it saves, so
  `LogConsole::Begin()` must stay after that call, and nothing before it may
  write to stdout, or the client reads a broken JSON-RPC frame.
- **A Lua binding never raises while a C++ object is alive.** `wdx_lua` is
  built with `LUA_USE_LONGJMP`, so a `lua_error` in a C function longjmps past
  every destructor in its frame. The bindings in `mcp/lua_runner.cpp` return a
  status instead and the Lua prelude raises at the script's line; the memory
  cap is granted inside a binding (`Budget::inBinding`) so that no push raises
  either.
