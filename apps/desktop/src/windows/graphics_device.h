#pragma once
#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace red {
// One Direct3D 11 / Direct2D device for Sol's own native drawing (page corners, link peek, menus,
// command bar). Each D3D11 device costs the browser process about 13.5 MB of private memory
// (docs/memory.md, 2026-12-05); every window used to create three. UI thread only: the D2D
// factory is single-threaded. Callers keep their own DirectComposition device and D2D context,
// so a commit in one surface never presents another surface's half-made changes.
struct GraphicsDevice {
  Microsoft::WRL::ComPtr<ID3D11Device> d3d;
  Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
  Microsoft::WRL::ComPtr<ID2D1Factory1> d2d_factory;
  Microsoft::WRL::ComPtr<ID2D1Device> d2d;
};
// Created on first use; replaced if the driver removed the device (callers that start afterwards
// get the new one). nullptr when neither a hardware nor a WARP device could be made.
const GraphicsDevice* SharedGraphicsDevice();
}  // namespace red
