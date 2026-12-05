// Standalone D3D11 integration check. Link with the production renderer, loader and tinyobjloader.
// On Windows the default is the software WARP device. --hardware selects the ordinary graphics adapter.
#include "Components/ExternalPropRenderer.hpp"
#include "Components/ExternalMesh.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>
#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;
namespace Renderer = IWXMVM::Components::ExternalPropRenderer;
namespace Mesh = IWXMVM::Components::ExternalMesh;

namespace
{
    constexpr UINT Side = 64;
    void Require(bool result, const char* message)
    {
        if (!result) throw std::runtime_error(message);
    }
    void Check(HRESULT result, const char* operation)
    {
        if (FAILED(result)) throw std::runtime_error(std::string(operation) + " HRESULT " + std::to_string(result));
    }
    template<class T> T Read(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11View* view, UINT x, UINT y)
    {
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> src;
        Check(resource.As(&src), "Read texture");
        D3D11_TEXTURE2D_DESC d{};
        src->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.BindFlags = d.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        Check(device->CreateTexture2D(&d, nullptr, &staging), "Create readback");
        context->CopyResource(staging.Get(), src.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map readback");
        T value;
        std::memcpy(&value, static_cast<const char*>(mapped.pData) + y * mapped.RowPitch + x * sizeof(T), sizeof(T));
        context->Unmap(staging.Get(), 0);
        return value;
    }
    std::shared_ptr<Mesh::Mesh> Panel(float opacity)
    {
        auto mesh = std::make_shared<Mesh::Mesh>();
        mesh->materials.push_back({"panel", {1, 0, 0}, opacity, {}});
        const Mesh::Vertex a{{0, 4, 4}, {0, 0, 1}, {0, 0}}, b{{0, -4, 4}, {0, 0, 1}, {1, 0}},
                           c{{0, -4, -4}, {0, 0, 1}, {1, 1}}, d{{0, 4, -4}, {0, 0, 1}, {0, 1}};
        mesh->surfaces.push_back({0, {a, b, c, a, c, d}});
        return mesh;
    }
    void Run(ID3D11Device* device, ID3D11DeviceContext* context, bool reversed)
    {
        Renderer::ResetScene();
        Renderer::NewFrame();
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = Side;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> color;
        ComPtr<ID3D11RenderTargetView> target;
        Check(device->CreateTexture2D(&d, nullptr, &color), "Create color");
        Check(device->CreateRenderTargetView(color.Get(), nullptr, &target), "Create color view");
        const float blue[]{0, 0, 1, 1};
        context->ClearRenderTargetView(target.Get(), blue);

        // The left half of the picture has a wall at distance 2. The right half is sky.
        const float wall = 0.5f, sky = reversed ? 0.0f : 1.0f;
        std::array<float, Side * Side> z{};
        for (UINT y = 0; y < Side; ++y)
            for (UINT x = 0; x < Side; ++x)
                z[y * Side + x] = x < Side / 2 ? wall : sky;
        d.Format = DXGI_FORMAT_R32_FLOAT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA init{z.data(), Side * sizeof(float), 0};
        ComPtr<ID3D11Texture2D> world;
        ComPtr<ID3D11ShaderResourceView> worldView;
        Check(device->CreateTexture2D(&d, &init, &world), "Create world depth");
        Check(device->CreateShaderResourceView(world.Get(), nullptr, &worldView), "Create world depth view");

        const auto path = std::filesystem::path(L"test-panel.obj");
        Renderer::SetAsset(path, Panel(1));
        Renderer::Publish({{path, {8, 0, 0}, glm::mat3(1), 1}});
        const Renderer::View camera{{0, 0, 0}, glm::mat3(1), 1, 1, 1, reversed};
        const D3D11_VIEWPORT oldViewport{3, 4, 24, 21, 0, 1};
        context->RSSetViewports(1, &oldViewport);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        auto* combined = Renderer::Draw(device, context, target.Get(), worldView.Get(), camera);
        if (!combined) throw std::runtime_error("Missing combined depth: " + Renderer::Status(path));
        using Pixel = std::array<unsigned char, 4>;
        const auto hidden = Read<Pixel>(device, context, target.Get(), 24, 32);
        const auto shown = Read<Pixel>(device, context, target.Get(), 40, 32);
        Require(hidden[2] > 250 && hidden[0] < 2, "Wall did not occlude the prop");
        Require(shown[0] > 180 && shown[2] < 2, "Visible prop missing on color pass");
        Require(std::abs(Read<float>(device, context, combined, 40, 32) - (reversed ? 0.125f : 0.875f)) < 1e-5f,
                "Prop depth mismatch");
        Require(std::abs(Read<float>(device, context, combined, 24, 32) - wall) < 1e-5f, "Wall depth mismatch");
        Require(Read<float>(device, context, worldView.Get(), 40, 32) == sky, "Modified host depth");
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        context->IAGetPrimitiveTopology(&topology);
        D3D11_VIEWPORT vp{};
        UINT count = 1;
        context->RSGetViewports(&count, &vp);
        Require(topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST && vp.Width == oldViewport.Width &&
                vp.TopLeftX == oldViewport.TopLeftX, "Host draw state changed");

        Renderer::SetAsset(path, Panel(0));
        context->ClearRenderTargetView(target.Get(), blue);
        Renderer::NewFrame();
        combined = Renderer::Draw(device, context, target.Get(), worldView.Get(), camera);
        Require(combined && Read<float>(device, context, combined, 40, 32) == sky, "Alpha cutout wrote depth");
        Require(Read<Pixel>(device, context, target.Get(), 40, 32)[2] > 250, "Alpha cutout wrote color");
        Renderer::Publish({});
        Require(!Renderer::HasInstances(), "Removed instance still visible");
    }
}
int main(int argc, char** argv)
{
    try
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        const auto driver = argc > 1 && std::string_view(argv[1]) == "--hardware" ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
        UINT flags = argc > 2 && std::string_view(argv[2]) == "--singlethreaded" ? D3D11_CREATE_DEVICE_SINGLETHREADED : 0;
        Check(D3D11CreateDevice(nullptr, driver, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context),
              "Create D3D11 test device");
        Run(device.Get(), context.Get(), false);
        Run(device.Get(), context.Get(), true);
        Renderer::ResetScene();
        Renderer::NewFrame();
        Renderer::ReleaseDevice();
        std::cout << "Passed D3D11 color, occlusion, combined depth, cutout, relink and host state checks.\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
