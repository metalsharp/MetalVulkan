// DXVK's ID3D11VkExtContext (DXVK's src/d3d11/d3d11_interfaces.h, zlib license), which NVAPI's D3D11 extensions
// use on this lane, as DXVK-NVAPI does
#pragma once

#include <d3d11.h>

enum D3D11_VK_BARRIER_CONTROL : uint32_t {
  D3D11_VK_BARRIER_CONTROL_IGNORE_WRITE_AFTER_WRITE = 1 << 0,
};

MIDL_INTERFACE("fd0bca13-5cb6-4c3a-987e-4750de2ca791")
ID3D11VkExtContext : public IUnknown {
  virtual void STDMETHODCALLTYPE MultiDrawIndirect(UINT DrawCount, ID3D11Buffer *pBufferForArgs, UINT ByteOffsetForArgs,
                                                   UINT ByteStrideForArgs) = 0;
  virtual void STDMETHODCALLTYPE MultiDrawIndexedIndirect(UINT DrawCount, ID3D11Buffer *pBufferForArgs,
                                                          UINT ByteOffsetForArgs, UINT ByteStrideForArgs) = 0;
  virtual void STDMETHODCALLTYPE MultiDrawIndirectCount(UINT MaxDrawCount, ID3D11Buffer *pBufferForCount,
                                                        UINT ByteOffsetForCount, ID3D11Buffer *pBufferForArgs,
                                                        UINT ByteOffsetForArgs, UINT ByteStrideForArgs) = 0;
  virtual void STDMETHODCALLTYPE MultiDrawIndexedIndirectCount(UINT MaxDrawCount, ID3D11Buffer *pBufferForCount,
                                                               UINT ByteOffsetForCount, ID3D11Buffer *pBufferForArgs,
                                                               UINT ByteOffsetForArgs, UINT ByteStrideForArgs) = 0;
  virtual void STDMETHODCALLTYPE SetDepthBoundsTest(BOOL Enable, FLOAT MinDepthBounds, FLOAT MaxDepthBounds) = 0;
  virtual void STDMETHODCALLTYPE SetBarrierControl(UINT ControlFlags) = 0;
};

#ifndef _MSC_VER
__CRT_UUID_DECL(ID3D11VkExtContext, 0xfd0bca13,0x5cb6,0x4c3a,0x98,0x7e,0x47,0x50,0xde,0x2c,0xa7,0x91);
#endif

// DXVK's and VKD3D-Proton's interface for NVIDIA Reflex (DXVK's src/d3d11/d3d11_interfaces.h, zlib license): the
// device's side of VK_NV_low_latency2
struct D3D_LOW_LATENCY_FRAME_REPORT {
  UINT64 frameID;
  UINT64 inputSampleTime;
  UINT64 simStartTime;
  UINT64 simEndTime;
  UINT64 renderSubmitStartTime;
  UINT64 renderSubmitEndTime;
  UINT64 presentStartTime;
  UINT64 presentEndTime;
  UINT64 driverStartTime;
  UINT64 driverEndTime;
  UINT64 osRenderQueueStartTime;
  UINT64 osRenderQueueEndTime;
  UINT64 gpuRenderStartTime;
  UINT64 gpuRenderEndTime;
  UINT32 gpuActiveRenderTimeUs;
  UINT32 gpuFrameTimeUs;
  UINT8 rsvd[120];
};

struct D3D_LOW_LATENCY_RESULTS {
  UINT32 version;
  D3D_LOW_LATENCY_FRAME_REPORT frameReports[64];
  UINT8 rsvd[32];
};

MIDL_INTERFACE("f3112584-41f9-348d-a59b-00b7e1d285d6")
ID3DLowLatencyDevice : public IUnknown {
  virtual BOOL STDMETHODCALLTYPE SupportsLowLatency() = 0;
  virtual HRESULT STDMETHODCALLTYPE LatencySleep() = 0;
  virtual HRESULT STDMETHODCALLTYPE SetLatencySleepMode(BOOL LowLatencyEnable, BOOL LowLatencyBoost,
                                                        UINT32 MinIntervalUs) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetLatencyMarker(UINT64 FrameId, UINT32 MarkerType) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetLatencyInfo(D3D_LOW_LATENCY_RESULTS *pLowLatencyResults) = 0;
};

#ifndef _MSC_VER
__CRT_UUID_DECL(ID3DLowLatencyDevice, 0xf3112584,0x41f9,0x348d,0xa5,0x9b,0x00,0xb7,0xe1,0xd2,0x85,0xd6);
#endif
