#pragma once
#include "StdInclude.hpp"

// Finds the game's window and Direct3D 9 device without any of the game's addresses, so the editor's overlay can come
// up in BO2 before a single signature has been found. Once the game's device pointer is located by signature (as
// T5's d3d9DevicePointer is), these become a fallback.
namespace IWXMVM::T6::GameDevice
{
    // The game's top-level window: the first visible window of this process that isn't a console. Its class name is
    // logged the first time it's found, which is what a signature-free lookup by class would use later.
    HWND FindGameWindow();

    // Blocks until the game's window exists.
    void WaitForGameWindow();

    // Blocks until the game draws a frame, then returns the device it drew with. It swaps the EndScene slot of the
    // device's vtable for a moment and puts it back once a frame has come through, before core installs its own
    // hooks. Returns null when no frame came within the timeout, as with ReShade, whose device has its own vtable.
    IDirect3DDevice9* CaptureDevice(std::chrono::milliseconds timeout);

    // The device captured last, null before one has been.
    IDirect3DDevice9* GetDevice();

    // The window procedure of the game's window, as an address MinHook can hook: the real function, not the handle
    // GetWindowLongPtr gives for a window of the other character set.
    uintptr_t GetWindowProcedure(HWND window);
}  // namespace IWXMVM::T6::GameDevice
