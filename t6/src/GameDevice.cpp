#include "StdInclude.hpp"
#include "GameDevice.hpp"

namespace IWXMVM::T6::GameDevice
{
    namespace
    {
        constexpr std::size_t END_SCENE_INDEX = 42;

        std::atomic<IDirect3DDevice9*> capturedDevice = nullptr;

        typedef HRESULT(__stdcall* EndScene_t)(IDirect3DDevice9* device);
        EndScene_t originalEndScene = nullptr;

        HRESULT __stdcall CaptureEndScene(IDirect3DDevice9* device)
        {
            IDirect3DDevice9* expected = nullptr;
            capturedDevice.compare_exchange_strong(expected, device);
            return originalEndScene(device);
        }

        bool WriteVTableSlot(void** slot, void* value)
        {
            DWORD oldProtect = 0;
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect))
                return false;
            *slot = value;
            VirtualProtect(slot, sizeof(void*), oldProtect, &oldProtect);
            FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
            return true;
        }

        struct WindowSearch
        {
            DWORD processId;
            HWND found;
        };

        BOOL CALLBACK FindWindowOfProcess(HWND window, LPARAM parameter)
        {
            auto& search = *reinterpret_cast<WindowSearch*>(parameter);

            DWORD processId = 0;
            GetWindowThreadProcessId(window, &processId);
            if (processId != search.processId || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) != nullptr)
                return TRUE;

            char className[256]{};
            GetClassNameA(window, className, static_cast<int>(std::size(className)));
            // the mod's own console, which core opens before it looks for the game
            if (_stricmp(className, "ConsoleWindowClass") == 0)
                return TRUE;

            RECT rect{};
            if (!GetClientRect(window, &rect) || rect.right - rect.left <= 0 || rect.bottom - rect.top <= 0)
                return TRUE;

            search.found = window;
            return FALSE;
        }
    }  // namespace

    HWND FindGameWindow()
    {
        WindowSearch search{GetCurrentProcessId(), nullptr};
        EnumWindows(FindWindowOfProcess, reinterpret_cast<LPARAM>(&search));

        static bool logged = false;
        if (search.found && !logged)
        {
            logged = true;
            char className[256]{};
            char title[256]{};
            GetClassNameA(search.found, className, static_cast<int>(std::size(className)));
            GetWindowTextA(search.found, title, static_cast<int>(std::size(title)));
            LOG_INFO("Found the game window: class '{}', title '{}'", className, title);
        }
        return search.found;
    }

    void WaitForGameWindow()
    {
        if (FindGameWindow())
            return;

        LOG_INFO("Waiting for the game window...");
        while (!FindGameWindow())
            Sleep(100);
    }

    IDirect3DDevice9* CaptureDevice(std::chrono::milliseconds timeout)
    {
        if (auto device = capturedDevice.load())
            return device;

        // A device of our own, only for its vtable, which d3d9.dll shares with the game's device. Core's D3D9 hooks
        // rely on the same thing.
        IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
        if (!d3d)
        {
            LOG_ERROR("Direct3DCreate9 failed, so the game's device can't be found");
            return nullptr;
        }

        D3DPRESENT_PARAMETERS parameters{};
        parameters.Windowed = TRUE;
        parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
        IDirect3DDevice9* dummy = nullptr;
        const auto result =
            d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, GetDesktopWindow(),
                              D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &parameters,
                              &dummy);
        if (FAILED(result) || !dummy)
        {
            d3d->Release();
            LOG_ERROR("Creating a dummy D3D9 device failed ({:#x}), so the game's device can't be found",
                      static_cast<std::uint32_t>(result));
            return nullptr;
        }

        auto vtable = *reinterpret_cast<void***>(dummy);
        dummy->Release();
        d3d->Release();

        originalEndScene = reinterpret_cast<EndScene_t>(vtable[END_SCENE_INDEX]);
        if (!WriteVTableSlot(&vtable[END_SCENE_INDEX], reinterpret_cast<void*>(&CaptureEndScene)))
        {
            LOG_ERROR("Couldn't write to the D3D9 vtable, so the game's device can't be found");
            return nullptr;
        }

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!capturedDevice.load() && std::chrono::steady_clock::now() < deadline)
            Sleep(10);

        // back as it was before core hooks EndScene itself. A frame still inside CaptureEndScene calls the original
        // through originalEndScene, which stays valid.
        WriteVTableSlot(&vtable[END_SCENE_INDEX], reinterpret_cast<void*>(originalEndScene));

        const auto device = capturedDevice.load();
        if (device)
            LOG_INFO("Captured the game's D3D9 device at {}", static_cast<void*>(device));
        else
            LOG_ERROR("The game drew no frame through d3d9.dll's EndScene within {} ms. With ReShade or another D3D9 "
                      "wrapper the game's device has a vtable of its own; its address then has to come from a "
                      "signature instead.",
                      timeout.count());
        return device;
    }

    IDirect3DDevice9* GetDevice()
    {
        return capturedDevice.load();
    }

    uintptr_t GetWindowProcedure(HWND window)
    {
        if (!window)
            return 0;
        return IsWindowUnicode(window) ? static_cast<uintptr_t>(GetWindowLongPtrW(window, GWLP_WNDPROC))
                                       : static_cast<uintptr_t>(GetWindowLongPtrA(window, GWLP_WNDPROC));
    }
}  // namespace IWXMVM::T6::GameDevice
