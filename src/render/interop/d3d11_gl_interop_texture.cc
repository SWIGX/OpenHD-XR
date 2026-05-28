#include "render/interop/d3d11_gl_interop_texture.h"

#include "base/diag.h"
#include "base/log.h"

#include <glad/gl.h>
#include <glad/wgl.h>

#include <cstdint>
#include <iterator>

namespace gargoyle::render {

namespace {

#ifndef WGL_ACCESS_READ_ONLY_NV
#define WGL_ACCESS_READ_ONLY_NV 0x0000
#endif

using Handle = void*;
using PfnWglDxOpenDeviceNv = Handle(WINAPI*)(void*);
using PfnWglDxCloseDeviceNv = BOOL(WINAPI*)(Handle);
using PfnWglDxRegisterObjectNv = Handle(WINAPI*)(Handle, void*, GLuint, GLenum, GLenum);
using PfnWglDxUnregisterObjectNv = BOOL(WINAPI*)(Handle, Handle);
using PfnWglDxLockObjectsNv = BOOL(WINAPI*)(Handle, GLint, Handle*);
using PfnWglDxUnlockObjectsNv = BOOL(WINAPI*)(Handle, GLint, Handle*);

PfnWglDxOpenDeviceNv wgl_dx_open_device = nullptr;
PfnWglDxCloseDeviceNv wgl_dx_close_device = nullptr;
PfnWglDxRegisterObjectNv wgl_dx_register_object = nullptr;
PfnWglDxUnregisterObjectNv wgl_dx_unregister_object = nullptr;
PfnWglDxLockObjectsNv wgl_dx_lock_objects = nullptr;
PfnWglDxUnlockObjectsNv wgl_dx_unlock_objects = nullptr;

template <class T>
bool load_wgl_proc(char const* name, T& out) {
  out = reinterpret_cast<T>(wglGetProcAddress(name));
  if (out == nullptr) {
    GG_ERROR("wglGetProcAddress failed for {}", name);
    return false;
  }
  return true;
}

bool load_dx_interop() {
  static bool loaded = false;
  if (loaded) {
    return true;
  }
  loaded =
      load_wgl_proc("wglDXOpenDeviceNV", wgl_dx_open_device) &&
      load_wgl_proc("wglDXCloseDeviceNV", wgl_dx_close_device) &&
      load_wgl_proc("wglDXRegisterObjectNV", wgl_dx_register_object) &&
      load_wgl_proc("wglDXUnregisterObjectNV", wgl_dx_unregister_object) &&
      load_wgl_proc("wglDXLockObjectsNV", wgl_dx_lock_objects) &&
      load_wgl_proc("wglDXUnlockObjectsNV", wgl_dx_unlock_objects);
  return loaded;
}

base::DiagGate const& diag_gate() noexcept {
  static base::DiagGate const gate{"GARGOYLE_D3D11_INTEROP_DIAG"};
  return gate;
}

// BT.709 input colorspace for HD video (typical encoder default; OpenHD
// produces this). The default if we leave the colorspace unset is BT.601,
// which visibly desaturates BT.709 sources. Pixel range is YUV studio
// (16..235), output is full-range RGB.
void set_bt709_colorspace(ID3D11VideoContext* ctx,
                          ID3D11VideoProcessor* vp) noexcept {
  D3D11_VIDEO_PROCESSOR_COLOR_SPACE in_cs{};
  in_cs.YCbCr_Matrix = 1;     // 1 = BT.709
  in_cs.Nominal_Range = 1;    // 1 = 16..235 (studio swing)
  in_cs.RGB_Range = 0;        // unused for input but explicit
  ctx->VideoProcessorSetStreamColorSpace(vp, 0, &in_cs);

  D3D11_VIDEO_PROCESSOR_COLOR_SPACE out_cs{};
  out_cs.YCbCr_Matrix = 1;
  out_cs.Nominal_Range = 0;   // unused for output
  out_cs.RGB_Range = 0;       // 0 = 0..255 (full)
  ctx->VideoProcessorSetOutputColorSpace(vp, &out_cs);
}

bool ensure_timer(ID3D11Device* device, D3D11GlInteropTexture::D3DGpuTimer& timer) {
  if (timer.disjoint && timer.begin && timer.end) {
    return true;
  }
  D3D11_QUERY_DESC desc{};
  desc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
  if (FAILED(device->CreateQuery(&desc, &timer.disjoint))) {
    return false;
  }
  desc.Query = D3D11_QUERY_TIMESTAMP;
  if (FAILED(device->CreateQuery(&desc, &timer.begin)) ||
      FAILED(device->CreateQuery(&desc, &timer.end))) {
    timer = {};
    return false;
  }
  return true;
}

void poll_timer(ID3D11DeviceContext* ctx,
                D3D11GlInteropTexture::D3DGpuTimer& timer,
                double& out_ms) noexcept {
  if (!timer.pending) {
    return;
  }
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
  UINT64 begin = 0;
  UINT64 end = 0;
  if (ctx->GetData(timer.disjoint.Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
      ctx->GetData(timer.begin.Get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
      ctx->GetData(timer.end.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) {
    return;
  }
  timer.pending = false;
  if (!disjoint.Disjoint && disjoint.Frequency != 0 && end >= begin) {
    out_ms = (static_cast<double>(end - begin) * 1000.0) / static_cast<double>(disjoint.Frequency);
  }
}

bool begin_timer(ID3D11Device* device,
                 ID3D11DeviceContext* ctx,
                 D3D11GlInteropTexture::D3DGpuTimer& timer,
                 double& out_ms) noexcept {
  poll_timer(ctx, timer, out_ms);
  if (timer.pending || !ensure_timer(device, timer)) {
    return false;
  }
  ctx->Begin(timer.disjoint.Get());
  ctx->End(timer.begin.Get());
  timer.pending = true;
  return true;
}

void end_timer(ID3D11DeviceContext* ctx,
               D3D11GlInteropTexture::D3DGpuTimer& timer,
               bool active) noexcept {
  if (!active) {
    return;
  }
  ctx->End(timer.end.Get());
  ctx->End(timer.disjoint.Get());
}

}  // namespace

bool D3D11GlInteropTexture::initialize() {
  glGenTextures(1, &gl_texture_);
  glBindTexture(GL_TEXTURE_2D, gl_texture_);

  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  return true;
}

std::uint32_t D3D11GlInteropTexture::texture_target() const noexcept {
  return GL_TEXTURE_2D;
}

bool D3D11GlInteropTexture::update(video::DecodedFrame& frame) {
  ++update_count_;
  if (!load_dx_interop()) {
    return false;
  }

  auto* handle = std::get_if<video::D3D11FrameHandle>(&frame.hardware_handle);
  if (handle == nullptr || handle->texture == nullptr) {
    GG_ERROR("D3D11GlInteropTexture received non-D3D11 frame");
    return false;
  }

  auto* source = static_cast<ID3D11Texture2D*>(handle->texture);
  D3D11_TEXTURE2D_DESC source_desc{};
  source->GetDesc(&source_desc);
  if (frame.width <= 0 || frame.height <= 0 ||
      source_desc.Width < static_cast<UINT>(frame.width) ||
      source_desc.Height < static_cast<UINT>(frame.height)) {
    GG_ERROR("D3D11 source texture is smaller than visible frame: source={}x{} frame={}x{}",
             source_desc.Width,
             source_desc.Height,
             frame.width,
             frame.height);
    return false;
  }
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  source->GetDevice(&device);
  if (!device) {
    GG_ERROR("ID3D11Texture2D::GetDevice failed");
    return false;
  }

  bool const decoder_device_changed = decoder_device_.Get() != device.Get();
  bool const dimensions_changed = frame.width != width_ || frame.height != height_;
  if (decoder_device_changed) {
    decoder_device_ = device;
    decoder_device_->GetImmediateContext(&decoder_context_);
    render_device_.Reset();
    render_context_.Reset();
    render_video_device_.Reset();
    render_video_context_.Reset();
    render_video_processor_.Reset();
    render_video_processor_enumerator_.Reset();
    input_view_.Reset();
    opened_nv12_.Reset();
    keyed_mutex_a_.Reset();
    keyed_mutex_b_.Reset();
    shared_nv12_.Reset();
    copy_texture_.Reset();
    for (auto& timer : copy_timers_) {
      timer = {};
    }
    for (auto& timer : blt_timers_) {
      timer = {};
    }
    if (dx_object_ != nullptr) {
      wgl_dx_unregister_object(dx_device_, dx_object_);
      dx_object_ = nullptr;
    }
    if (dx_device_ != nullptr) {
      wgl_dx_close_device(dx_device_);
      dx_device_ = nullptr;
    }
  }

  if (!render_device_) {
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(device.As(&dxgi_device)) || FAILED(dxgi_device->GetAdapter(&adapter))) {
      GG_ERROR("failed to resolve decoder D3D11 adapter");
      return false;
    }
    D3D_FEATURE_LEVEL feature_level{};
    D3D_FEATURE_LEVEL const levels[]{
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    HRESULT create_result = D3D11CreateDevice(adapter.Get(),
                                             D3D_DRIVER_TYPE_UNKNOWN,
                                             nullptr,
                                             flags,
                                             levels,
                                             static_cast<UINT>(std::size(levels)),
                                             D3D11_SDK_VERSION,
                                             &render_device_,
                                             &feature_level,
                                             &render_context_);
#if defined(_DEBUG)
    if (create_result == DXGI_ERROR_SDK_COMPONENT_MISSING) {
      flags &= ~D3D11_CREATE_DEVICE_DEBUG;
      create_result = D3D11CreateDevice(adapter.Get(),
                                        D3D_DRIVER_TYPE_UNKNOWN,
                                        nullptr,
                                        flags,
                                        levels,
                                        static_cast<UINT>(std::size(levels)),
                                        D3D11_SDK_VERSION,
                                        &render_device_,
                                        &feature_level,
                                        &render_context_);
    }
#endif
    if (FAILED(create_result)) {
      GG_ERROR("D3D11CreateDevice for render interop failed: 0x{:08x}",
               static_cast<unsigned>(create_result));
      return false;
    }
    if (FAILED(render_device_.As(&render_video_device_)) ||
        FAILED(render_context_.As(&render_video_context_))) {
      GG_ERROR("renderer D3D11 device does not support video processing");
      return false;
    }
  }

  if (!copy_texture_ || dimensions_changed) {
    if (dx_object_ != nullptr) {
      wgl_dx_unregister_object(dx_device_, dx_object_);
      dx_object_ = nullptr;
    }
    input_view_.Reset();
    opened_nv12_.Reset();
    keyed_mutex_a_.Reset();
    keyed_mutex_b_.Reset();
    shared_nv12_.Reset();
    copy_texture_.Reset();
    render_video_processor_.Reset();
    render_video_processor_enumerator_.Reset();
    for (auto& timer : copy_timers_) {
      timer = {};
    }
    for (auto& timer : blt_timers_) {
      timer = {};
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC vp_desc{};
    vp_desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    vp_desc.InputWidth = static_cast<UINT>(frame.width);
    vp_desc.InputHeight = static_cast<UINT>(frame.height);
    vp_desc.OutputWidth = static_cast<UINT>(frame.width);
    vp_desc.OutputHeight = static_cast<UINT>(frame.height);
    vp_desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (FAILED(render_video_device_->CreateVideoProcessorEnumerator(
            &vp_desc, &render_video_processor_enumerator_))) {
      GG_ERROR("CreateVideoProcessorEnumerator failed");
      return false;
    }
    if (FAILED(render_video_device_->CreateVideoProcessor(
            render_video_processor_enumerator_.Get(), 0, &render_video_processor_))) {
      GG_ERROR("CreateVideoProcessor failed");
      return false;
    }
    set_bt709_colorspace(render_video_context_.Get(), render_video_processor_.Get());

    D3D11_TEXTURE2D_DESC nv12_desc{};
    nv12_desc.Width = static_cast<UINT>(frame.width);
    nv12_desc.Height = static_cast<UINT>(frame.height);
    nv12_desc.MipLevels = 1;
    nv12_desc.ArraySize = 1;
    nv12_desc.Format = DXGI_FORMAT_NV12;
    nv12_desc.SampleDesc.Count = 1;
    nv12_desc.Usage = D3D11_USAGE_DEFAULT;
    nv12_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER;
    nv12_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    if (FAILED(decoder_device_->CreateTexture2D(&nv12_desc, nullptr, &shared_nv12_))) {
      GG_ERROR("Failed to create shared NV12 texture");
      return false;
    }
    if (FAILED(shared_nv12_.As(&keyed_mutex_a_))) {
      GG_ERROR("shared NV12 texture does not expose IDXGIKeyedMutex on device A");
      return false;
    }
    Microsoft::WRL::ComPtr<IDXGIResource> shared_resource;
    HANDLE shared_handle = nullptr;
    if (FAILED(shared_nv12_.As(&shared_resource)) ||
        FAILED(shared_resource->GetSharedHandle(&shared_handle)) ||
        shared_handle == nullptr) {
      GG_ERROR("failed to get shared handle for NV12 texture");
      return false;
    }
    if (FAILED(render_device_->OpenSharedResource(shared_handle,
                                                  __uuidof(ID3D11Texture2D),
                                                  reinterpret_cast<void**>(opened_nv12_.GetAddressOf())))) {
      GG_ERROR("OpenSharedResource for shared NV12 failed");
      return false;
    }
    if (FAILED(opened_nv12_.As(&keyed_mutex_b_))) {
      GG_ERROR("shared NV12 texture does not expose IDXGIKeyedMutex on device B");
      return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(frame.width);
    desc.Height = static_cast<UINT>(frame.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(render_device_->CreateTexture2D(&desc, nullptr, &copy_texture_))) {
      GG_ERROR("Failed to create RGBA copy texture");
      return false;
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input_view_desc{};
    input_view_desc.FourCC = 0;
    input_view_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    input_view_desc.Texture2D.MipSlice = 0;
    input_view_desc.Texture2D.ArraySlice = 0;
    if (FAILED(render_video_device_->CreateVideoProcessorInputView(
            opened_nv12_.Get(),
            render_video_processor_enumerator_.Get(),
            &input_view_desc,
            &input_view_))) {
      GG_ERROR("CreateVideoProcessorInputView failed");
      return false;
    }

    GG_INFO("D3D11GlInteropTexture: created RGBA copy texture {}x{}",
            frame.width, frame.height);
  }

  if (handle->d3d11_lock != nullptr) {
    handle->d3d11_lock(handle->d3d11_lock_ctx);
  }
  HRESULT copy_sync = keyed_mutex_a_->AcquireSync(0, INFINITE);
  if (FAILED(copy_sync)) {
    if (handle->d3d11_unlock != nullptr) {
      handle->d3d11_unlock(handle->d3d11_lock_ctx);
    }
    GG_ERROR("keyed mutex A AcquireSync failed: 0x{:08x}", static_cast<unsigned>(copy_sync));
    return false;
  }
  auto& copy_timer = copy_timers_[copy_timer_index_ % copy_timers_.size()];
  bool const copy_timer_active =
      begin_timer(decoder_device_.Get(), decoder_context_.Get(), copy_timer, last_copy_gpu_ms_);
  D3D11_BOX visible_source_box{};
  visible_source_box.right = static_cast<UINT>(frame.width);
  visible_source_box.bottom = static_cast<UINT>(frame.height);
  visible_source_box.back = 1;
  decoder_context_->CopySubresourceRegion(
      shared_nv12_.Get(), 0, 0, 0, 0, source, handle->array_slice, &visible_source_box);
  end_timer(decoder_context_.Get(), copy_timer, copy_timer_active);
  if (copy_timer_active) {
    ++copy_timer_index_;
  }
  copy_sync = keyed_mutex_a_->ReleaseSync(1);
  decoder_context_->Flush();
  if (handle->d3d11_unlock != nullptr) {
    handle->d3d11_unlock(handle->d3d11_lock_ctx);
  }
  handle->owner.reset();
  if (FAILED(copy_sync)) {
    GG_ERROR("keyed mutex A ReleaseSync failed: 0x{:08x}", static_cast<unsigned>(copy_sync));
    return false;
  }

  D3D11_VIDEO_PROCESSOR_STREAM stream{};
  stream.Enable = TRUE;
  stream.pInputSurface = input_view_.Get();

  // Keep this view per-update. Caching it has caused stale output on some
  // Windows/NVIDIA interop paths even when the target texture is unchanged.
  D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC output_view_desc{};
  output_view_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
  output_view_desc.Texture2D.MipSlice = 0;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> output_view;
  if (FAILED(render_video_device_->CreateVideoProcessorOutputView(
          copy_texture_.Get(),
          render_video_processor_enumerator_.Get(),
          &output_view_desc,
          &output_view))) {
    GG_ERROR("CreateVideoProcessorOutputView failed");
    return false;
  }

  HRESULT blt_sync = keyed_mutex_b_->AcquireSync(1, INFINITE);
  if (FAILED(blt_sync)) {
    GG_ERROR("keyed mutex B AcquireSync failed: 0x{:08x}", static_cast<unsigned>(blt_sync));
    return false;
  }
  auto& blt_timer = blt_timers_[blt_timer_index_ % blt_timers_.size()];
  bool const blt_timer_active =
      begin_timer(render_device_.Get(), render_context_.Get(), blt_timer, last_blt_gpu_ms_);
  HRESULT const blt_result =
      render_video_context_->VideoProcessorBlt(render_video_processor_.Get(),
                                               output_view.Get(),
                                               0,
                                               1,
                                               &stream);
  end_timer(render_context_.Get(), blt_timer, blt_timer_active);
  if (blt_timer_active) {
    ++blt_timer_index_;
  }
  blt_sync = keyed_mutex_b_->ReleaseSync(0);
  if (FAILED(blt_result)) {
    GG_ERROR("VideoProcessorBlt failed: 0x{:08x}",
             static_cast<unsigned>(blt_result));
    return false;
  }
  if (FAILED(blt_sync)) {
    GG_ERROR("keyed mutex B ReleaseSync failed: 0x{:08x}", static_cast<unsigned>(blt_sync));
    return false;
  }
  last_blt_queued_ = base::now();

  if (dx_device_ == nullptr) {
    dx_device_ = wgl_dx_open_device(render_device_.Get());
  }

  if (dx_object_ == nullptr) {
    dx_object_ = wgl_dx_register_object(dx_device_, copy_texture_.Get(),
                                        gl_texture_, GL_TEXTURE_2D,
                                        WGL_ACCESS_READ_ONLY_NV);
    if (dx_object_ == nullptr) {
      GG_ERROR("wglDXRegisterObjectNV failed");
      return false;
    }
  }

  if (diag_gate().should_log(update_count_)) {
    GG_DEBUG("d3d11_interop: update={} frame={} rtp={} source={} slice={} "
             "size={}x{} blt=ok",
             update_count_,
             frame.frame_id,
             frame.rtp_timestamp,
             static_cast<void*>(source),
             handle->array_slice,
             frame.width,
             frame.height);
  }

  width_ = frame.width;
  height_ = frame.height;
  return true;
}

bool D3D11GlInteropTexture::lock() {
  if (dx_object_ == nullptr) return false;
  if (wgl_dx_lock_objects(dx_device_, 1, &dx_object_) == FALSE) {
    GG_ERROR("wglDXLockObjectsNV failed: {}", static_cast<int>(GetLastError()));
    return false;
  }
  return true;
}

void D3D11GlInteropTexture::unlock() {
  if (dx_object_ == nullptr) return;
  wgl_dx_unlock_objects(dx_device_, 1, &dx_object_);
}

void D3D11GlInteropTexture::shutdown() {
  // Deliberately DO NOT call wglDXUnregisterObjectNV / wglDXCloseDeviceNV
  // here. On the NVIDIA driver (nvwgf2umx.dll, observed on 596.36)
  // wglDXUnregisterObjectNV access-violates during process-exit teardown.
  // (The same call is fine mid-run, e.g. the resize path in update().)
  // shutdown() only runs at process exit, so we let the GL context
  // destruction and process teardown reclaim the interop registration; the
  // D3D resources and GL texture released below are safe to drop here.
  // Zero the handles so a second shutdown() is a no-op.
  dx_object_ = nullptr;
  dx_device_ = nullptr;
  // ComPtr resets release in defined order. Views first, then textures and
  // keyed mutexes, then device-level objects.
  input_view_.Reset();
  opened_nv12_.Reset();
  keyed_mutex_a_.Reset();
  keyed_mutex_b_.Reset();
  shared_nv12_.Reset();
  copy_texture_.Reset();
  render_video_processor_.Reset();
  render_video_processor_enumerator_.Reset();
  render_video_context_.Reset();
  render_video_device_.Reset();
  render_context_.Reset();
  render_device_.Reset();
  decoder_context_.Reset();
  decoder_device_.Reset();

  if (gl_texture_ != 0) {
    glDeleteTextures(1, &gl_texture_);
    gl_texture_ = 0;
  }
  width_ = 0;
  height_ = 0;
  last_blt_queued_ = {};
  for (auto& timer : copy_timers_) {
    timer = {};
  }
  for (auto& timer : blt_timers_) {
    timer = {};
  }
  copy_timer_index_ = 0;
  blt_timer_index_ = 0;
  last_copy_gpu_ms_ = 0.0;
  last_blt_gpu_ms_ = 0.0;
  update_count_ = 0;
}

}  // namespace gargoyle::render
