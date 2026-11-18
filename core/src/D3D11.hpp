#pragma once

// The editor over a game that renders with Direct3D 11 (T6). Core's D3D9 module hooks the device's EndScene; a D3D11
// game has none, so this hooks the swap chain's Present and ResizeBuffers, found through a swap chain of its own made
// for a moment (whose functions in dxgi.dll the game's swap chain shares). The game's device, context and window come
// from its swap chain the first time it presents.
//
// What this covers so far: the editor's UI, the game view (the game's frame copied into a texture the editor shows),
// images, capture's reading of the frame, and ReShade (its effects in captures, the UI over them). Not yet: the 3D
// drawing of gizmos (GFX), the depth buffer.
namespace IWXMVM::D3D11
{
    // Hooks Present and ResizeBuffers. Any thread, before or after the game made its swap chain.
    void Initialize();

    // The game's window and device, null before its first frame
    HWND FindWindowHandle();
    ID3D11Device* GetDevice();
    ID3D11DeviceContext* GetContext();
    // the size of the back buffer of the frame being drawn; none outside a frame
    std::optional<ImVec2> GetBackBufferSize();

    // A copy of the game's frame for the game view, sized from the back buffer (ImGui scales it when it draws)
    struct GameViewTexture
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        UINT width = 0;
        UINT height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };
    // Render thread, inside the frame: copies the back buffer into the texture, made again when the back buffer's
    // size or format changed (multisampled back buffers are resolved)
    bool CaptureBackBuffer(GameViewTexture& target);
    void Release(GameViewTexture& target);

    // ImGui::Image without blending: the game's frame has whatever alpha it was drawn with, which the image would
    // otherwise be see-through by
    void DrawOpaqueImage(ImTextureID texture, ImVec2 size);

    // An image file (PNG and the like) in memory as a texture ImGui can draw; render thread
    bool CreateTextureFromMemory(const std::uint8_t* data, std::uint32_t size, ImTextureID& texture,
                                 ImVec2& dimensions);
    void ReleaseTexture(ImTextureID texture);

    // For a capture, render thread, inside the frame: the back buffer read back to memory (resolved when multisampled,
    // through a staging texture kept until ReleaseFrameReading), handed to use as rows of 4 bytes a pixel, rowPitch
    // apart. False when it couldn't be read, or isn't 8 bits a channel.
    bool ReadFrame(const std::function<void(const std::uint8_t* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                            std::uint32_t height)>& use);
    void ReleaseFrameReading();
    // the channels' order in what ReadFrame hands over, as ffmpeg names it ("rgba" or "bgra"); the frame's back buffer's
    std::string_view GetFramePixelFormat();

    // Whether ReShade is in the game (found at the first frame); then the editor's work is done in ReShade's present
    bool IsReshadePresent();

    // As D3D9::ReleaseForUnload: the render thread lets go of the UI at its next Present, after which the hooks only
    // pass through
    bool ReleaseForUnload(std::chrono::milliseconds timeout);
}  // namespace IWXMVM::D3D11
