#include "gpu/vk_loader.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <cstdlib>

namespace gpu::vk {

#define GPU_VK_DEFINE(name) PFN_##name name = nullptr;
GPU_VK_GLOBAL(GPU_VK_DEFINE)
GPU_VK_INSTANCE(GPU_VK_DEFINE)
GPU_VK_DEVICE(GPU_VK_DEFINE)
#undef GPU_VK_DEFINE
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;

namespace {
void* g_library = nullptr;
VkInstance g_instance = VK_NULL_HANDLE;
bool g_custom = false;
}  // namespace

bool CustomLoader() { return g_custom; }

bool OpenLibrary(const char** reason) {
    if (vkGetInstanceProcAddr) return true;
#ifdef _WIN32
    HMODULE m = ::LoadLibraryW(L"vulkan-1.dll");
    if (!m) {
        if (reason) *reason = "vulkan-1.dll isn't installed (the graphics driver has no Vulkan)";
        return false;
    }
    g_library = m;
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        reinterpret_cast<void*>(::GetProcAddress(m, "vkGetInstanceProcAddr")));
#else
    // XBE_VK_LOADER=<path to the Vulkan loader's library>: that loader in place of the usual one, for the layers it can run (the validation
    // layer, with VK_INSTANCE_LAYERS and VK_LAYER_PATH; on a Mac also VK_DRIVER_FILES for MoltenVK's driver file)
    if (const char* path = std::getenv("XBE_VK_LOADER"); path && *path) {
        g_library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!g_library) {
            if (reason) *reason = "XBE_VK_LOADER's library could not be opened";
            return false;
        }
        g_custom = true;
    }
#ifdef __APPLE__
    // MoltenVK itself, without the Vulkan loader: Homebrew's for a plain build, the copy inside a Mac app (sdk/host/bundle.sh)
    if (!g_library) g_library = dlopen("@rpath/libMoltenVK.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!g_library) {
        if (reason) *reason = "libMoltenVK.dylib isn't installed (brew install molten-vk)";
        return false;
    }
#elif defined(__ANDROID__)
    if (!g_library) g_library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);  // Android's has no ".1"
    if (!g_library) {
        if (reason) *reason = "libvulkan.so isn't installed";
        return false;
    }
#else
    if (!g_library) g_library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_library) {
        if (reason) *reason = "libvulkan.so.1 isn't installed";
        return false;
    }
#endif
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(g_library, "vkGetInstanceProcAddr"));
#endif
    if (!vkGetInstanceProcAddr) {
        if (reason) *reason = "the Vulkan loader has no vkGetInstanceProcAddr";
        return false;
    }
#define GPU_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(VK_NULL_HANDLE, #name));
    GPU_VK_GLOBAL(GPU_VK_LOAD)
#undef GPU_VK_LOAD
    if (!vkCreateInstance) {
        if (reason) *reason = "the Vulkan loader has no vkCreateInstance";
        return false;
    }
    return true;
}

void LoadInstance(VkInstance instance) {
    g_instance = instance;
#define GPU_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance, #name));
    GPU_VK_INSTANCE(GPU_VK_LOAD)
#undef GPU_VK_LOAD
}

void LoadDevice(VkDevice device) {
#define GPU_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name));
    GPU_VK_DEVICE(GPU_VK_LOAD)
#undef GPU_VK_LOAD
}

PFN_vkVoidFunction Lookup(const char* name, void* instance) {
    VkInstance i = instance ? static_cast<VkInstance>(instance) : g_instance;
    return vkGetInstanceProcAddr ? vkGetInstanceProcAddr(i, name) : nullptr;
}

}  // namespace gpu::vk
