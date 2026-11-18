#include "StdInclude.hpp"
#include "D3D11.hpp"

#include "MinHook.h"
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")

#include "Mod.hpp"
#include "ReShade.hpp"
#include "Components/CaptureManager.hpp"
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
        // the game view's picture, scaled with a Catmull-Rom filter (sharper than ImGui's bilinear one, as the
        // picture is shown smaller than the game draws it); none if it couldn't be made, and ImGui's is used
        ID3D11PixelShader* gameViewShader = nullptr;
        bool gameViewShaderTried = false;
        // what a capture reads the frame back through
        ID3D11Texture2D* readStaging = nullptr;
        ID3D11Texture2D* readResolved = nullptr;
        D3D11_TEXTURE2D_DESC readDesc{};
        // the swap chain of the frame being drawn, null outside one
        IDXGISwapChain* frameSwapChain = nullptr;

        std::atomic<bool> unloadRequested = false;
        std::atomic<bool> releasedForUnload = false;
        // ReShade, when it's in the game (its DLL exports ReShadeRegisterAddon); looked for at the first frame
        bool reshadeChecked = false;
        std::atomic<bool> reshadePresent = false;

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
            SafeRelease(gameViewShader);
            gameViewShaderTried = false;
            SafeRelease(readStaging);
            SafeRelease(readResolved);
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
            LOG_INFO("Found the game's D3D11 swap chain: {}x{}, format {}, {} sample(s), window class '{}', {}, "
                     "refresh {}/{}, swap effect {}, {} buffer(s)",
                     desc.BufferDesc.Width, desc.BufferDesc.Height, static_cast<int>(desc.BufferDesc.Format),
                     desc.SampleDesc.Count, className, desc.Windowed ? "windowed" : "fullscreen",
                     desc.BufferDesc.RefreshRate.Numerator, desc.BufferDesc.RefreshRate.Denominator,
                     static_cast<int>(desc.SwapEffect), desc.BufferCount);
            return true;
        }

        bool ReleaseIfUnloading()
        {
            if (!unloadRequested)
                return false;
            if (!releasedForUnload)
            {
                // (ReShade lets go of the mod's events)
                if (reshadePresent)
                    ReShade::ShutdownForPresent();
                if (UI::UIManager::Get().IsInitialized())
                    UI::UIManager::Get().ShutdownImGui();
                ReleaseDevice();
                gameSwapChain = nullptr;
                releasedForUnload = true;
            }
            return true;
        }

        // when ReShade last presented a frame through its events (OnReShadeStage), which then do the frame's work
        // instead of Present_Hook; and whether this frame was captured already
        std::atomic<std::uint64_t> reshadeFrameAt = 0;
        bool capturedThisFrame = false;
        // when ReShade was found, and how long its events are waited for before Present_Hook does the work instead
        std::uint64_t reshadeFoundAt = 0;
        constexpr std::uint64_t RESHADE_EVENTS_WAIT_MS = 10000;
        bool reshadeEventsMissed = false;

        bool FindReShade()
        {
            HMODULE modules[1024];
            DWORD needed = 0;
            if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
                return false;
            const auto count = std::min<std::size_t>(needed / sizeof(HMODULE), std::size(modules));
            for (std::size_t i = 0; i < count; ++i)
            {
                if (GetProcAddress(modules[i], "ReShadeRegisterAddon"))
                {
                    char path[MAX_PATH]{};
                    GetModuleFileNameA(modules[i], path, MAX_PATH);
                    LOG_INFO("Found ReShade: {}", path);
                    return true;
                }
            }
            return false;
        }

        void OnReShadeStage(ReShade::PresentStage stage, void* swapChain);

        void CheckForReShade()
        {
            if (std::exchange(reshadeChecked, true))
                return;
            if (!FindReShade())
                return;
            reshadePresent = true;
            reshadeFoundAt = GetTickCount64();
            // (only its present: the game's frame has its effects, the editor is drawn after them; its own settings
            // stay in its menu, with no section or keys in the editor)
            if (!ReShade::InitializeForPresent(&OnReShadeStage))
                reshadePresent = false;
        }

        // The frame's work, in turn: the UI made the first time, the game told of the frame, the frame captured (before
        // the UI is drawn over it, as D3D9's EndScene does: the frame prepared last time is the one in the back buffer
        // now), and the UI drawn
        void BeginFrame(IDXGISwapChain* swapChain)
        {
            frameSwapChain = swapChain;
            if (!UI::UIManager::Get().IsInitialized())
                UI::UIManager::Get().Initialize(nullptr, gameWindow.load());
            capturedThisFrame = false;
        }

        void CaptureThisFrame()
        {
            if (std::exchange(capturedThisFrame, true))
                return;
            auto& capture = Components::CaptureManager::Get();
            if (capture.IsCapturing())
            {
                if (capture.IsFramePrepared())
                    capture.CaptureFrame();
                capture.PrepareFrame();
            }
        }

        void DrawUI(IDXGISwapChain* swapChain)
        {
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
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

        // With ReShade the frame's work goes in its present: the frame taken before its effects; captured after them
        // (or after its overlay when they didn't draw: off or loading), so a recording has them; the UI after its
        // overlay, over everything and without them
        void OnReShadeStage(ReShade::PresentStage stage, void* swapChain)
        {
            if (unloadRequested)
                return;
            try
            {
                switch (stage)
                {
                    case ReShade::PresentStage::BeforeEffects:
                    {
                        const auto chain = static_cast<IDXGISwapChain*>(swapChain);
                        if (!chain || !Adopt(chain))
                        {
                            frameSwapChain = nullptr;
                            return;
                        }
                        reshadeFrameAt = GetTickCount64();
                        BeginFrame(chain);
                        break;
                    }
                    case ReShade::PresentStage::AfterEffects:
                        if (frameSwapChain)
                            CaptureThisFrame();
                        break;
                    case ReShade::PresentStage::AfterOverlay:
                        if (!frameSwapChain)
                            return;
                        CaptureThisFrame();
                        DrawUI(frameSwapChain);
                        frameSwapChain = nullptr;
                        break;
                }
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("Drawing the UI over the D3D11 frame in ReShade's present failed: {}", e.what());
                frameSwapChain = nullptr;
            }
        }

        HRESULT __stdcall Present_Hook(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
        {
            if (ReleaseIfUnloading() || (flags & DXGI_PRESENT_TEST))
                return Present(swapChain, syncInterval, flags);
            // With ReShade its present does the frame's work (OnReShadeStage), always: the swap chain this sees is
            // ReShade's, with ReShade's device, and taking turns with the game's own in ReShade's events made the UI
            // start again on the other device each time (and the game froze). Only when its events never come does
            // this do it.
            CheckForReShade();
            if (reshadePresent)
            {
                if (reshadeFrameAt.load() || GetTickCount64() - reshadeFoundAt < RESHADE_EVENTS_WAIT_MS)
                    return Present(swapChain, syncInterval, flags);
                if (!std::exchange(reshadeEventsMissed, true))
                    LOG_WARN("ReShade's present events didn't come: the UI is drawn in Present, under its effects");
            }
            if (!Adopt(swapChain))
                return Present(swapChain, syncInterval, flags);

            try
            {
                BeginFrame(swapChain);
                CaptureThisFrame();
                DrawUI(swapChain);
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
            // (whichever it's called on: with ReShade the game's is ReShade's, and this may be either)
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

        // Catmull-Rom in five bilinear taps (the corners' weights are left out), as ImGui's vertex shader passes it
        // the position, colour and uv; opaque
        constexpr char GAME_VIEW_SHADER[] = R"(
Texture2D picture : register(t0);
SamplerState linearSampler : register(s0);
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
float4 main(PS_INPUT input) : SV_Target
{
    float width, height;
    picture.GetDimensions(width, height);
    float2 size = float2(width, height);
    float2 position = input.uv * size;
    float2 texel1 = floor(position - 0.5f) + 0.5f;
    float2 f = position - texel1;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2;
    float2 uv0 = (texel1 - 1.0f) / size;
    float2 uv3 = (texel1 + 2.0f) / size;
    float2 uv12 = (texel1 + w2 / w12) / size;
    float3 color = picture.SampleLevel(linearSampler, float2(uv0.x, uv12.y), 0).rgb * (w0.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv12.x, uv0.y), 0).rgb * (w12.x * w0.y)
                 + picture.SampleLevel(linearSampler, uv12, 0).rgb * (w12.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv3.x, uv12.y), 0).rgb * (w3.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv12.x, uv3.y), 0).rgb * (w12.x * w3.y);
    float weight = w0.x * w12.y + w12.x * w0.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return float4(saturate(color / weight), 1.0f) * float4(input.col.rgb, 1.0f);
}
)";

        void SetGameViewDrawing(const ImDrawList* drawList, const ImDrawCmd* command)
        {
            SetOpaqueBlending(drawList, command);
            if (!gameViewShaderTried)
            {
                gameViewShaderTried = true;
                ID3DBlob* code = nullptr;
                ID3DBlob* errors = nullptr;
                if (SUCCEEDED(D3DCompile(GAME_VIEW_SHADER, sizeof(GAME_VIEW_SHADER) - 1, "GameView", nullptr, nullptr,
                                         "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
                {
                    if (FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                         &gameViewShader)))
                        LOG_ERROR("Couldn't make the game view's pixel shader; it's drawn bilinear");
                }
                else
                {
                    LOG_ERROR("Couldn't compile the game view's pixel shader ({}); it's drawn bilinear",
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                }
                SafeRelease(code);
                SafeRelease(errors);
            }
            if (gameViewShader)
                context->PSSetShader(gameViewShader, nullptr, 0);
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
        drawList->AddCallback(SetGameViewDrawing, nullptr);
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

    bool ReadFrame(const std::function<void(const std::uint8_t* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                            std::uint32_t height)>& use)
    {
        if (!frameSwapChain || !device || !context)
            return false;

        ID3D11Texture2D* backBuffer = nullptr;
        if (FAILED(frameSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        backBuffer->GetDesc(&desc);

        const auto format = ViewFormat(desc.Format);
        if (format != DXGI_FORMAT_R8G8B8A8_UNORM && format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
            format != DXGI_FORMAT_B8G8R8A8_UNORM && format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
            format != DXGI_FORMAT_B8G8R8X8_UNORM)
        {
            LOG_ERROR("Can't capture a back buffer of format {}", static_cast<int>(desc.Format));
            backBuffer->Release();
            return false;
        }

        if (!readStaging || readDesc.Width != desc.Width || readDesc.Height != desc.Height ||
            readDesc.Format != desc.Format || readDesc.SampleDesc.Count != desc.SampleDesc.Count)
        {
            ReleaseFrameReading();
            D3D11_TEXTURE2D_DESC staging{};
            staging.Width = desc.Width;
            staging.Height = desc.Height;
            staging.MipLevels = 1;
            staging.ArraySize = 1;
            staging.Format = desc.Format;
            staging.SampleDesc.Count = 1;
            staging.Usage = D3D11_USAGE_STAGING;
            staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&staging, nullptr, &readStaging)))
            {
                LOG_ERROR("Couldn't make the capture's staging texture ({}x{})", desc.Width, desc.Height);
                backBuffer->Release();
                return false;
            }
            if (desc.SampleDesc.Count > 1)
            {
                D3D11_TEXTURE2D_DESC resolved = staging;
                resolved.Usage = D3D11_USAGE_DEFAULT;
                resolved.CPUAccessFlags = 0;
                if (FAILED(device->CreateTexture2D(&resolved, nullptr, &readResolved)))
                {
                    LOG_ERROR("Couldn't make the capture's resolve texture");
                    ReleaseFrameReading();
                    backBuffer->Release();
                    return false;
                }
            }
            readDesc = desc;
        }

        if (readResolved)
        {
            context->ResolveSubresource(readResolved, 0, backBuffer, 0, format);
            context->CopyResource(readStaging, readResolved);
        }
        else
        {
            context->CopyResource(readStaging, backBuffer);
        }
        backBuffer->Release();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(readStaging, 0, D3D11_MAP_READ, 0, &mapped)))
        {
            LOG_ERROR("Couldn't read the frame back");
            return false;
        }
        use(static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width, desc.Height);
        context->Unmap(readStaging, 0);
        return true;
    }

    void ReleaseFrameReading()
    {
        SafeRelease(readStaging);
        SafeRelease(readResolved);
        readDesc = {};
    }

    std::string_view GetFramePixelFormat()
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        const auto swapChain = frameSwapChain ? frameSwapChain : gameSwapChain;
        if (!swapChain || FAILED(swapChain->GetDesc(&desc)))
            return "bgra";
        const auto format = ViewFormat(desc.BufferDesc.Format);
        return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? "rgba" : "bgra";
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
