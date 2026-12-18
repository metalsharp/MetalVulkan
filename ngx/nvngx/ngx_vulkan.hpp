// NGX's Vulkan side: the structures NVIDIA's NGX library passes its core for Vulkan (nvsdk_ngx_vk.h's layout), the
// MetalFX scales MoltenVK runs (mvk_metalfx.h) recorded in the application's own command buffers, and the registry
// values and certificate NVIDIA's library finds the core with, for a Vulkan program, which has no DXGI to write them.
//
// This library is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser General
// Public License as published by the Free Software Foundation; either version 2.1 of the License, or (at your
// option) any later version.
#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "../../dxvk/src/dxvk/mvk_metalfx.h"
#include "../common/lane.hpp"
#include "../../dxvk/src/dxgi/dxgi_ngx_certificate.h"

namespace ngx {

// NVSDK_NGX_Resource_VK
struct NVNGX_ImageViewInfo_VK {
  VkImageView ImageView;
  VkImage Image;
  VkImageSubresourceRange SubresourceRange;
  VkFormat Format;
  unsigned int Width;
  unsigned int Height;
};

struct NVNGX_BufferInfo_VK {
  VkBuffer Buffer;
  unsigned int SizeInBytes;
};

struct NVNGX_Resource_VK {
  union {
    NVNGX_ImageViewInfo_VK ImageViewInfo;
    NVNGX_BufferInfo_VK BufferInfo;
  } Resource;
  unsigned int Type; // 0: an image view, 1: a buffer
  bool ReadWrite;
};

// The device the application gave Init, what its MoltenVK has, and how to record in its command buffers
struct VulkanDevice {
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkCmdPipelineBarrier2 pipeline_barrier2 = nullptr;
  PFN_vkCmdPipelineBarrier pipeline_barrier = nullptr; // for a device without the other (DOOM Eternal's, Vulkan 1.1)
  bool temporal = false;
  bool denoised = false;
};

static std::mutex vulkan_mutex;
static VulkanDevice vulkan_device;
static std::vector<uint64_t> vulkan_released_scalers;
static uint64_t vulkan_next_scaler = 0;

// whether MoltenVK's driverInfo has the word
static bool DriverHas(const char *info, const char *word) {
  size_t length = strlen(word);
  for (const char *at = info; (at = strstr(at, word)); at += length)
    if ((at == info || at[-1] == ' ') && (!at[length] || at[length] == ' '))
      return true;
  return false;
}

static void InitVulkan(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
                       PFN_vkGetInstanceProcAddr get_instance, PFN_vkGetDeviceProcAddr get_device) {
  HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
  if (!get_instance && vulkan)
    get_instance = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(vulkan, "vkGetInstanceProcAddr");
  if (!get_device && vulkan)
    get_device = (PFN_vkGetDeviceProcAddr)(void *)GetProcAddress(vulkan, "vkGetDeviceProcAddr");
  if (!get_instance || !get_device)
    return;

  VulkanDevice made;
  made.device = device;
  made.pipeline_barrier2 = (PFN_vkCmdPipelineBarrier2)get_device(device, "vkCmdPipelineBarrier2");
  if (!made.pipeline_barrier2)
    made.pipeline_barrier2 = (PFN_vkCmdPipelineBarrier2)get_device(device, "vkCmdPipelineBarrier2KHR");
  made.pipeline_barrier = (PFN_vkCmdPipelineBarrier)get_device(device, "vkCmdPipelineBarrier");
  auto properties2 =
      (PFN_vkGetPhysicalDeviceProperties2)get_instance(instance, "vkGetPhysicalDeviceProperties2");
  if (!properties2)
    properties2 = (PFN_vkGetPhysicalDeviceProperties2)get_instance(instance, "vkGetPhysicalDeviceProperties2KHR");
  if (properties2 && (made.pipeline_barrier2 || made.pipeline_barrier)) {
    VkPhysicalDeviceDriverProperties driver = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver};
    properties2(physical_device, &properties);
    made.temporal = DriverHas(driver.driverInfo, VK_MVK_METALFX_DRIVER_INFO);
    made.denoised = DriverHas(driver.driverInfo, VK_MVK_METALFX_DENOISED_DRIVER_INFO);
  }
  if (!made.temporal)
    lane::log("warn", "Vulkan: a driver without MetalFX");
  std::lock_guard<std::mutex> lock(vulkan_mutex);
  vulkan_device = made;
}

static VulkanDevice CurrentVulkanDevice() {
  std::lock_guard<std::mutex> lock(vulkan_mutex);
  return vulkan_device;
}

static uint64_t NewVulkanScaler() {
  std::lock_guard<std::mutex> lock(vulkan_mutex);
  return ++vulkan_next_scaler;
}

// its history goes with the next scale that is recorded, or with the device
static void ReleaseVulkanScaler(uint64_t id) {
  std::lock_guard<std::mutex> lock(vulkan_mutex);
  if (id)
    vulkan_released_scalers.push_back(id);
}

// the format MetalFX reads an image as: a float for an integer-typed depth or exposure, and for motion vectors
static VkFormat ScaleFormat(VkFormat format, bool motion) {
  switch (format) {
  case VK_FORMAT_R32_UINT:
  case VK_FORMAT_R32_SINT:
    return VK_FORMAT_R32_SFLOAT;
  case VK_FORMAT_R16_UINT:
  case VK_FORMAT_R16_SINT:
    return VK_FORMAT_R16_SFLOAT;
  case VK_FORMAT_R32G32_UINT:
  case VK_FORMAT_R32G32_SINT:
    return VK_FORMAT_R32G32_SFLOAT;
  case VK_FORMAT_R16G16_UINT:
  case VK_FORMAT_R16G16_SINT:
  case VK_FORMAT_R16G16_UNORM:
  case VK_FORMAT_R16G16_SNORM:
    return motion ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_UNDEFINED;
  default:
    return VK_FORMAT_UNDEFINED;
  }
}

