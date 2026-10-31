/*
 * One log line at start with the graphics backend, SDL's video driver and the HLSL compiler Dawn really uses
 * (port/docs/link-bringup.md, "Making a release", "The shader compiler DLLs"). Aurora asks for Dawn's `use_dxc` toggle on Windows. On D3D12 the toggle stays on and Dawn
 * compiles HLSL with DXC (dxcompiler.dll and dxil.dll next to the program); if dxil.dll is missing, Dawn does not fall back to FXC:
 * the D3D12 device is refused ("DynamicLib.Open: dxil.dll") and Aurora goes on to Vulkan. D3D11 always compiles with FXC
 * (d3dcompiler_47.dll, part of Windows); Vulkan takes SPIR-V and needs no HLSL compiler. dawn::native::GetTogglesUsed lists the
 * toggles the device ended up with. Uses Aurora's internal lib/webgpu/gpu.hpp (g_device, g_backendType), like the flight recorder in
 * the same library.
 */
#include <cstdio>
#include <cstring>
#include <string>

#include <dawn/native/DawnNative.h>
#include <SDL3/SDL_video.h>

#include "webgpu/gpu.hpp" /* INTERNAL (Aurora lib/): g_device, g_backendType */

extern "C" void port_gpu_log_info(void)
{
    if (!aurora::webgpu::g_device) {
        return;
    }
    bool dxc = false;
    std::string list;
    for (const char* t : dawn::native::GetTogglesUsed(aurora::webgpu::g_device.Get())) {
        dxc |= std::strcmp(t, "use_dxc") == 0;
        if (!list.empty()) {
            list += ' ';
        }
        list += t;
    }
    const wgpu::BackendType b = aurora::webgpu::g_backendType;
    const char* name = b == wgpu::BackendType::D3D12 ? "D3D12" : b == wgpu::BackendType::D3D11 ? "D3D11"
                     : b == wgpu::BackendType::Vulkan ? "Vulkan" : "other";
    const char* hlsl = b == wgpu::BackendType::D3D12 ? (dxc ? "DXC (dxcompiler.dll, dxil.dll)" : "FXC (d3dcompiler_47.dll)")
                     : b == wgpu::BackendType::D3D11 ? "FXC (d3dcompiler_47.dll)"
                                                     : "none (SPIR-V)";
    const char* video = SDL_GetCurrentVideoDriver(); /* Linux: x11 or wayland */
    std::printf("[gpu] backend %s; SDL video driver %s; HLSL compiler: %s; Dawn toggles: %s\n", name, video != nullptr ? video : "?",
                hlsl, list.c_str());
    std::fflush(stdout);
}
