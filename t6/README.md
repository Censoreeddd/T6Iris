# T6iris (Black Ops II multiplayer, Redacted)

The Black Ops II binding of Iris Studio, built as a plugin for the Redacted LAN client: `T6iris.Red32n`, which
Redacted loads from the game's `Plugins` folder. Status: **Phase 2, overlay only.** The editor should open over the
main menu with F1. Nothing reads or changes the game yet, demos don't play, and the cameras do nothing.

## What's in here

| File | What it does |
| --- | --- |
| `src/Entrypoint.cpp`, `src/T6iris.def` | The plugin functions Redacted calls (`PreInit`, `PostInit`, ...). `PreInit` starts the mod's thread in `t6mp*.exe` only. |
| `src/T6Interface.hpp` | Every method core requires, as stubs. Each `TODO(T6)` says what replaces it and in which phase. |
| `hello/` | A standalone plugin that only logs. Run it first. |

BO2 renders with **Direct3D 11**, not 9 (the hello plugin showed `d3d9.dll` never loads), so core gained a D3D11
path, chosen per game by `GameInterface::GetGraphicsApi()`:

| In core | What it does |
| --- | --- |
| `src/D3D11.cpp/.hpp` | Hooks `IDXGISwapChain::Present` and `ResizeBuffers`, found through a swap chain of its own made for a moment. The game's device, context and window come from its swap chain at its first frame. Draws the UI, copies the frame for the game view, loads images. |
| `src/Renderer.cpp/.hpp` | What the UI needs from the graphics API, for D3D9 and D3D11. The D3D9 side calls exactly what the UI called before, so T5iris is unchanged. |
| `src/Types/GraphicsApi.hpp` | `D3D9` or `D3D11`; T6 says `D3D11`. |

`UIManager`, `GameView`, `UIImage` and `Mod` now go through `Renderer` instead of calling D3D9 directly. Also changed:
`T6` in `core/src/Types/Game.hpp`, `T6iris` in `core/src/Version.hpp`, and the `t6` project in `IWXMVM.sln`.

On D3D11 the campath's line and nodes and the orbit camera's axes are drawn by ImGui over the game view (`GraphicsManager::DrawOverlay`): nodes can be clicked to select them, but there's no gizmo and no depth, so they show through walls. Not on D3D11 yet: the gizmos, the actors' rings and paths, capture, the depth buffer and ReShade.

## Step 1: the hello plugin

1. Close the game. Copy `hello/IrisT6Hello.Red32n` (prebuilt with MinGW, or build it with `hello/build-msvc.bat`) into
   `<game folder>\Plugins\`.
2. Start the game the way you normally start Redacted and wait for the main menu. Then close it.
3. Open `IrisT6Hello.log` next to the game's executable. It shows:
   - which exports Redacted's loader (`steam_api.dll`) looks up; it requires `SendMessageB`;
   - whether Redacted loaded the plugin at all (no log file means it didn't);
   - which executable runs (`t6mp.exe` or `t6mpv43.exe`);
   - the order of `PreInit`, `PostInit` and the info calls, and their threads;
   - when `d3d9.dll` and the game window appear, and the window's class name.
4. Delete `IrisT6Hello.Red32n` from `Plugins` afterwards.

## Step 2: T6iris

Build from an x86 Native Tools prompt, with the DirectX SDK (June 2010) and `DXSDK_DIR` set, as for T5iris:

```
MSBuild IWXMVM.sln /t:t6 /p:Configuration=Debug /p:Platform=x86 /p:BO2Dir="F:\Games\bo2_game_files_test"
```

`/p:BO2Dir` copies `T6iris.Red32n` into that game's `Plugins` folder after the build (close the game first).

Start the game. A console window opens with the mod's log. You should see, in order:

```
Loading T6iris 1.0
Hooked D3D11 (Present at ..., ResizeBuffers at ...)
T6: no game hooks yet (overlay only)
Initialized T6iris!
Found the game's D3D11 swap chain: 1920x1080, format ..., 1 sample(s), window class '...'
Initializing ImGui_ImplDX11 with D3D11 Device ...
Initialized UI
```

Press F1 at the main menu for the editor.

**If it stops early:**
- No "Found the game's D3D11 swap chain" line: the game's frames don't reach the hooked `Present`. Send the log.
- The editor draws but the game view is black or see-through: send the swap chain line (its format and sample
  count decide how the frame is copied).
- ReShade or another D3D11 wrapper: not supported yet; remove it if anything looks wrong.
- The overlay draws but the mouse also turns the game: expected, `SetMouseMode` is still a stub.
- A crash: send the console log and `IrisT6Hello.log`.

## Unverified

Confirmed by the hello plugin's log: Redacted's loader (`steam_api.dll`) looks up nine exports (`Uninit`, `PreInit`,
`PostInit`, `AuthorInfo`, `ExtendedInfo`, `OfficialMod`, `DependencyCount`, `GetDependency`, `SendMessageB`) and stops
without `SendMessageB`. It calls `DependencyCount`, `AuthorInfo`, `PreInit` (about 0.5 s in, before any window or
device) and `PostInit` on the main thread, and `Uninit` at exit. Still inferred: what `SendMessageB` is passed, and
that `OfficialMod` returning 0 is fine (it isn't called with `AllowUnofficial = 1`).

Also unverified until it runs in the game: the D3D11 overlay as a whole (it was syntax-checked with MinGW, not built
with MSVC or run), and the film file extension (`GetDemoExtension`).

The D3D11 path needs `d3dx11_43.dll` and `d3dcompiler_43.dll` from the DirectX June 2010 runtime, the same runtime
T5iris already needs for `d3dx9_43.dll`.