// puts the image NGX's parameters name at `index` in the scale; false where they name none
static bool SetScaleImage(VkMetalFXScaleInfoMVK &info, VkMetalFXImageMVK index, const void *resource,
                          bool motion = false) {
  auto image = static_cast<const NVNGX_Resource_VK *>(resource);
  if (!image || image->Type != 0 || !image->Resource.ImageViewInfo.Image)
    return false;
  info.images[index] = image->Resource.ImageViewInfo.Image;
  info.formats[index] = ScaleFormat(image->Resource.ImageViewInfo.Format, motion);
  return true;
}

// records the scale between two barriers, so it comes after all that was recorded and before all that will be
static bool RecordVulkanScale(VkCommandBuffer commands, VkMetalFXScaleInfoMVK &info) {
  std::vector<uint64_t> released;
  PFN_vkCmdPipelineBarrier2 pipeline_barrier2;
  PFN_vkCmdPipelineBarrier pipeline_barrier;
  {
    std::lock_guard<std::mutex> lock(vulkan_mutex);
    pipeline_barrier2 = vulkan_device.pipeline_barrier2;
    pipeline_barrier = vulkan_device.pipeline_barrier;
    if (!pipeline_barrier2 && !pipeline_barrier)
      return false;
    released.swap(vulkan_released_scalers);
  }
  info.releaseScalerIdCount = uint32_t(released.size());
  info.pReleaseScalerIds = released.data();

  if (!pipeline_barrier2) {
    VkMemoryBarrier memory = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, &info};
    memory.srcAccessMask = memory.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    pipeline_barrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memory, 0,
                     nullptr, 0, nullptr);
    memory.pNext = nullptr;
    pipeline_barrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memory, 0,
                     nullptr, 0, nullptr);
    return true;
  }
  VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, &info};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  pipeline_barrier2(commands, &dependency);
  dependency.pNext = nullptr;
  pipeline_barrier2(commands, &dependency);
  return true;
}

// whether this program is to have DLSS in Vulkan: METALSHARP_VULKAN_DLSS=1, which MetalSharp sets for RTX Remix
static bool VulkanRequested() {
  return lane::env("METALSHARP_VULKAN_DLSS") == "1";
}

// NGX loads only a core whose signature chains to a trusted root: this one's certificate, in this prefix
static bool TrustCertificate() {
  typedef void *(WINAPI * PFN_CertOpenStore)(LPCSTR, DWORD, ULONG_PTR, DWORD, const void *);
  typedef BOOL(WINAPI * PFN_CertAddEncodedCertificateToStore)(void *, DWORD, const BYTE *, DWORD, DWORD, void *);
  typedef BOOL(WINAPI * PFN_CertCloseStore)(void *, DWORD);
  HMODULE crypt32 = LoadLibraryW(L"crypt32.dll");
  if (!crypt32)
    return false;
  auto open = (PFN_CertOpenStore)(void *)GetProcAddress(crypt32, "CertOpenStore");
  auto add = (PFN_CertAddEncodedCertificateToStore)(void *)GetProcAddress(crypt32, "CertAddEncodedCertificateToStore");
  auto close = (PFN_CertCloseStore)(void *)GetProcAddress(crypt32, "CertCloseStore");
  bool trusted = false;
  // CERT_STORE_PROV_SYSTEM_W, CERT_SYSTEM_STORE_LOCAL_MACHINE; X509_ASN_ENCODING, CERT_STORE_ADD_USE_EXISTING
  if (open && add && close) {
    if (void *store = open((LPCSTR)10, 0, 0, 2 << 16, L"Root")) {
      trusted = add(store, 1, mullion_ngx_certificate, sizeof(mullion_ngx_certificate), 2, nullptr);
      close(store, 0);
    }
  }
  FreeLibrary(crypt32);
  return trusted;
}

// NVIDIA's ARM64 library looks for its core as _arm64_nvngx.dll: this core under that name too, beside nvngx.dll
static bool HaveArm64Name(const std::wstring &folder) {
  std::wstring from = folder + L"\\nvngx.dll", to = folder + L"\\_arm64_nvngx.dll";
  WIN32_FILE_ATTRIBUTE_DATA a, b;
  if (GetFileAttributesExW(to.c_str(), GetFileExInfoStandard, &b) &&
      GetFileAttributesExW(from.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow == b.nFileSizeLow &&
      !CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime))
    return true;
  return CopyFileW(from.c_str(), to.c_str(), FALSE);
}

// the registry values the NVIDIA driver names its NGX core in, for System32
static bool RegisterCore() {
  WCHAR folder[MAX_PATH];
  UINT length = GetSystemDirectoryW(folder, MAX_PATH);
  if (!length || length >= MAX_PATH)
    return false;
  static const struct {
    const WCHAR *key, *value;
  } entries[] = {
      {L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore", L"FullPath"},
      {L"SYSTEM\\CurrentControlSet\\Services\\nvlddmkm\\NGXCore", L"NGXPath"},
  };
  for (const auto &entry : entries) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, entry.key, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr))
      return false;
    LSTATUS status = RegSetValueExW(key, entry.value, 0, REG_SZ, (const BYTE *)folder, (length + 1) * sizeof(WCHAR));
    RegCloseKey(key);
    if (status)
      return false;
  }
  return HaveArm64Name(std::wstring(folder, length)) && TrustCertificate();
}

} // namespace ngx
