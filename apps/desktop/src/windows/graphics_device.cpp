#include "windows/graphics_device.h"
#include <utility>

namespace red {
const GraphicsDevice* SharedGraphicsDevice() {
  static GraphicsDevice shared;
  if (shared.d3d && shared.d3d->GetDeviceRemovedReason() == S_OK) return &shared;
  GraphicsDevice device;
  const auto create = [&device](D3D_DRIVER_TYPE driver) {
    return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
        D3D11_SDK_VERSION, &device.d3d, nullptr, nullptr);
  };
  if ((FAILED(create(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(create(D3D_DRIVER_TYPE_WARP))) ||
      FAILED(device.d3d.As(&device.dxgi)) ||
      FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, &device.d2d_factory)) ||
      FAILED(device.d2d_factory->CreateDevice(device.dxgi.Get(), &device.d2d))) {
    shared = {};
    return nullptr;
  }
  shared = std::move(device);
  return &shared;
}
}  // namespace red
