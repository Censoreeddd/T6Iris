#include "StdInclude.hpp"
#include "D3D11.hpp"

#include "MinHook.h"

#include "Mod.hpp"
#include "UI/UIManager.hpp"
#include "Utilities/HookManager.hpp"

namespace IWXMVM::D3D11
{
    namespace
    {
        // IDXGISwapChain's vtable: IUnknown (3), IDXGIObject (4), IDXGIDeviceSubObject (1), then Present and on
        constexpr std::size_t PRESENT_INDEX = 8;
        constexpr std::size_t RESIZE_BUFFERS_INDEX = 13;

        typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags);
        Present_t Present = nullptr;
        typedef HRESULT(__stdcall* ResizeBuffers_t)(IDXGISwapChain* swapChain, UINT bufferCount, UINT width,
                                                     UINT height, DXGI_FORMAT format, UINT flags);
        ResizeBuffers_t ResizeBuffers = nullptr;

        // The game's, all touched on its render thread only (Present, ResizeBuffers), once the first frame came
        IDXGISwapChain* gameSwapChain = nullptr;  // not held: the game owns it
        std::atomic<HWND> gameWindow = nullptr;
        ID3D11Device* device = nullptr;          // held
        ID3D11DeviceContext* context = nullptr;  // held
        ID3D11RenderTargetView* backBufferView = nullptr;
        ID3D11BlendState* opaqueBlendState = nullptr;
        // the swap chain of the frame being drawn, null outside one
        IDXGISwapChain* frameSwapChain = nullptr;

        std::atomic<bool> unloadRequested = false;
        std::atomic<bool> releasedForUnload = false;

        template <typename T>
        void SafeRelease(T*& object)
        {
            if (object)
            {
                object->Release();
                object = nullptr;
            }
        }

        // The format a view of a back buffer of this format reads it in: a typeless one has none of its own
        DXGI_FORMAT ViewFormat(DXGI_FORMAT format)
        {
            switch (format)
            {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    return DXGI_FORMAT_B8G8R8A8_UNORM;
                case DXGI_FORMAT_B8G8R8X8_TYPELESS:
                    return DXGI_FORMAT_B8G8R8X8_UNORM;
                case DXGI_FORMAT_R10G10B10A2_TYPELESS:
                    return DXGI_FORMAT_R10G10B10A2_UNORM;
                case DXGI_FORMAT_R16G16B16A16_TYPELESS:
                    return DXGI_FORMAT_R16G16B16A16_FLOAT;
                default:
                    return format;
            }
        }

        void ReleaseBackBufferView()
        {
            SafeRelease(backBufferView);
        }

        bool CreateBackBufferView(IDXGISwapChain* swapChain)
        {
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return false;

            D3D11_TEXTURE2D_DESC desc{};
            backBuffer->GetDesc(&desc);

            D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
            viewDesc.Format = ViewFormat(desc.Format);
            viewDesc.ViewDimension =
                desc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
            const auto result = device->CreateRenderTargetView(backBuffer, &viewDesc, &backBufferView);
            backBuffer->Release();
            if (FAILED(result))
            {
                LOG_ERROR("Couldn't make a render target of the back buffer ({:#x})", static_cast<std::uint32_t>(result));
                return false;
            }
            return true;
        }

        void ReleaseDevice()
        {
            ReleaseBackBufferView();
            SafeRelease(opaqueBlendState);
            SafeRelease(context);
            SafeRelease(device);
        }

