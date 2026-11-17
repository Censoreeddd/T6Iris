#pragma once

// The editor over a game that renders with Direct3D 11 (T6). Core's D3D9 module hooks the device's EndScene; a D3D11
// game has none, so this hooks the swap chain's Present and ResizeBuffers, found through a swap chain of its own made
// for a moment (whose functions in dxgi.dll the game's swap chain shares). The game's device, context and window come
// from its swap chain the first time it presents.
//
// What this covers so far: the editor's UI, the game view (the game's frame copied into a texture the editor shows) and
// images. Not yet: the 3D drawing of campaths and gizmos (GFX), capture, the depth buffer, ReShade.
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

    // As D3D9::ReleaseForUnload: the render thread lets go of the UI at its next Present, after which the hooks only
    // pass through
    bool ReleaseForUnload(std::chrono::milliseconds timeout);
}  // namespace IWXMVM::D3D11
