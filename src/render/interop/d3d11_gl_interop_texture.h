#pragma once

// D3D11 -> OpenGL interop texture for Windows. Receives a D3D11FrameHandle
// from the FFmpeg d3d11va decoder, runs a VideoProcessorBlt to convert
// the NV12 source into an RGBA copy texture (BT.709 colorspace), and
// exposes that copy through WGL_NV_DX_interop2 as a GL texture.
//
// COM resources are owned through Microsoft::WRL::ComPtr; release order
// follows declaration order at destruction. WGL handles (dx_device_,
// dx_object_) are not COM and stay as raw `void*`; resize paths release them
// explicitly, while shutdown leaves process teardown to reclaim the final
// registration to avoid a known NVIDIA driver exit crash.
//
// Windows-only target; the file is added to gargoyle_render's source
// list under `if (WIN32)` in src/CMakeLists.txt.

#include "render/interop/video_texture.h"
#include "base/clock.h"
#include "video/video_types.h"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

namespace gargoyle::render {

class D3D11GlInteropTexture {
 public:
  bool initialize();
  bool update(video::DecodedFrame& frame);
  bool lock();
  void unlock();
  [[nodiscard]] std::uint32_t texture_id() const noexcept { return gl_texture_; }
  [[nodiscard]] std::uint32_t texture_target() const noexcept;
  [[nodiscard]] bool flip_y() const noexcept { return true; }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }
  [[nodiscard]] base::TimePoint last_blt_queued() const noexcept { return last_blt_queued_; }
  [[nodiscard]] double last_copy_gpu_ms() const noexcept { return last_copy_gpu_ms_; }
  [[nodiscard]] double last_blt_gpu_ms() const noexcept { return last_blt_gpu_ms_; }
  void shutdown();

  struct D3DGpuTimer {
    Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
    Microsoft::WRL::ComPtr<ID3D11Query> begin;
    Microsoft::WRL::ComPtr<ID3D11Query> end;
    bool pending = false;
  };

 private:
  // COM-owned resources. ComPtr release order = reverse declaration order
  // at destruction; the explicit shutdown() resets them in the right
  // sequence.
  Microsoft::WRL::ComPtr<ID3D11Device> render_device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> render_context_;
  Microsoft::WRL::ComPtr<ID3D11VideoDevice> render_video_device_;
  Microsoft::WRL::ComPtr<ID3D11VideoContext> render_video_context_;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> render_video_processor_enumerator_;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessor> render_video_processor_;
  Microsoft::WRL::ComPtr<ID3D11Device> decoder_device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> decoder_context_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> shared_nv12_;
  Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed_mutex_a_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> opened_nv12_;
  Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed_mutex_b_;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> input_view_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> copy_texture_;

  // WGL DX-interop handles. Not COM; released via wglDXCloseDeviceNV /
  // wglDXUnregisterObjectNV in shutdown().
  void* dx_device_ = nullptr;
  void* dx_object_ = nullptr;

  std::uint32_t gl_texture_ = 0;
  int width_ = 0;
  int height_ = 0;
  base::TimePoint last_blt_queued_{};
  std::array<D3DGpuTimer, 4> copy_timers_{};
  std::array<D3DGpuTimer, 4> blt_timers_{};
  std::uint32_t copy_timer_index_ = 0;
  std::uint32_t blt_timer_index_ = 0;
  double last_copy_gpu_ms_ = 0.0;
  double last_blt_gpu_ms_ = 0.0;
  std::uint64_t update_count_ = 0;
};

static_assert(VideoTexture<D3D11GlInteropTexture>);

}  // namespace gargoyle::render