        // Whether this swap chain is the game's: the first one to present is, and later one for the same window, which
        // the game makes when it restarts its renderer. Any other (an overlay's own) passes through.
        bool Adopt(IDXGISwapChain* swapChain)
        {
            if (swapChain == gameSwapChain)
                return true;

            DXGI_SWAP_CHAIN_DESC desc{};
            if (FAILED(swapChain->GetDesc(&desc)))
                return false;
            if (gameSwapChain && desc.OutputWindow != gameWindow.load())
                return false;

            ID3D11Device* swapChainDevice = nullptr;
            if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&swapChainDevice))))
                return false;  // a D3D10 or D3D12 swap chain, not the game's

            if (gameSwapChain)
            {
                LOG_INFO("The game made its swap chain again");
                ReleaseBackBufferView();
                if (swapChainDevice != device)
                {
                    LOG_INFO("...with a new device: the UI starts again on it");
                    if (UI::UIManager::Get().IsInitialized())
                        UI::UIManager::Get().ShutdownImGui();
                    ReleaseDevice();
                }
            }

            if (!device)
            {
                device = swapChainDevice;  // keeps GetDevice's reference
                device->GetImmediateContext(&context);
            }
            else
            {
                swapChainDevice->Release();
            }

            gameSwapChain = swapChain;
            gameWindow = desc.OutputWindow;

            char className[256]{};
            GetClassNameA(desc.OutputWindow, className, static_cast<int>(std::size(className)));
            LOG_INFO("Found the game's D3D11 swap chain: {}x{}, format {}, {} sample(s), window class '{}'",
                     desc.BufferDesc.Width, desc.BufferDesc.Height, static_cast<int>(desc.BufferDesc.Format),
                     desc.SampleDesc.Count, className);
            return true;
        }

        bool ReleaseIfUnloading()
        {
            if (!unloadRequested)
                return false;
            if (!releasedForUnload)
            {
                if (UI::UIManager::Get().IsInitialized())
                    UI::UIManager::Get().ShutdownImGui();
                ReleaseDevice();
                gameSwapChain = nullptr;
                releasedForUnload = true;
            }
            return true;
        }

        HRESULT __stdcall Present_Hook(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
        {
            if (ReleaseIfUnloading() || (flags & DXGI_PRESENT_TEST) || !Adopt(swapChain))
                return Present(swapChain, syncInterval, flags);

            frameSwapChain = swapChain;
            try
            {
                if (!UI::UIManager::Get().IsInitialized())
                    UI::UIManager::Get().Initialize(nullptr, gameWindow.load());

                if (backBufferView || CreateBackBufferView(swapChain))
                {
                    // the game's targets back as they were after the UI, which ImGui's backend doesn't do itself
                    ID3D11RenderTargetView* gameTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
                    ID3D11DepthStencilView* gameDepth = nullptr;
                    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets, &gameDepth);

                    context->OMSetRenderTargets(1, &backBufferView, nullptr);
                    UI::UIManager::Get().RunImGuiFrame();

                    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets, gameDepth);
                    for (auto& target : gameTargets)
                        SafeRelease(target);
                    SafeRelease(gameDepth);
                }
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("Drawing the UI over the D3D11 frame failed: {}", e.what());
            }
            frameSwapChain = nullptr;

            return Present(swapChain, syncInterval, flags);
        }

        // The back buffers can't be resized while anything holds them
        HRESULT __stdcall ResizeBuffers_Hook(IDXGISwapChain* swapChain, UINT bufferCount, UINT width, UINT height,
                                             DXGI_FORMAT format, UINT flags)
        {
            if (swapChain == gameSwapChain)
                ReleaseBackBufferView();
            return ResizeBuffers(swapChain, bufferCount, width, height, format, flags);
        }

        void SetOpaqueBlending(const ImDrawList*, const ImDrawCmd*)
        {
            if (!opaqueBlendState)
            {
                D3D11_BLEND_DESC desc{};
                desc.RenderTarget[0].BlendEnable = FALSE;
                desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                if (FAILED(device->CreateBlendState(&desc, &opaqueBlendState)))
                    return;
            }
            context->OMSetBlendState(opaqueBlendState, nullptr, 0xFFFFFFFF);
        }

        // A swap chain of our own for a moment, for the addresses of IDXGISwapChain's functions in dxgi.dll
        bool FindSwapChainFunctions(void*& present, void*& resizeBuffers)
        {
            WNDCLASSEXA windowClass{sizeof(windowClass)};
            windowClass.lpfnWndProc = DefWindowProcA;
            windowClass.hInstance = GetModuleHandleA(nullptr);
            windowClass.lpszClassName = "IrisD3D11Probe";
            RegisterClassExA(&windowClass);
            const HWND window = CreateWindowExA(0, windowClass.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                                nullptr, nullptr, windowClass.hInstance, nullptr);
            if (!window)
                throw std::runtime_error("Couldn't make a window for the D3D11 probe");

            DXGI_SWAP_CHAIN_DESC desc{};
            desc.BufferCount = 1;
            desc.BufferDesc.Width = 64;
            desc.BufferDesc.Height = 64;
            desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.OutputWindow = window;
            desc.SampleDesc.Count = 1;
            desc.Windowed = TRUE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

            IDXGISwapChain* swapChain = nullptr;
            ID3D11Device* probeDevice = nullptr;
            ID3D11DeviceContext* probeContext = nullptr;
            HRESULT result = E_FAIL;
            for (const auto driverType : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            {
                result = D3D11CreateDeviceAndSwapChain(nullptr, driverType, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                       &desc, &swapChain, &probeDevice, nullptr, &probeContext);
                if (SUCCEEDED(result))
                    break;
            }

            if (SUCCEEDED(result))
            {
                const auto vtable = *reinterpret_cast<void***>(swapChain);
                present = vtable[PRESENT_INDEX];
                resizeBuffers = vtable[RESIZE_BUFFERS_INDEX];
            }
            SafeRelease(swapChain);
            SafeRelease(probeContext);
            SafeRelease(probeDevice);
            DestroyWindow(window);
            UnregisterClassA(windowClass.lpszClassName, windowClass.hInstance);

            if (FAILED(result))
                LOG_ERROR("Couldn't make a D3D11 swap chain to find Present ({:#x})", static_cast<std::uint32_t>(result));
            return SUCCEEDED(result);
        }
    }  // namespace

    void Initialize()
    {
        void* present = nullptr;
        void* resizeBuffers = nullptr;
        if (!FindSwapChainFunctions(present, resizeBuffers))
            throw std::runtime_error("Failed to find the D3D11 swap chain's functions");

        // (D3D9::Hook initializes MinHook in a D3D9 game)
        if (const auto status = MH_Initialize(); status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
            throw std::runtime_error("Failed to initialize MinHook");

        HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(present), reinterpret_cast<std::uintptr_t>(Present_Hook),
                                reinterpret_cast<std::uintptr_t*>(&Present));
        HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(resizeBuffers),
                                reinterpret_cast<std::uintptr_t>(ResizeBuffers_Hook),
                                reinterpret_cast<std::uintptr_t*>(&ResizeBuffers));
        LOG_DEBUG("Hooked D3D11 (Present at {}, ResizeBuffers at {})", present, resizeBuffers);
    }

    HWND FindWindowHandle()
    {
        return gameWindow.load();
    }

    ID3D11Device* GetDevice()
    {
        return device;
    }

    ID3D11DeviceContext* GetContext()
    {
        return context;
    }

    std::optional<ImVec2> GetBackBufferSize()
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (!frameSwapChain || FAILED(frameSwapChain->GetDesc(&desc)))
            return std::nullopt;
        return ImVec2(static_cast<float>(desc.BufferDesc.Width), static_cast<float>(desc.BufferDesc.Height));
    }

    bool CaptureBackBuffer(GameViewTexture& target)
    {
        if (!frameSwapChain || !device)
            return false;

        ID3D11Texture2D* backBuffer = nullptr;
        if (FAILED(frameSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
            return false;

        D3D11_TEXTURE2D_DESC backBufferDesc{};
        backBuffer->GetDesc(&backBufferDesc);

        if (!target.texture || target.width != backBufferDesc.Width || target.height != backBufferDesc.Height ||
            target.format != backBufferDesc.Format)
        {
            Release(target);

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = backBufferDesc.Width;
            desc.Height = backBufferDesc.Height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = backBufferDesc.Format;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            viewDesc.Format = ViewFormat(backBufferDesc.Format);
            viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            viewDesc.Texture2D.MipLevels = 1;

            if (FAILED(device->CreateTexture2D(&desc, nullptr, &target.texture)) ||
                FAILED(device->CreateShaderResourceView(target.texture, &viewDesc, &target.view)))
            {
                LOG_ERROR("Couldn't make the game view's texture ({}x{}, format {})", desc.Width, desc.Height,
                          static_cast<int>(desc.Format));
                Release(target);
                backBuffer->Release();
                return false;
            }
            target.width = desc.Width;
            target.height = desc.Height;
            target.format = desc.Format;
        }

        if (backBufferDesc.SampleDesc.Count > 1)
            context->ResolveSubresource(target.texture, 0, backBuffer, 0, ViewFormat(backBufferDesc.Format));
        else
            context->CopyResource(target.texture, backBuffer);

        backBuffer->Release();
        return true;
    }

    void Release(GameViewTexture& target)
    {
        SafeRelease(target.view);
        SafeRelease(target.texture);
        target.width = target.height = 0;
        target.format = DXGI_FORMAT_UNKNOWN;
    }

    void DrawOpaqueImage(ImTextureID texture, ImVec2 size)
    {
        auto drawList = ImGui::GetWindowDrawList();
        drawList->AddCallback(SetOpaqueBlending, nullptr);
        ImGui::Image(texture, size);
        drawList->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }

    bool CreateTextureFromMemory(const std::uint8_t* data, std::uint32_t size, ImTextureID& texture,
                                 ImVec2& dimensions)
    {
        if (!device)
            return false;

        ID3D11ShaderResourceView* view = nullptr;
        if (FAILED(D3DX11CreateShaderResourceViewFromMemory(device, data, size, nullptr, nullptr, &view, nullptr)))
            return false;

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        ID3D11Texture2D* texture2D = nullptr;
        if (resource &&
            SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture2D))))
        {
            D3D11_TEXTURE2D_DESC desc{};
            texture2D->GetDesc(&desc);
            dimensions = ImVec2(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
            texture2D->Release();
        }
        SafeRelease(resource);

        texture = view;
        return true;
    }

    void ReleaseTexture(ImTextureID texture)
    {
        if (texture)
            static_cast<ID3D11ShaderResourceView*>(texture)->Release();
    }

    bool ReleaseForUnload(std::chrono::milliseconds timeout)
    {
        unloadRequested = true;
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (!releasedForUnload && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return releasedForUnload;
    }
}  // namespace IWXMVM::D3D11
