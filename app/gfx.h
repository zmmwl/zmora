#pragma once

#include <cstdint>
#include <string>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <wincodec.h>

namespace zmora {

using Microsoft::WRL::ComPtr;

// The drawing devices: what Direct2D and DirectWrite need, and the swap chain that
// brings a finished frame to a window.
class Graphics {
 public:
  ~Graphics();
  // `window` is null when nothing is shown, as in a test run that draws to bitmaps.
  bool init(HWND window);
  // Fits the swap chain to a window of `width` x `height` pixels.
  void resize(UINT width, UINT height);
  void set_dpi(float dpi) { dpi_ = dpi; }

  // Makes the window's back buffer the drawing target. Null when the device is gone.
  ID2D1DeviceContext* begin_window();
  // Ends the frame and shows it. False when the device was lost on the way: everything
  // drawn with it is stale until reset() was called.
  bool end_window();
  // Makes the devices again after they were lost. What depended on the old ones is void.
  bool reset();
  // Makes a bitmap of `width` x `height` DIPs the drawing target and returns it; it
  // holds the picture once end() was called.
  IWICBitmap* begin_bitmap(float width, float height);
  HRESULT end();

  ID2D1Factory1* factory() const { return factory_.Get(); }
  IDWriteFactory* write() const { return write_.Get(); }
  ID2D1DeviceContext* context() const { return context_.Get(); }
  float dpi() const { return dpi_; }
  // Why the last bitmap could not be made, or be carried over.
  HRESULT error() const { return error_; }
  // Pixels per DIP.
  float scale() const { return dpi_ / 96.0f; }

 private:
  bool make_devices();
  bool make_target();

  HWND window_ = nullptr;
  float dpi_ = 96.0f;
  HRESULT error_ = S_OK;
  ComPtr<ID2D1Factory1> factory_;
  ComPtr<IDWriteFactory> write_;
  ComPtr<ID3D11Device> device_;
  ComPtr<IDXGISwapChain1> swap_chain_;
  ComPtr<ID2D1DeviceContext> context_;
  ComPtr<ID2D1Bitmap1> target_;
  ComPtr<ID2D1Bitmap1> bitmap_target_;  // what is drawn on for a bitmap
  IWICBitmap* pending_ = nullptr;        // the bitmap begin_bitmap gave out, until end()
};

}  // namespace zmora
