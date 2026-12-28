#include <algorithm>
#include <cstring>

#include "gfx.h"

namespace zmora {

namespace {

ComPtr<IWICImagingFactory> wic_factory() {
  ComPtr<IWICImagingFactory> factory;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
  return factory;
}

}  // namespace

Graphics::~Graphics() {
  if (context_) context_->SetTarget(nullptr);
}

bool Graphics::init(HWND window) {
  window_ = window;
  D2D1_FACTORY_OPTIONS options = {};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, &factory_))) return false;
  return SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &write_)) && make_devices();
}

// Everything that belongs to one graphics device. It is made again when the device is
// lost, which happens when a display changes or a driver resets.
bool Graphics::make_devices() {
  target_.Reset();
  context_.Reset();
  swap_chain_.Reset();
  device_.Reset();

  // Software drawing is slow, but it works wherever there is no GPU to use, and it is
  // the only way a bitmap can be drawn and then read back, as a test does.
  const D3D_DRIVER_TYPE wanted = window_ ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
  HRESULT hr = D3D11CreateDevice(nullptr, wanted, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                 device_.GetAddressOf(), nullptr, nullptr);
  if (FAILED(hr)) {
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, device_.GetAddressOf(), nullptr, nullptr);
  }
  if (FAILED(hr)) return false;

  ComPtr<IDXGIDevice> dxgi_device;
  ComPtr<ID2D1Device> d2d_device;
  if (FAILED(device_.As(&dxgi_device)) || FAILED(factory_->CreateDevice(dxgi_device.Get(), d2d_device.GetAddressOf())) ||
      FAILED(d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context_.GetAddressOf()))) {
    return false;
  }
  context_->SetDpi(dpi_, dpi_);

  if (window_) {
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgi_factory;
    if (FAILED(dxgi_device->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgi_factory)))) return false;
    RECT client = {};
    GetClientRect(window_, &client);
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = static_cast<UINT>(client.right);
    desc.Height = static_cast<UINT>(client.bottom);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(dxgi_factory->CreateSwapChainForHwnd(device_.Get(), window_, &desc, nullptr, nullptr,
                                                    swap_chain_.GetAddressOf()))) {
      return false;
    }
    if (!make_target()) return false;
  }
  return true;
}

bool Graphics::make_target() {
  ComPtr<IDXGISurface> surface;
  if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;
  const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
  return SUCCEEDED(context_->CreateBitmapFromDxgiSurface(surface.Get(), &properties, target_.GetAddressOf()));
}

void Graphics::resize(UINT width, UINT height) {
  if (!swap_chain_ || width == 0 || height == 0) return;
  context_->SetTarget(nullptr);
  target_.Reset();
  // A failed resize leaves no target, which tells begin_window that the device is gone.
  if (SUCCEEDED(swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) make_target();
}

ID2D1DeviceContext* Graphics::begin_window() {
  if (!target_ && !make_devices()) return nullptr;
  context_->SetTarget(target_.Get());
  context_->BeginDraw();
  return context_.Get();
}

bool Graphics::end_window() {
  HRESULT hr = context_->EndDraw();
  if (SUCCEEDED(hr)) hr = swap_chain_->Present(1, 0);
  if (FAILED(hr)) {
    // Whatever was drawn with the old device cannot be shown or kept.
    target_.Reset();
    context_->SetTarget(nullptr);
    return false;
  }
  return true;
}

bool Graphics::reset() { return make_devices(); }

// Direct2D draws on a bitmap of its own; end() carries what it holds over to the one
// that is given back, which is a file waiting to be written.
IWICBitmap* Graphics::begin_bitmap(float width, float height) {
  const ComPtr<IWICImagingFactory> wic = wic_factory();
  error_ = S_OK;
  if (!wic || !context_) {
    error_ = E_FAIL;
    return nullptr;
  }
  const float scale = dpi_ / 96.0f;
  const D2D1_SIZE_U size = {static_cast<UINT32>(width * scale), static_cast<UINT32>(height * scale)};
  ComPtr<IWICBitmap> bitmap;
  if (FAILED(wic->CreateBitmap(size.width, size.height, GUID_WICPixelFormat32bppBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()))) {
    error_ = E_NOT_SUFFICIENT_BUFFER;
    return nullptr;
  }
  const D2D1_BITMAP_PROPERTIES1 properties =
      D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  const HRESULT made = context_->CreateBitmap(size, nullptr, 0, &properties, bitmap_target_.GetAddressOf());
  if (FAILED(made)) {
    error_ = made;
    return nullptr;
  }
  context_->SetTarget(bitmap_target_.Get());
  context_->BeginDraw();
  pending_ = bitmap.Detach();  // the caller owns it from here
  return pending_;
}

HRESULT Graphics::end() {
  HRESULT hr = context_->EndDraw();
  if (FAILED(hr) || !pending_) return hr;

  // A bitmap that was drawn on is not to be read from: what it holds is taken through
  // one that is only that.
  const D2D1_SIZE_U size = bitmap_target_->GetPixelSize();
  const D2D1_BITMAP_PROPERTIES1 readable_properties = D2D1::BitmapProperties1(
      D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ComPtr<ID2D1Bitmap1> readable;
  D2D1_MAPPED_RECT drawn = {};
  ComPtr<IWICBitmapLock> lock;
  BYTE* bytes = nullptr;
  UINT buffer = 0;
  UINT stride = 0;
  hr = context_->CreateBitmap(size, nullptr, 0, &readable_properties, readable.GetAddressOf());
  if (SUCCEEDED(hr)) hr = readable->CopyFromBitmap(nullptr, bitmap_target_.Get(), nullptr);
  if (SUCCEEDED(hr)) hr = readable->Map(D2D1_MAP_OPTIONS_READ, &drawn);
  if (SUCCEEDED(hr)) hr = pending_->Lock(nullptr, WICBitmapLockWrite, lock.GetAddressOf());
  if (SUCCEEDED(hr)) hr = lock->GetStride(&stride);
  if (SUCCEEDED(hr)) hr = lock->GetDataPointer(&buffer, &bytes);
  if (SUCCEEDED(hr)) {
    for (UINT y = 0; y < size.height; ++y) memcpy(bytes + y * stride, drawn.bits + y * drawn.pitch, size.width * 4);
  }
  lock.Reset();
  if (drawn.bits) readable->Unmap();
  bitmap_target_.Reset();
  pending_ = nullptr;
  error_ = hr;
  context_->SetTarget(nullptr);
  return hr;
}

}  // namespace zmora
