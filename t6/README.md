# T6iris (Black Ops II multiplayer, Redacted)

The Black Ops II binding of Iris Studio, built as a plugin for the Redacted LAN client: `T6iris.Red32n`, which
Redacted loads from the game's `Plugins` folder. Status: **Phase 2, overlay only.** The editor should open over the
main menu with F1. Nothing reads or changes the game yet, demos don't play, and the cameras do nothing.

## What's in here

| File | What it does |
| --- | --- |
| `src/Entrypoint.cpp`, `src/T6iris.def` | The plugin functions Redacted calls (`PreInit`, `PostInit`, ...). `PreInit` starts the mod's thread in `t6mp*.exe` only. |
| `src/T6Interface.hpp` | Every method core requires, as stubs. Each `TODO(T6)` says what replaces it and in which phase. |
| `src/GameDevice.cpp/.hpp` | Finds the game's window and D3D9 device with no game addresses: it swaps `EndScene` in the device vtable until one frame is drawn, then restores it. |
| `hello/` | A standalone plugin that only logs. Run it first. |

Also changed outside this folder: `T6` in `core/src/Types/Game.hpp`, `T6iris` in `core/src/Version.hpp`, and the `t6`
project in `IWXMVM.sln`.

## Step 1: the hello plugin

1. Close the game. Copy `hello/IrisT6Hello.Red32n` (prebuilt with MinGW, or build it with `hello/build-msvc.bat`) into
   `<game folder>\Plugins\`.
2. Start the game the way you normally start Redacted and wait for the main menu. Then close it.
3. Open `IrisT6Hello.log` next to the game's executable. It shows:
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
Found the game window: class '...', title '...'
Captured the game's D3D9 device at 0x...
Hooked D3D9
T6: no game hooks yet (overlay only)
Initialized T6iris!
```

Press F1 at the main menu for the editor.

**If it stops early:**
- "drew no frame ... within 30000 ms": ReShade or another D3D9 wrapper is installed. Remove it for now.
- The overlay draws but the mouse also turns the game: expected, `SetMouseMode` is still a stub.
- A crash: send the console log and `IrisT6Hello.log`.

## Unverified

These are inferred from disassembling `ExtendedConsole.Red32n`, not from Redacted's documentation:
- that the plugin interface is exactly these eight functions, cdecl;
- that `OfficialMod` returning 0 is fine with `AllowUnofficial = 1`.

Also unverified: that the game shares d3d9.dll's device vtable (no wrapper), and the film file extension
(`GetDemoExtension`).
