#!/usr/bin/env python3
"""Idempotently apply minimal HarmonyOS (__OHOS__) host patches to gfxstream & aemu."""
import os
import sys


def patch_file(path: str, old: str, new: str, tag: str) -> None:
    with open(path, "r", encoding="utf-8") as f:
        src = f.read()
    if new in src:
        print(f"[patch] already applied: {tag}")
        return
    if old not in src:
        raise RuntimeError(f"Patch anchor not found for {tag} in {path}")
    src = src.replace(old, new, 1)
    with open(path, "w", encoding="utf-8") as f:
        f.write(src)
    print(f"[patch] applied: {tag}")


def main() -> None:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tp = os.path.join(root, "third_party")
    gfx = os.path.join(tp, "gfxstream")

    # 1. render_api_platform_types.h: OHNativeWindow* as FBNativeWindowType
    patch_file(
        os.path.join(gfx, "include/render-utils/render_api_platform_types.h"),
        "#elif defined(ANDROID)\n"
        "#include <android/native_window.h>\n"
        "typedef ANativeWindow*    FBNativeWindowType;",
        "#elif defined(ANDROID)\n"
        "#include <android/native_window.h>\n"
        "typedef ANativeWindow*    FBNativeWindowType;\n"
        "#elif defined(__OHOS__)\n"
        "#include <native_window/external_window.h>\n"
        "typedef OHNativeWindow*   FBNativeWindowType;",
        "render_api_platform_types OHOS",
    )

    # 2. EglGlobalInfo.cpp: force egl2egl on OHOS (no GLX)
    patch_file(
        os.path.join(gfx, "host/gl/glestranslator/EGL/EglGlobalInfo.cpp"),
        "#if defined(ANDROID) || defined(__QNX__)",
        "#if defined(ANDROID) || defined(__QNX__) || defined(__OHOS__)",
        "EglGlobalInfo OHOS egl2egl",
    )

    # 3. EglOsApi_egl.cpp: OHOS headers, libGLESv3.so, no X11/GLX, OHNativeWindow queries
    egl_api = os.path.join(gfx, "host/gl/glestranslator/EGL/EglOsApi_egl.cpp")
    patch_file(
        egl_api,
        "#ifdef __linux__\n"
        "#include \"X11Support.h\"\n"
        "#include \"X11ErrorHandler.h\"\n"
        "#endif",
        "#if defined(__OHOS__)\n"
        "#include <dlfcn.h>\n"
        "#include <native_window/external_window.h>\n"
        "#elif defined(__linux__)\n"
        "#include \"X11Support.h\"\n"
        "#include \"X11ErrorHandler.h\"\n"
        "#endif",
        "EglOsApi_egl OHOS include",
    )
    patch_file(
        egl_api,
        "#elif defined(__linux__)\n\n\n"
        "static const char* kEGLLibName = \"libEGL.so\";\n"
        "static const char* kGLES2LibName = \"libGLESv2.so\";\n\n"
        "static const char* kEGLLibNameAlt = \"libEGL.so.1\";\n"
        "static const char* kGLES2LibNameAlt = \"libGLESv2.so.2\";",
        "#elif defined(__OHOS__)\n"
        "static const char* kEGLLibName = \"libEGL.so\";\n"
        "static const char* kGLES2LibName = \"libGLESv3.so\";\n"
        "static const char* kEGLLibNameAlt = \"libEGL.so\";\n"
        "static const char* kGLES2LibNameAlt = \"libGLESv2.so\";\n"
        "#elif defined(__linux__)\n\n\n"
        "static const char* kEGLLibName = \"libEGL.so\";\n"
        "static const char* kGLES2LibName = \"libGLESv2.so\";\n\n"
        "static const char* kEGLLibNameAlt = \"libEGL.so.1\";\n"
        "static const char* kGLES2LibNameAlt = \"libGLESv2.so.2\";",
        "EglOsApi_egl OHOS libGLESv3",
    )
    patch_file(
        egl_api,
        "#ifdef __linux__\n"
        "    ::Display* mGlxDisplay = nullptr;\n"
        "#endif // __linux__",
        "#if defined(__linux__) && !defined(__OHOS__)\n"
        "    ::Display* mGlxDisplay = nullptr;\n"
        "#endif // __linux__",
        "EglOsApi_egl OHOS no mGlxDisplay",
    )
    patch_file(
        egl_api,
        "#ifdef ANDROID\n"
        "    mGlxDisplay = nullptr;\n"
        "#elif defined(__linux__)\n"
        "    if (mHeadless) mGlxDisplay = nullptr;\n"
        "    else mGlxDisplay = getX11Api()->XOpenDisplay(0);\n"
        "#endif // __linux__",
        "#if defined(ANDROID) || defined(__OHOS__)\n"
        "    // No X11 display on Android/OHOS\n"
        "#elif defined(__linux__)\n"
        "    if (mHeadless) mGlxDisplay = nullptr;\n"
        "    else mGlxDisplay = getX11Api()->XOpenDisplay(0);\n"
        "#endif // __linux__",
        "EglOsApi_egl OHOS no XOpenDisplay",
    )
    patch_file(
        egl_api,
        "EglOsEglDisplay::~EglOsEglDisplay() {\n"
        "#ifdef ANDROID\n"
        "#elif defined(__linux__)\n"
        "    if (mGlxDisplay) getX11Api()->XCloseDisplay(mGlxDisplay);\n"
        "#endif // __linux__\n"
        "}",
        "EglOsEglDisplay::~EglOsEglDisplay() {\n"
        "#if defined(ANDROID) || defined(__OHOS__)\n"
        "#elif defined(__linux__)\n"
        "    if (mGlxDisplay) getX11Api()->XCloseDisplay(mGlxDisplay);\n"
        "#endif // __linux__\n"
        "}",
        "EglOsApi_egl OHOS no XCloseDisplay",
    )
    patch_file(
        egl_api,
        "#elif defined(ANDROID)\n"
        "    return true;\n"
        "#elif defined(__linux__)\n"
        "    Window root;",
        "#elif defined(ANDROID) || defined(__OHOS__)\n"
        "    return win != 0;\n"
        "#elif defined(__linux__)\n"
        "    Window root;",
        "EglOsApi_egl OHOS isValidNativeWin",
    )
    patch_file(
        egl_api,
        "#elif defined(ANDROID)\n"
        "    *width = ANativeWindow_getWidth((ANativeWindow*)win);\n"
        "    *height = ANativeWindow_getHeight((ANativeWindow*)win);\n"
        "    return true;\n"
        "#elif defined(__linux__)",
        "#elif defined(ANDROID)\n"
        "    *width = ANativeWindow_getWidth((ANativeWindow*)win);\n"
        "    *height = ANativeWindow_getHeight((ANativeWindow*)win);\n"
        "    return true;\n"
        "#elif defined(__OHOS__)\n"
        "    using FnHandleOpt = int32_t (*)(OHNativeWindow*, int, ...);\n"
        "    static FnHandleOpt sOpt = []() -> FnHandleOpt {\n"
        "        void* h = dlopen(\"libnative_window.so\", RTLD_LAZY | RTLD_LOCAL);\n"
        "        return reinterpret_cast<FnHandleOpt>(dlsym(h ? h : RTLD_DEFAULT, \"OH_NativeWindow_NativeWindowHandleOpt\"));\n"
        "    }();\n"
        "    int32_t ohH = 0, ohW = 0;\n"
        "    if (sOpt && sOpt((OHNativeWindow*)win, GET_BUFFER_GEOMETRY, &ohH, &ohW) == 0 && ohW > 0 && ohH > 0) {\n"
        "        *width = static_cast<unsigned int>(ohW);\n"
        "        *height = static_cast<unsigned int>(ohH);\n"
        "        return true;\n"
        "    }\n"
        "    return false;\n"
        "#elif defined(__linux__)",
        "EglOsApi_egl OHOS checkWindowPixelFormatMatch",
    )
    patch_file(
        egl_api,
        "#ifdef __APPLE__\n"
        "    win = nsGetLayer(win);\n"
        "#endif\n"
        "    EGLSurface surface = mDispatcher.eglCreateWindowSurface(",
        "#ifdef __APPLE__\n"
        "    win = nsGetLayer(win);\n"
        "#endif\n"
        "#ifdef __OHOS__\n"
        "    {\n"
        "        EGLint nativeVisualId = 0;\n"
        "        if (mDispatcher.eglGetConfigAttrib(mDisplay, ((EglOsEglPixelFormat*)pf)->mConfigId,\n"
        "                                           EGL_NATIVE_VISUAL_ID, &nativeVisualId) && nativeVisualId > 0) {\n"
        "            using FnHandleOpt = int32_t (*)(OHNativeWindow*, int, ...);\n"
        "            static FnHandleOpt sOpt = []() -> FnHandleOpt {\n"
        "                void* h = dlopen(\"libnative_window.so\", RTLD_LAZY | RTLD_LOCAL);\n"
        "                return reinterpret_cast<FnHandleOpt>(dlsym(h ? h : RTLD_DEFAULT, \"OH_NativeWindow_NativeWindowHandleOpt\"));\n"
        "            }();\n"
        "            if (sOpt && win) {\n"
        "                sOpt((OHNativeWindow*)win, SET_FORMAT, nativeVisualId);\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    EGLSurface surface = mDispatcher.eglCreateWindowSurface(",
        "EglOsApi_egl OHOS sync SET_FORMAT with EGL_NATIVE_VISUAL_ID",
    )
    emugl = os.path.join(gfx, "host/gl/EmulationGl.cpp")
    patch_file(
        emugl,
        "    const GLint configAttribs[] = {\n"
        "        EGL_RED_SIZE, kWantedRedSize,             //\n"
        "        EGL_GREEN_SIZE, kWantedGreenSize,         //\n"
        "        EGL_BLUE_SIZE, kWantedBlueSize,           //\n"
        "        EGL_SURFACE_TYPE, surfaceType,            //\n"
        "        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,  //\n"
        "        EGL_NONE,                                 //\n"
        "    };",
        "    const GLint configAttribs[] = {\n"
        "        EGL_RED_SIZE, kWantedRedSize,             //\n"
        "        EGL_GREEN_SIZE, kWantedGreenSize,         //\n"
        "        EGL_BLUE_SIZE, kWantedBlueSize,           //\n"
        "#ifdef __OHOS__\n"
        "        EGL_ALPHA_SIZE, 8,                        //\n"
        "#endif\n"
        "        EGL_SURFACE_TYPE, surfaceType,            //\n"
        "        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,  //\n"
        "        EGL_NONE,                                 //\n"
        "    };",
        "EmulationGl OHOS prefer RGBA8888 config",
    )

    # 4. DisplaySurfaceVk.cpp: VK_OHOS_surface support
    dsvk = os.path.join(gfx, "host/vulkan/DisplaySurfaceVk.cpp")
    patch_file(
        dsvk,
        "#include \"vk_util.h\"",
        "#include \"vk_util.h\"\n"
        "#ifdef __OHOS__\n"
        "#include <vulkan/vulkan_ohos.h>\n"
        "#endif",
        "DisplaySurfaceVk OHOS include",
    )
    patch_file(
        dsvk,
        "#ifdef _WIN32\n"
        "    const VkWin32SurfaceCreateInfoKHR surfaceCi = {\n"
        "        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,\n"
        "        .pNext = nullptr,\n"
        "        .flags = 0,\n"
        "        .hinstance = GetModuleHandle(nullptr),\n"
        "        .hwnd = window,\n"
        "    };\n"
        "    VK_CHECK(vk.vkCreateWin32SurfaceKHR(instance, &surfaceCi, nullptr, &surface));\n"
        "#else",
        "#ifdef _WIN32\n"
        "    const VkWin32SurfaceCreateInfoKHR surfaceCi = {\n"
        "        .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,\n"
        "        .pNext = nullptr,\n"
        "        .flags = 0,\n"
        "        .hinstance = GetModuleHandle(nullptr),\n"
        "        .hwnd = window,\n"
        "    };\n"
        "    VK_CHECK(vk.vkCreateWin32SurfaceKHR(instance, &surfaceCi, nullptr, &surface));\n"
        "#elif defined(__OHOS__)\n"
        "    auto createSurfaceOhos = reinterpret_cast<PFN_vkCreateSurfaceOHOS>(\n"
        "        vk.vkGetInstanceProcAddr(instance, \"vkCreateSurfaceOHOS\"));\n"
        "    if (!createSurfaceOhos) {\n"
        "        GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER)) << \"Missing vkCreateSurfaceOHOS\";\n"
        "    }\n"
        "    const VkSurfaceCreateInfoOHOS surfaceCi = {\n"
        "        .sType = static_cast<VkStructureType>(1000685000),\n"
        "        .pNext = nullptr,\n"
        "        .flags = 0,\n"
        "        .window = window,\n"
        "    };\n"
        "    VK_CHECK(createSurfaceOhos(instance, &surfaceCi, nullptr, &surface));\n"
        "#else",
        "DisplaySurfaceVk OHOS vkCreateSurfaceOHOS",
    )

    # 5. VkCommonOperations.cpp & SwapChainStateVk.cpp: enable VK_OHOS_surface instance extension
    vkops = os.path.join(gfx, "host/vulkan/VkCommonOperations.cpp")
    patch_file(
        vkops,
        "    std::vector<const char*> surfaceInstanceExtNames = {\n"
        "        VK_KHR_SURFACE_EXTENSION_NAME,\n"
        "    };",
        "    std::vector<const char*> surfaceInstanceExtNames = {\n"
        "        VK_KHR_SURFACE_EXTENSION_NAME,\n"
        "#ifdef __OHOS__\n"
        "        \"VK_OHOS_surface\",\n"
        "#endif\n"
        "    };",
        "VkCommonOperations OHOS surface ext",
    )
    patch_file(
        vkops,
        "    if (res != VK_SUCCESS) {\n"
        "        if (res == VK_ERROR_FORMAT_NOT_SUPPORTED) {\n"
        "            VERBOSE(\"Not Supported: %s %s %s %s\", string_VkFormat(info->format),",
        "    if (res != VK_SUCCESS) {\n"
        "        if (res == VK_ERROR_FORMAT_NOT_SUPPORTED) {\n"
        "            // Retry without VkPhysicalDeviceExternalImageFormatInfo: mobile/OHOS GPUs\n"
        "            // (e.g. Maleoon 916) support these formats natively for Vulkan ColorBuffers\n"
        "            // even when OPAQUE_FD external image export is unsupported.\n"
        "            VkImageFormatProperties plainProps = {};\n"
        "            VkResult plainRes = vk->vkGetPhysicalDeviceImageFormatProperties(\n"
        "                physdev, info->format, info->type, info->tiling, info->usageFlags,\n"
        "                info->createFlags, &plainProps);\n"
        "            if (plainRes == VK_SUCCESS) {\n"
        "                info->supported = true;\n"
        "                info->supportsExternalMemory = false;\n"
        "                info->requiresDedicatedAllocation = false;\n"
        "                info->imageFormatProps2 = {\n"
        "                    VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,\n"
        "                    nullptr,\n"
        "                    plainProps,\n"
        "                };\n"
        "                return true;\n"
        "            }\n"
        "            VERBOSE(\"Not Supported: %s %s %s %s\", string_VkFormat(info->format),",
        "VkCommonOperations non-external format fallback",
    )
    patch_file(
        vkops,
        "    emulation->mImageSupportInfo = getBasicImageSupportList();\n"
        "    for (size_t i = 0; i < emulation->mImageSupportInfo.size(); ++i) {\n"
        "        emulation->populateImageFormatExternalMemorySupportInfo(ivk, emulation->mPhysicalDevice,\n"
        "                                                                &emulation->mImageSupportInfo[i]);\n"
        "    }",
        "    emulation->mImageSupportInfo = getBasicImageSupportList();\n"
        "    bool anyImageSupportsExtMem = false;\n"
        "    for (size_t i = 0; i < emulation->mImageSupportInfo.size(); ++i) {\n"
        "        emulation->populateImageFormatExternalMemorySupportInfo(ivk, emulation->mPhysicalDevice,\n"
        "                                                                &emulation->mImageSupportInfo[i]);\n"
        "        if (emulation->mImageSupportInfo[i].supported &&\n"
        "            emulation->mImageSupportInfo[i].supportsExternalMemory) {\n"
        "            anyImageSupportsExtMem = true;\n"
        "        }\n"
        "    }\n"
        "    if (!anyImageSupportsExtMem) {\n"
        "        emulation->mDeviceInfo.supportsExternalMemoryExport = false;\n"
        "    }",
        "VkCommonOperations disable extmem export when images unsupported",
    )
    patch_file(
        vkops,
        "        bool allocRes = allocExternalMemory(vk, &infoPtr->memory, true /*actuallyExternal*/,\n"
        "                                            deviceAlignment, kNullopt, dedicatedImage);",
        "        bool allocRes = allocExternalMemory(\n"
        "            vk, &infoPtr->memory, mDeviceInfo.supportsExternalMemoryExport /*actuallyExternal*/,\n"
        "            deviceAlignment, kNullopt, dedicatedImage);",
        "VkCommonOperations respect supportsExternalMemoryExport in alloc",
    )
    scvk_h = os.path.join(gfx, "host/vulkan/SwapChainStateVk.h")
    patch_file(
        scvk_h,
        "    const static VkFormat k_vkFormat = VK_FORMAT_B8G8R8A8_UNORM;",
        "#ifdef __OHOS__\n"
        "    const static VkFormat k_vkFormat = VK_FORMAT_R8G8B8A8_UNORM;\n"
        "#else\n"
        "    const static VkFormat k_vkFormat = VK_FORMAT_B8G8R8A8_UNORM;\n"
        "#endif",
        "SwapChainStateVk.h OHOS RGBA8 swapchain format",
    )
    scvk = os.path.join(gfx, "host/vulkan/SwapChainStateVk.cpp")
    patch_file(
        scvk,
        "#ifdef VK_USE_PLATFORM_XCB_KHR\n"
        "            VK_KHR_XCB_SURFACE_EXTENSION_NAME,\n"
        "#endif\n"
        "    };",
        "#ifdef VK_USE_PLATFORM_XCB_KHR\n"
        "            VK_KHR_XCB_SURFACE_EXTENSION_NAME,\n"
        "#endif\n"
        "#ifdef __OHOS__\n"
        "            \"VK_OHOS_surface\",\n"
        "#endif\n"
        "    };",
        "SwapChainStateVk OHOS surface ext",
    )
    patch_file(
        scvk,
        "        VkImageViewCreateInfo imageViewCi = {\n"
        "            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,\n"
        "            .image = m_vkImages[i],\n"
        "            .viewType = VK_IMAGE_VIEW_TYPE_2D,\n"
        "            .format = k_vkFormat,",
        "        VkImageViewCreateInfo imageViewCi = {\n"
        "            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,\n"
        "            .image = m_vkImages[i],\n"
        "            .viewType = VK_IMAGE_VIEW_TYPE_2D,\n"
        "            .format = swapChainCi.imageFormat,",
        "SwapChainStateVk use chosen swapchain imageFormat for views",
    )
    patch_file(
        scvk,
        "    auto iSurfaceFormat =\n"
        "        std::find_if(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR& format) {\n"
        "            return format.format == k_vkFormat && format.colorSpace == k_vkColorSpace;\n"
        "        });\n"
        "    if (iSurfaceFormat == formats.end()) {\n"
        "        ERR(\"Failed to create swapchain: the format(%#\" PRIx64\n"
        "                                \") with color space(%#\" PRIx64 \") not supported.\",\n"
        "                                static_cast<uint64_t>(k_vkFormat),\n"
        "                                static_cast<uint64_t>(k_vkColorSpace));\n"
        "        return std::nullopt;\n"
        "    }",
        "    auto iSurfaceFormat =\n"
        "        std::find_if(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR& format) {\n"
        "            return format.format == k_vkFormat && format.colorSpace == k_vkColorSpace;\n"
        "        });\n"
        "    if (iSurfaceFormat == formats.end() && !formats.empty()) {\n"
        "        iSurfaceFormat = std::find_if(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR& f) {\n"
        "            return f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM;\n"
        "        });\n"
        "        if (iSurfaceFormat == formats.end()) iSurfaceFormat = formats.begin();\n"
        "    }\n"
        "    if (iSurfaceFormat == formats.end()) {\n"
        "        ERR(\"Failed to create swapchain: no supported surface formats.\");\n"
        "        return std::nullopt;\n"
        "    }",
        "SwapChainStateVk surface format fallback",
    )
    patch_file(
        scvk,
        "    VkFormatProperties formatProperties = {};\n"
        "    vk.vkGetPhysicalDeviceFormatProperties(physicalDevice, k_vkFormat, &formatProperties);",
        "    VkFormatProperties formatProperties = {};\n"
        "    vk.vkGetPhysicalDeviceFormatProperties(physicalDevice, iSurfaceFormat->format, &formatProperties);",
        "SwapChainStateVk check chosen format properties",
    )
    patch_file(
        scvk,
        "        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,",
        "        .compositeAlpha = (surfaceCaps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)\n"
        "                              ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR\n"
        "                              : ((surfaceCaps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)\n"
        "                                     ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR\n"
        "                                     : VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR),",
        "SwapChainStateVk OHOS compositeAlpha fallback",
    )
    patch_file(
        scvk,
        "    uint32_t imageCount = surfaceCaps.minImageCount + 1;\n"
        "    if (surfaceCaps.maxImageCount != 0 && surfaceCaps.maxImageCount < imageCount) {\n"
        "        imageCount = surfaceCaps.maxImageCount;\n"
        "    }",
        "#ifdef __OHOS__\n"
        "    // OHOS XComponent NativeWindow BufferQueue has 3 slots by default;\n"
        "    // requesting 4 triggers VulkanSwapchainLayer RequestBuffer[3] timeout (40601000).\n"
        "    uint32_t imageCount = surfaceCaps.minImageCount;\n"
        "    if (imageCount < 2) imageCount = 2;\n"
        "    if (imageCount > 3) imageCount = 3;\n"
        "#else\n"
        "    uint32_t imageCount = surfaceCaps.minImageCount + 1;\n"
        "#endif\n"
        "    if (surfaceCaps.maxImageCount != 0 && surfaceCaps.maxImageCount < imageCount) {\n"
        "        imageCount = surfaceCaps.maxImageCount;\n"
        "    }",
        "SwapChainStateVk OHOS clamp swapchain imageCount <= 3",
    )

    # 6. FrameBuffer.cpp: when using Vulkan native swapchain without GL/Vk external-memory interop
    #    (e.g. Maleoon 916), GL-composited SurfaceFlinger frames must be marked dirty so
    #    borrowColorBufferForDisplay -> invalidateColorBufferForVk syncs GL -> Vk before present.
    fb_cpp = os.path.join(gfx, "host/FrameBuffer.cpp")
    patch_file(
        fb_cpp,
        "bool FrameBuffer::post(HandleType p_colorbuffer, bool needLockAndBind) {\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (m_features.GuestVulkanOnly.enabled) {\n"
        "        flushColorBufferFromGl(p_colorbuffer);\n"
        "    }\n"
        "#endif",
        "bool FrameBuffer::post(HandleType p_colorbuffer, bool needLockAndBind) {\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (m_features.GuestVulkanOnly.enabled || m_useVulkanComposition) {\n"
        "        flushColorBufferFromGl(p_colorbuffer);\n"
        "    }\n"
        "#endif",
        "FrameBuffer::post flushColorBufferFromGl for Vulkan composition",
    )
    patch_file(
        fb_cpp,
        "void FrameBuffer::postWithCallback(HandleType p_colorbuffer, Post::CompletionCallback callback,\n"
        "                                   bool needLockAndBind) {\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (m_features.GuestVulkanOnly.enabled) {\n"
        "        flushColorBufferFromGl(p_colorbuffer);\n"
        "    }\n"
        "#endif",
        "void FrameBuffer::postWithCallback(HandleType p_colorbuffer, Post::CompletionCallback callback,\n"
        "                                   bool needLockAndBind) {\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (m_features.GuestVulkanOnly.enabled || m_useVulkanComposition) {\n"
        "        flushColorBufferFromGl(p_colorbuffer);\n"
        "    }\n"
        "#endif",
        "FrameBuffer::postWithCallback flushColorBufferFromGl for Vulkan composition",
    )
    patch_file(
        fb_cpp,
        "                if (m_lastPostedColorBuffer) {\n"
        "                    GL_LOG(\"setupSubwindow: draw last posted cb\");\n"
        "                    postImpl(m_lastPostedColorBuffer,\n"
        "                        [](std::shared_future<void> waitForGpu) {}, false);\n"
        "                } else {\n"
        "                    Post clearCmd;\n"
        "                    clearCmd.cmd = PostCmd::Clear;\n"
        "                    sendPostWorkerCmd(std::move(clearCmd));\n"
        "                }\n"
        "            }\n"
        "            m_windowContentFullWidth = fbw;",
        "                if (m_lastPostedColorBuffer) {\n"
        "                    GL_LOG(\"setupSubwindow: draw last posted cb\");\n"
        "                    postImpl(m_lastPostedColorBuffer,\n"
        "                        [](std::shared_future<void> waitForGpu) {}, false);\n"
        "                } else {\n"
        "                    Post clearCmd;\n"
        "                    clearCmd.cmd = PostCmd::Clear;\n"
        "                    sendPostWorkerCmd(std::move(clearCmd));\n"
        "                }\n"
        "            } else if (m_lastPostedColorBuffer) {\n"
        "                // Redraw the last committed frame immediately when re-attaching a\n"
        "                // Vulkan swapchain (e.g. reopening the Classic Emulator window while\n"
        "                // Android is idle) so the window does not stay black until next input.\n"
        "                GL_LOG(\"setupSubwindow: draw last posted cb (vk)\");\n"
        "                postImpl(m_lastPostedColorBuffer,\n"
        "                    [](std::shared_future<void> waitForGpu) {}, false);\n"
        "            }\n"
        "            m_windowContentFullWidth = fbw;",
        "FrameBuffer::setupSubWindow redraw last posted cb on Vulkan swapchain attach",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::repost(bool needLockAndBind) {\n"
        "    GL_LOG(\"Reposting framebuffer.\");\n"
        "    if (m_displayVk) {\n"
        "        setGuestPostedAFrame();\n"
        "        return true;\n"
        "    }\n"
        "    if (m_lastPostedColorBuffer && sInitialized.load(std::memory_order_relaxed)) {",
        "bool FrameBuffer::repost(bool needLockAndBind) {\n"
        "    GL_LOG(\"Reposting framebuffer.\");\n"
        "    if (!m_subWin || !m_displayVisible.load(std::memory_order_acquire)) {\n"
        "        return false;\n"
        "    }\n"
        "    if (m_lastPostedColorBuffer && sInitialized.load(std::memory_order_relaxed)) {",
        "FrameBuffer::repost present last posted cb in Vulkan mode too",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::removeSubWindow() {\n"
        "    if (!m_useSubWindow) {\n"
        "        ERR(\"Cannot remove native sub-window in this configuration\");\n"
        "        return false;\n"
        "    }\n"
        "    AutoLock lock(sGlobals()->lock);\n"
        "    sInitialized.store(false, std::memory_order_relaxed);\n"
        "    sGlobals()->condVar.broadcastAndUnlock(&lock);",
        "bool FrameBuffer::removeSubWindow() {\n"
        "    if (!m_useSubWindow) {\n"
        "        ERR(\"Cannot remove native sub-window in this configuration\");\n"
        "        return false;\n"
        "    }\n"
        "    // Keep sInitialized=true when detaching slot-0 subwindow so multi-window\n"
        "    // secondary displays and shutdown RenderThread teardown never deadlock in\n"
        "    // FrameBuffer::waitUntilInitialized().",
        "FrameBuffer::removeSubWindow keep sInitialized=true to avoid Stop/multi-window deadlock",
    )
    fb_h = os.path.join(gfx, "host/FrameBuffer.h")
    patch_file(
        fb_h,
        "    void setShuttingDown() { m_shuttingDown = true; }",
        "    void setShuttingDown();",
        "FrameBuffer::setShuttingDown declare out-of-line",
    )
    patch_file(
        fb_cpp,
        "void FrameBuffer::waitUntilInitialized() {",
        "void FrameBuffer::setShuttingDown() {\n"
        "    m_shuttingDown = true;\n"
        "    AutoLock lock(sGlobals()->lock);\n"
        "    sInitialized.store(true, std::memory_order_release);\n"
        "    sGlobals()->condVar.broadcastAndUnlock(&lock);\n"
        "}\n\n"
        "void FrameBuffer::waitUntilInitialized() {",
        "FrameBuffer::setShuttingDown wake waitUntilInitialized waiters",
    )

    # 7. VkDecoderGlobalState.cpp: fallback for vkGetPhysicalDeviceImageFormatProperties2 when
    #    host GPU (Maleoon 916) does not support OPAQUE_FD external image queries, so Android
    #    SkiaVK (libhwui) AHardwareBuffer image format queries succeed cleanly.
    vkdgs = os.path.join(gfx, "host/vulkan/VkDecoderGlobalState.cpp")
    patch_file(
        vkdgs,
        "        if (res != VK_SUCCESS) {\n"
        "            return res;\n"
        "        }\n\n"
        "        VkExternalImageFormatProperties* extImageFormatProps =\n"
        "            vk_find_struct<VkExternalImageFormatProperties>(pImageFormatProperties);\n\n"
        "        // Only allow dedicated allocations for external images.\n"
        "        if (extImageFormatInfo && extImageFormatProps) {\n"
        "            extImageFormatProps->externalMemoryProperties.externalMemoryFeatures |=\n"
        "                VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT;\n"
        "        }",
        "        VkExternalImageFormatProperties* extImageFormatProps =\n"
        "            vk_find_struct<VkExternalImageFormatProperties>(pImageFormatProperties);\n"
        "        if (res == VK_ERROR_FORMAT_NOT_SUPPORTED && extImageFormatInfo) {\n"
        "            VkResult plainRes = vk->vkGetPhysicalDeviceImageFormatProperties(\n"
        "                physicalDevice, pImageFormatInfo->format, pImageFormatInfo->type,\n"
        "                pImageFormatInfo->tiling, pImageFormatInfo->usage, pImageFormatInfo->flags,\n"
        "                &pImageFormatProperties->imageFormatProperties);\n"
        "            if (plainRes == VK_SUCCESS) {\n"
        "                res = VK_SUCCESS;\n"
        "                if (extImageFormatProps) {\n"
        "                    const auto defHandleType = m_vkEmulation->getDefaultExternalMemoryHandleType();\n"
        "                    extImageFormatProps->externalMemoryProperties.externalMemoryFeatures =\n"
        "                        VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT |\n"
        "                        VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT |\n"
        "                        VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;\n"
        "                    extImageFormatProps->externalMemoryProperties.exportFromImportedHandleTypes =\n"
        "                        defHandleType;\n"
        "                    extImageFormatProps->externalMemoryProperties.compatibleHandleTypes =\n"
        "                        defHandleType;\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        if (res != VK_SUCCESS) {\n"
        "            return res;\n"
        "        }\n\n"
        "        // Only allow dedicated allocations for external images.\n"
        "        if (extImageFormatInfo && extImageFormatProps) {\n"
        "            extImageFormatProps->externalMemoryProperties.externalMemoryFeatures |=\n"
        "                VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT;\n"
        "        }",
        "VkDecoderGlobalState non-external fallback for GetPhysicalDeviceImageFormatProperties2",
    )

    # 8. TextureDraw.cpp: log shader compile errors via ERR() so they appear in hilog
    texdraw = os.path.join(gfx, "host/gl/TextureDraw.cpp")
    patch_file(
        texdraw,
        "        fprintf(stderr, \"%s: TextureDraw shader compile failed.\\n\", __func__);\n"
        "        s_gles2.glGetShaderInfoLog(shader, infoLogLength, 0, &infoLog[0]);\n"
        "        fprintf(stderr, \"%s: Info log:\\n%s\\n\", __func__,\n"
        "                infoLog.c_str());",
        "        s_gles2.glGetShaderInfoLog(shader, infoLogLength, 0, &infoLog[0]);\n"
        "        ERR(\"%s: TextureDraw shader compile failed: %s\", __func__, infoLog.c_str());",
        "TextureDraw log shader compile error via ERR",
    )

    # 9. EglOsApi_egl.cpp: log swapBuffers failure via ERR()
    patch_file(
        egl_api,
        "void EglOsEglDisplay::swapBuffers(Surface* surface) {\n"
        "    D(\"%s\\n\", __FUNCTION__);\n"
        "    EglOsEglSurface* sfc = (EglOsEglSurface*)surface;\n"
        "    mDispatcher.eglSwapBuffers(mDisplay, sfc->getHndl());\n"
        "}",
        "void EglOsEglDisplay::swapBuffers(Surface* surface) {\n"
        "    D(\"%s\\n\", __FUNCTION__);\n"
        "    EglOsEglSurface* sfc = (EglOsEglSurface*)surface;\n"
        "    if (!mDispatcher.eglSwapBuffers(mDisplay, sfc->getHndl())) {\n"
        "        static int sSwapErrs = 0;\n"
        "        if (sSwapErrs++ < 5) {\n"
        "            fprintf(stderr, \"EglOsEglDisplay::swapBuffers failed err=0x%x\\n\", mDispatcher.eglGetError());\n"
        "        }\n"
        "    }\n"
        "}",
        "EglOsApi_egl log swapBuffers failure",
    )

    # 10. GLESVersionDetector.cpp: OHOS host uses native OpenGL ES 3.2 (egl2egl), NEVER Desktop GL Core Profile.
    #     Enabling Core Profile causes glestranslator to emit '#version 330 core' shaders which Maleoon 916
    #     GLES 3.2 rejects ("Language version '330' unknown, only supports up to '320 es'"), breaking all blits!
    gles_ver = os.path.join(gfx, "host/gl/GLESVersionDetector.cpp")
    patch_file(
        gles_ver,
        "bool shouldEnableCoreProfile() {\n"
        "    int dispatchMaj, dispatchMin;\n\n"
        "    emugl::getGlesVersion(&dispatchMaj, &dispatchMin);\n"
        "    return emugl::getRenderer() == SELECTED_RENDERER_HOST &&\n"
        "           dispatchMaj > 2;\n"
        "}",
        "bool shouldEnableCoreProfile() {\n"
        "#ifdef __OHOS__\n"
        "    return false;\n"
        "#else\n"
        "    int dispatchMaj, dispatchMin;\n\n"
        "    emugl::getGlesVersion(&dispatchMaj, &dispatchMin);\n"
        "    return emugl::getRenderer() == SELECTED_RENDERER_HOST &&\n"
        "           dispatchMaj > 2;\n"
        "#endif\n"
        "}",
        "GLESVersionDetector OHOS disable desktop GL Core Profile",
    )

    # 11. OH_NativeBuffer zero-copy Vulkan + GL interop on HarmonyOS Maleoon 916:
    #     Maleoon 916 implements external VkImage memory via VK_OHOS_external_memory (OH_NativeBuffer)
    #     rather than OPAQUE_FD, and imports OH_NativeBuffer into EGL via EGL_NATIVE_BUFFER_OHOS (0x34E1).
    vk_sid = os.path.join(gfx, "host/vulkan/cereal/common/vk_struct_id.h")
    patch_file(
        vk_sid,
        "#include <vulkan/vulkan.h>\n"
        "#include <vulkan/vulkan_core.h>",
        "#include <vulkan/vulkan.h>\n"
        "#include <vulkan/vulkan_core.h>\n"
        "#ifdef __OHOS__\n"
        "#include <vulkan/vulkan_ohos.h>\n"
        "#include <native_buffer/native_buffer.h>\n"
        "static constexpr VkStructureType kVkStNativeBufferPropsOhos = static_cast<VkStructureType>(1000452001);\n"
        "static constexpr VkStructureType kVkStImportNativeBufferOhos = static_cast<VkStructureType>(1000452003);\n"
        "static constexpr VkStructureType kVkStMemGetNativeBufferOhos = static_cast<VkStructureType>(1000452004);\n"
        "static constexpr VkExternalMemoryHandleTypeFlagBits kVkExtMemHandleOhosNativeBuffer =\n"
        "    static_cast<VkExternalMemoryHandleTypeFlagBits>(0x00008000);\n"
        "#endif",
        "vk_struct_id.h OHOS vulkan_ohos constants",
    )
    patch_file(
        vk_sid,
        "#if defined(VK_USE_PLATFORM_SCREEN_QNX)\n"
        "REGISTER_VK_STRUCT_ID(VkPhysicalDeviceExternalMemoryScreenBufferFeaturesQNX,\n"
        "                      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_SCREEN_BUFFER_FEATURES_QNX);\n"
        "REGISTER_VK_STRUCT_ID(VkImportScreenBufferInfoQNX, VK_STRUCTURE_TYPE_IMPORT_SCREEN_BUFFER_INFO_QNX);\n"
        "#endif",
        "#if defined(VK_USE_PLATFORM_SCREEN_QNX)\n"
        "REGISTER_VK_STRUCT_ID(VkPhysicalDeviceExternalMemoryScreenBufferFeaturesQNX,\n"
        "                      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_SCREEN_BUFFER_FEATURES_QNX);\n"
        "REGISTER_VK_STRUCT_ID(VkImportScreenBufferInfoQNX, VK_STRUCTURE_TYPE_IMPORT_SCREEN_BUFFER_INFO_QNX);\n"
        "#endif\n"
        "#ifdef __OHOS__\n"
        "REGISTER_VK_STRUCT_ID(VkImportNativeBufferInfoOHOS, kVkStImportNativeBufferOhos);\n"
        "#endif",
        "vk_struct_id.h register VkImportNativeBufferInfoOHOS",
    )

    vkops_h = os.path.join(gfx, "host/vulkan/VkCommonOperations.h")
    patch_file(
        vkops_h,
        "#ifdef __APPLE__\n"
        "        // This is used as an external handle when MoltenVK is enabled\n"
        "        MTLResource_id externalMetalHandle = nullptr;\n"
        "#endif",
        "#ifdef __APPLE__\n"
        "        // This is used as an external handle when MoltenVK is enabled\n"
        "        MTLResource_id externalMetalHandle = nullptr;\n"
        "#endif\n"
        "#ifdef __OHOS__\n"
        "        struct OH_NativeBuffer* externalOhosNativeBuffer = nullptr;\n"
        "#endif",
        "VkCommonOperations.h ExternalMemoryInfo OH_NativeBuffer",
    )
    patch_file(
        vkops_h,
        "#ifdef __APPLE__\n"
        "    MTLResource_id getColorBufferMetalMemoryHandle(uint32_t colorBufferHandle);\n"
        "    VkImage getColorBufferVkImage(uint32_t colorBufferHandle);\n"
        "#endif",
        "#ifdef __APPLE__\n"
        "    MTLResource_id getColorBufferMetalMemoryHandle(uint32_t colorBufferHandle);\n"
        "    VkImage getColorBufferVkImage(uint32_t colorBufferHandle);\n"
        "#endif\n"
        "#ifdef __OHOS__\n"
        "    struct OH_NativeBuffer* getColorBufferOhosNativeBuffer(uint32_t colorBufferHandle);\n"
        "    void setColorBufferGlExported(uint32_t colorBufferHandle);\n"
        "    void setColorBufferPendingQsri(uint32_t colorBufferHandle, CancelableFuture readyFuture);\n"
        "    void waitColorBufferPendingQsri(uint32_t colorBufferHandle);\n"
        "#endif",
        "VkCommonOperations.h getColorBufferOhosNativeBuffer decl",
    )
    patch_file(
        vkops_h,
        "    std::unordered_map<uint32_t, ColorBufferInfo> mColorBuffers GUARDED_BY(mMutex);",
        "    std::unordered_map<uint32_t, ColorBufferInfo> mColorBuffers GUARDED_BY(mMutex);\n"
        "#ifdef __OHOS__\n"
        "    std::mutex mPendingQsriMutex;\n"
        "    std::unordered_map<uint32_t, CancelableFuture> mPendingQsri;\n"
        "#endif",
        "VkCommonOperations.h mPendingQsri map",
    )

    patch_file(
        vkops,
        "#include <vulkan/vk_enum_string_helper.h>",
        "#include <vulkan/vk_enum_string_helper.h>\n"
        "#ifdef __OHOS__\n"
        "#include <vulkan/vulkan_ohos.h>\n"
        "#include <native_buffer/native_buffer.h>\n"
        "#include <chrono>\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif",
        "VkCommonOperations.cpp OHOS headers",
    )
    patch_file(
        vkops,
        "#if defined(__QNX__)\n"
        "    // TODO(aruby@blackberry.com): Use (DMABUF|OPAQUE_FD) on QNX, when screen_buffer not supported?\n"
        "    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_SCREEN_BUFFER_BIT_QNX;\n"
        "#endif\n\n"
        "    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;",
        "#if defined(__QNX__)\n"
        "    // TODO(aruby@blackberry.com): Use (DMABUF|OPAQUE_FD) on QNX, when screen_buffer not supported?\n"
        "    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_SCREEN_BUFFER_BIT_QNX;\n"
        "#endif\n"
        "#if defined(__OHOS__)\n"
        "    return kVkExtMemHandleOhosNativeBuffer;\n"
        "#endif\n\n"
        "    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;",
        "VkCommonOperations.cpp OHOS default external memory handle type",
    )
    patch_file(
        vkops,
        "#elif defined(__APPLE__)\n"
        "        // VK_EXT_metal_objects will be added if host MoltenVK is enabled,\n"
        "        // otherwise VK_KHR_external_memory_fd will be used\n"
        "#else\n"
        "        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "#endif",
        "#elif defined(__APPLE__)\n"
        "        // VK_EXT_metal_objects will be added if host MoltenVK is enabled,\n"
        "        // otherwise VK_KHR_external_memory_fd will be used\n"
        "#elif defined(__OHOS__)\n"
        "        VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME,\n"
        "        VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,\n"
        "        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "#else\n"
        "        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "#endif",
        "VkCommonOperations.cpp OHOS external memory device extensions",
    )
    patch_file(
        vkops,
        "    if (mDeviceInfo.supportsExternalMemoryExport && actuallyExternal) {\n"
        "#ifdef __APPLE__\n"
        "        if (mInstanceSupportsMoltenVK) {\n"
        "            // Change handle type for metal resources\n"
        "            exportAi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT;\n"
        "        }\n"
        "#endif\n"
        "        if (mDeviceInfo.supportsDmaBuf) {\n"
        "            exportAi.handleTypes |= VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;\n"
        "        }\n\n"
        "        vk_append_struct(&allocInfoChain, &exportAi);\n"
        "    }",
        "    const bool doExternalExport = mDeviceInfo.supportsExternalMemoryExport && actuallyExternal\n"
        "#ifdef __OHOS__\n"
        "        && imageForDedicatedAllocation.hasValue()\n"
        "#endif\n"
        "        ;\n"
        "    if (doExternalExport) {\n"
        "#ifdef __APPLE__\n"
        "        if (mInstanceSupportsMoltenVK) {\n"
        "            // Change handle type for metal resources\n"
        "            exportAi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT;\n"
        "        }\n"
        "#endif\n"
        "        if (mDeviceInfo.supportsDmaBuf) {\n"
        "            exportAi.handleTypes |= VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;\n"
        "        }\n\n"
        "        vk_append_struct(&allocInfoChain, &exportAi);\n"
        "    }",
        "VkCommonOperations.cpp OHOS export only dedicated VkImage as OH_NativeBuffer",
    )
    patch_file(
        vkops,
        "    if (!mDeviceInfo.supportsExternalMemoryExport || !actuallyExternal) {\n"
        "        return true;\n"
        "    }",
        "    if (!doExternalExport) {\n"
        "        return true;\n"
        "    }",
        "VkCommonOperations.cpp OHOS honor doExternalExport",
    )
    patch_file(
        vkops,
        "    bool opaqueFd = true;\n"
        "#if defined(__APPLE__)\n"
        "    if (mInstanceSupportsMoltenVK) {\n"
        "        opaqueFd = false;\n"
        "        info->externalMetalHandle = getMtlResourceFromVkDeviceMemory(vk, info->memory);\n"
        "        validHandle = (nullptr != info->externalMetalHandle);\n"
        "        if (validHandle) {\n"
        "            CFRetain(info->externalMetalHandle);\n"
        "            exportRes = VK_SUCCESS;\n"
        "        } else {\n"
        "            exportRes = VK_ERROR_INVALID_EXTERNAL_HANDLE;\n"
        "        }\n"
        "    }\n"
        "#endif",
        "    bool opaqueFd = true;\n"
        "#if defined(__APPLE__)\n"
        "    if (mInstanceSupportsMoltenVK) {\n"
        "        opaqueFd = false;\n"
        "        info->externalMetalHandle = getMtlResourceFromVkDeviceMemory(vk, info->memory);\n"
        "        validHandle = (nullptr != info->externalMetalHandle);\n"
        "        if (validHandle) {\n"
        "            CFRetain(info->externalMetalHandle);\n"
        "            exportRes = VK_SUCCESS;\n"
        "        } else {\n"
        "            exportRes = VK_ERROR_INVALID_EXTERNAL_HANDLE;\n"
        "        }\n"
        "    }\n"
        "#elif defined(__OHOS__)\n"
        "    if (imageForDedicatedAllocation.hasValue()) {\n"
        "        opaqueFd = false;\n"
        "        auto fnGetNB = reinterpret_cast<PFN_vkGetMemoryNativeBufferOHOS>(\n"
        "            vk->vkGetDeviceProcAddr(mDevice, \"vkGetMemoryNativeBufferOHOS\"));\n"
        "        if (fnGetNB) {\n"
        "            VkMemoryGetNativeBufferInfoOHOS getNbInfo = {\n"
        "                kVkStMemGetNativeBufferOhos,\n"
        "                nullptr,\n"
        "                info->memory,\n"
        "            };\n"
        "            OH_NativeBuffer* nb = nullptr;\n"
        "            exportRes = fnGetNB(mDevice, &getNbInfo, &nb);\n"
        "            if (exportRes == VK_SUCCESS && nb != nullptr) {\n"
        "                info->externalOhosNativeBuffer = nb;\n"
        "                validHandle = true;\n"
        "                auto fnGetProps = reinterpret_cast<PFN_vkGetNativeBufferPropertiesOHOS>(\n"
        "                    vk->vkGetDeviceProcAddr(mDevice, \"vkGetNativeBufferPropertiesOHOS\"));\n"
        "                if (fnGetProps) {\n"
        "                    VkNativeBufferPropertiesOHOS nbProps = {kVkStNativeBufferPropsOhos, nullptr, 0, 0};\n"
        "                    if (fnGetProps(mDevice, nb, &nbProps) == VK_SUCCESS && nbProps.allocationSize > 0) {\n"
        "                        info->size = nbProps.allocationSize;\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "        } else {\n"
        "            exportRes = VK_ERROR_EXTENSION_NOT_PRESENT;\n"
        "        }\n"
        "    }\n"
        "#endif",
        "VkCommonOperations.cpp OHOS vkGetMemoryNativeBufferOHOS export",
    )
    patch_file(
        vkops,
        "#if defined(__APPLE__)\n"
        "    if (info->externalMetalHandle) {\n"
        "        CFRelease(info->externalMetalHandle);\n"
        "    }\n"
        "#endif",
        "#if defined(__APPLE__)\n"
        "    if (info->externalMetalHandle) {\n"
        "        CFRelease(info->externalMetalHandle);\n"
        "    }\n"
        "#elif defined(__OHOS__)\n"
        "    if (info->externalOhosNativeBuffer) {\n"
        "        OH_NativeBuffer_Unreference(info->externalOhosNativeBuffer);\n"
        "        info->externalOhosNativeBuffer = nullptr;\n"
        "    }\n"
        "#endif",
        "VkCommonOperations.cpp OHOS release OH_NativeBuffer in freeExternalMemoryLocked",
    )
    patch_file(
        vkops,
        "#elif defined(__APPLE__)\n"
        "    VkImportMemoryMetalHandleInfoEXT importInfoMetalInfo = {\n"
        "        VK_STRUCTURE_TYPE_IMPORT_MEMORY_METAL_HANDLE_INFO_EXT, dedicatedAllocInfoPtr,\n"
        "        VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT, nullptr};\n"
        "    if (mInstanceSupportsMoltenVK) {\n"
        "        importInfoMetalInfo.handle = info->externalMetalHandle;\n"
        "        importInfoPtr = &importInfoMetalInfo;\n"
        "    }\n"
        "#endif",
        "#elif defined(__APPLE__)\n"
        "    VkImportMemoryMetalHandleInfoEXT importInfoMetalInfo = {\n"
        "        VK_STRUCTURE_TYPE_IMPORT_MEMORY_METAL_HANDLE_INFO_EXT, dedicatedAllocInfoPtr,\n"
        "        VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT, nullptr};\n"
        "    if (mInstanceSupportsMoltenVK) {\n"
        "        importInfoMetalInfo.handle = info->externalMetalHandle;\n"
        "        importInfoPtr = &importInfoMetalInfo;\n"
        "    }\n"
        "#elif defined(__OHOS__)\n"
        "    VkImportNativeBufferInfoOHOS importOhosNb = {\n"
        "        kVkStImportNativeBufferOhos, dedicatedAllocInfoPtr, info->externalOhosNativeBuffer};\n"
        "    VkDeviceSize ohosAllocSize = info->size;\n"
        "    uint32_t ohosTypeIdx = info->typeIndex;\n"
        "    if (info->externalOhosNativeBuffer) {\n"
        "        importInfoPtr = &importOhosNb;\n"
        "        auto fnGetProps = reinterpret_cast<PFN_vkGetNativeBufferPropertiesOHOS>(\n"
        "            vk->vkGetDeviceProcAddr(targetDevice, \"vkGetNativeBufferPropertiesOHOS\"));\n"
        "        if (fnGetProps) {\n"
        "            VkNativeBufferPropertiesOHOS nbProps = {kVkStNativeBufferPropsOhos, nullptr, 0, 0};\n"
        "            if (fnGetProps(targetDevice, info->externalOhosNativeBuffer, &nbProps) == VK_SUCCESS) {\n"
        "                ohosAllocSize = nbProps.allocationSize;\n"
        "                for (uint32_t i = 0; i < 32; ++i) {\n"
        "                    if (nbProps.memoryTypeBits & (1u << i)) {\n"
        "                        ohosTypeIdx = i;\n"
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "#endif",
        "VkCommonOperations.cpp OHOS importExternalMemory via OH_NativeBuffer",
    )
    patch_file(
        vkops,
        "    VkMemoryAllocateInfo allocInfo = {\n"
        "        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,\n"
        "        importInfoPtr,\n"
        "        info->size,\n"
        "        info->typeIndex,\n"
        "    };",
        "    VkMemoryAllocateInfo allocInfo = {\n"
        "        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,\n"
        "        importInfoPtr,\n"
        "#ifdef __OHOS__\n"
        "        ohosAllocSize,\n"
        "        ohosTypeIdx,\n"
        "#else\n"
        "        info->size,\n"
        "        info->typeIndex,\n"
        "#endif\n"
        "    };",
        "VkCommonOperations.cpp OHOS use queried NB size and typeIndex in importExternalMemory",
    )
    patch_file(
        vkops,
        "    Optional<VkImage> dedicatedImage = useDedicated ? Optional<VkImage>(infoPtr->image) : kNullopt;",
        "#ifdef __OHOS__\n"
        "    if (mDeviceInfo.supportsExternalMemoryExport) {\n"
        "        useDedicated = true;\n"
        "    }\n"
        "#endif\n"
        "    Optional<VkImage> dedicatedImage = useDedicated ? Optional<VkImage>(infoPtr->image) : kNullopt;",
        "VkCommonOperations.cpp OHOS force dedicatedImage for OH_NativeBuffer ColorBuffers",
    )
    patch_file(
        vkops,
        "#endif  // __APPLE__\n\n"
        "bool VkEmulation::setColorBufferVulkanMode",
        "#endif  // __APPLE__\n\n"
        "#ifdef __OHOS__\n"
        "struct OH_NativeBuffer* VkEmulation::getColorBufferOhosNativeBuffer(uint32_t colorBuffer) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    auto infoPtr = android::base::find(mColorBuffers, colorBuffer);\n"
        "    if (!infoPtr) return nullptr;\n"
        "    return infoPtr->memory.externalOhosNativeBuffer;\n"
        "}\n\n"
        "void VkEmulation::setColorBufferGlExported(uint32_t colorBuffer) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    auto infoPtr = android::base::find(mColorBuffers, colorBuffer);\n"
        "    if (infoPtr) {\n"
        "        infoPtr->glExported = true;\n"
        "    }\n"
        "}\n\n"
        "void VkEmulation::setColorBufferPendingQsri(uint32_t colorBuffer, CancelableFuture readyFuture) {\n"
        "    std::lock_guard<std::mutex> lock(mPendingQsriMutex);\n"
        "    mPendingQsri[colorBuffer] = std::move(readyFuture);\n"
        "}\n\n"
        "void VkEmulation::waitColorBufferPendingQsri(uint32_t colorBuffer) {\n"
        "    CancelableFuture fut;\n"
        "    {\n"
        "        std::lock_guard<std::mutex> lock(mPendingQsriMutex);\n"
        "        auto it = mPendingQsri.find(colorBuffer);\n"
        "        if (it == mPendingQsri.end()) return;\n"
        "        fut = it->second;\n"
        "        mPendingQsri.erase(it);\n"
        "    }\n"
        "    if (fut.valid()) {\n"
        "        svbox_hang::StageScope ohosQsriStage(\"wait:pendingQsri\");\n"
        "        if (fut.wait_for(std::chrono::milliseconds(1000)) != std::future_status::ready) {\n"
        "            ERR(\"waitColorBufferPendingQsri(cb=%u): timed out after 1000ms; recovering\", colorBuffer);\n"
        "        }\n"
        "    }\n"
        "}\n"
        "#endif  // __OHOS__\n\n"
        "bool VkEmulation::setColorBufferVulkanMode",
        "VkCommonOperations.cpp define getColorBufferOhosNativeBuffer",
    )

    # 12. VkDecoderGlobalState.cpp: enable VK_OHOS_external_memory on guest VkDevices,
    #     import OH_NativeBuffer without double-remapping host memoryTypeIndex, and allow re-init.
    patch_file(
        vkdgs,
        "void VkDecoderGlobalState::initialize(VkEmulation* emulation) {\n"
        "    if (sGlobalDecoderState) {\n"
        "        GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER))\n"
        "            << \"Attempted to re-initialize VkDecoderGlobalState.\";\n"
        "    }\n"
        "    sGlobalDecoderState = new VkDecoderGlobalState(emulation);\n"
        "}",
        "void VkDecoderGlobalState::initialize(VkEmulation* emulation) {\n"
        "    if (sGlobalDecoderState) {\n"
        "        reset();\n"
        "    }\n"
        "    sGlobalDecoderState = new VkDecoderGlobalState(emulation);\n"
        "}",
        "VkDecoderGlobalState allow clean re-initialize on live GPU mode switch",
    )
    patch_file(
        vkdgs,
        "#elif __unix__\n"
        "            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "            VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,\n"
        "#endif",
        "#elif defined(__OHOS__)\n"
        "            VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME,\n"
        "            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "            VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,\n"
        "#elif __unix__\n"
        "            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,\n"
        "            VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,\n"
        "#endif",
        "VkDecoderGlobalState enable VK_OHOS_external_memory on guest VkDevice",
    )
    patch_file(
        vkdgs,
        "#elif defined(__APPLE__)\n"
        "        VkImportMemoryMetalHandleInfoEXT importInfoMetalHandle = {\n"
        "            VK_STRUCTURE_TYPE_IMPORT_MEMORY_METAL_HANDLE_INFO_EXT,\n"
        "            0,\n"
        "            VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT,\n"
        "            nullptr,\n"
        "        };\n"
        "#endif",
        "#elif defined(__APPLE__)\n"
        "        VkImportMemoryMetalHandleInfoEXT importInfoMetalHandle = {\n"
        "            VK_STRUCTURE_TYPE_IMPORT_MEMORY_METAL_HANDLE_INFO_EXT,\n"
        "            0,\n"
        "            VK_EXTERNAL_MEMORY_HANDLE_TYPE_MTLHEAP_BIT_EXT,\n"
        "            nullptr,\n"
        "        };\n"
        "#elif defined(__OHOS__)\n"
        "        VkImportNativeBufferInfoOHOS importOhosNbInfo = {\n"
        "            kVkStImportNativeBufferOhos,\n"
        "            nullptr,\n"
        "            nullptr,\n"
        "        };\n"
        "        bool ohosImportedNb = false;\n"
        "        uint32_t ohosHostMemTypeIdx = 0;\n"
        "#endif",
        "VkDecoderGlobalState declare importOhosNbInfo",
    )
    patch_file(
        vkdgs,
        "                if (opaqueFd && m_vkEmulation->supportsExternalMemoryImport()) {",
        "#if defined(__OHOS__)\n"
        "                {\n"
        "                    OH_NativeBuffer* nb =\n"
        "                        m_vkEmulation->getColorBufferOhosNativeBuffer(importCbInfoPtr->colorBuffer);\n"
        "                    if (!nb) {\n"
        "                        ERR(\"OHOS ColorBuffer %u has no OH_NativeBuffer backing\",\n"
        "                            importCbInfoPtr->colorBuffer);\n"
        "                        return VK_ERROR_OUT_OF_DEVICE_MEMORY;\n"
        "                    }\n"
        "                    auto fnGetNBProps = reinterpret_cast<PFN_vkGetNativeBufferPropertiesOHOS>(\n"
        "                        vk->vkGetDeviceProcAddr(device, \"vkGetNativeBufferPropertiesOHOS\"));\n"
        "                    if (fnGetNBProps) {\n"
        "                        VkNativeBufferPropertiesOHOS nbProps = {kVkStNativeBufferPropsOhos, nullptr, 0, 0};\n"
        "                        if (fnGetNBProps(device, nb, &nbProps) == VK_SUCCESS) {\n"
        "                            localAllocInfo.allocationSize = nbProps.allocationSize;\n"
        "                            for (uint32_t i = 0; i < 32; ++i) {\n"
        "                                if (nbProps.memoryTypeBits & (1u << i)) {\n"
        "                                    ohosHostMemTypeIdx = i;\n"
        "                                    ohosImportedNb = true;\n"
        "                                    break;\n"
        "                                }\n"
        "                            }\n"
        "                        }\n"
        "                    }\n"
        "                    importOhosNbInfo.buffer = nb;\n"
        "                    vk_append_struct(&structChainIter, &importOhosNbInfo);\n"
        "                    opaqueFd = false;\n"
        "                }\n"
        "#endif\n"
        "                if (opaqueFd && m_vkEmulation->supportsExternalMemoryImport()) {",
        "VkDecoderGlobalState import OH_NativeBuffer in on_vkAllocateMemory",
    )
    patch_file(
        vkdgs,
        "            const auto hostMemoryInfoOpt =\n"
        "                physicalDeviceInfo->memoryPropertiesHelper\n"
        "                    ->getHostMemoryInfoFromGuestMemoryTypeIndex(localAllocInfo.memoryTypeIndex);\n"
        "            if (!hostMemoryInfoOpt) {\n"
        "                return VK_ERROR_INCOMPATIBLE_DRIVER;\n"
        "            }\n"
        "            const auto& hostMemoryInfo = *hostMemoryInfoOpt;\n\n"
        "            localAllocInfo.memoryTypeIndex = hostMemoryInfo.index;\n"
        "            memoryPropertyFlags = hostMemoryInfo.memoryType.propertyFlags;",
        "#if defined(__OHOS__)\n"
        "            if (ohosImportedNb) {\n"
        "                localAllocInfo.memoryTypeIndex = ohosHostMemTypeIdx;\n"
        "                memoryPropertyFlags = 0;\n"
        "            } else\n"
        "#endif\n"
        "            {\n"
        "                const auto hostMemoryInfoOpt =\n"
        "                    physicalDeviceInfo->memoryPropertiesHelper\n"
        "                        ->getHostMemoryInfoFromGuestMemoryTypeIndex(localAllocInfo.memoryTypeIndex);\n"
        "                if (!hostMemoryInfoOpt) {\n"
        "                    return VK_ERROR_INCOMPATIBLE_DRIVER;\n"
        "                }\n"
        "                const auto& hostMemoryInfo = *hostMemoryInfoOpt;\n\n"
        "                localAllocInfo.memoryTypeIndex = hostMemoryInfo.index;\n"
        "                memoryPropertyFlags = hostMemoryInfo.memoryType.propertyFlags;\n"
        "            }",
        "VkDecoderGlobalState preserve OH_NativeBuffer host memoryTypeIndex",
    )
    patch_file(
        vkdgs,
        "        VkResult result = vk->vkAllocateMemory(device, &localAllocInfo, pAllocator, pMemory);\n"
        "        if (result != VK_SUCCESS) {\n"
        "            return result;\n"
        "        }",
        "        VkResult result = vk->vkAllocateMemory(device, &localAllocInfo, pAllocator, pMemory);\n"
        "        if (result != VK_SUCCESS) {\n"
        "            if (importCbInfoPtr) {\n"
        "                ERR(\"vkAllocateMemory failed for ColorBuffer:%u res=%d size=%llu typeIdx=%u dedicated=%d\",\n"
        "                    importCbInfoPtr->colorBuffer, (int)result,\n"
        "                    (unsigned long long)localAllocInfo.allocationSize,\n"
        "                    localAllocInfo.memoryTypeIndex, (int)shouldUseDedicatedAllocInfo);\n"
        "            }\n"
        "            return result;\n"
        "        }",
        "VkDecoderGlobalState log ColorBuffer vkAllocateMemory failure",
    )

    # 13. ColorBufferGl + ColorBuffer: zero-copy OH_NativeBuffer -> EGL_NATIVE_BUFFER_OHOS GL interop
    cbgl_h = os.path.join(gfx, "host/gl/ColorBufferGl.h")
    patch_file(
        cbgl_h,
        "    // Change to EGL native pixmap\n"
        "    bool importEglNativePixmap(void* pixmap, bool preserveContent);",
        "    // Change to EGL native pixmap\n"
        "    bool importEglNativePixmap(void* pixmap, bool preserveContent);\n"
        "#ifdef __OHOS__\n"
        "    // Zero-copy import of OH_NativeBuffer via EGL_NATIVE_BUFFER_OHOS\n"
        "    bool importOhosNativeBuffer(void* ohNativeBuffer);\n"
        "#endif",
        "ColorBufferGl.h declare importOhosNativeBuffer",
    )
    patch_file(
        cbgl_h,
        "    uint32_t m_displayId = 0;\n"
        "    bool m_BRSwizzle = false;\n"
        "};",
        "    uint32_t m_displayId = 0;\n"
        "    bool m_BRSwizzle = false;\n"
        "#ifdef __OHOS__\n"
        "    void* m_ohosNativeWindowBuffer = nullptr;\n"
        "#endif\n"
        "};",
        "ColorBufferGl.h add m_ohosNativeWindowBuffer member",
    )

    cbgl_cpp = os.path.join(gfx, "host/gl/ColorBufferGl.cpp")
    patch_file(
        cbgl_cpp,
        "#include <GLES2/gl2ext.h>",
        "#include <GLES2/gl2ext.h>\n"
        "#ifdef __OHOS__\n"
        "#include <native_buffer/native_buffer.h>\n"
        "#include <native_window/external_window.h>\n"
        "#ifndef EGL_NATIVE_BUFFER_OHOS\n"
        "#define EGL_NATIVE_BUFFER_OHOS 0x34E1\n"
        "#endif\n"
        "#endif",
        "ColorBufferGl.cpp OHOS headers",
    )
    patch_file(
        cbgl_cpp,
        "    if (m_eglImage) {\n"
        "        s_egl.eglDestroyImageKHR(m_display, m_eglImage);\n"
        "    }",
        "    if (m_eglImage) {\n"
        "        s_egl.eglDestroyImageKHR(m_display, m_eglImage);\n"
        "    }\n"
        "#ifdef __OHOS__\n"
        "    if (m_ohosNativeWindowBuffer) {\n"
        "        OH_NativeWindow_DestroyNativeWindowBuffer(\n"
        "            static_cast<OHNativeWindowBuffer*>(m_ohosNativeWindowBuffer));\n"
        "        m_ohosNativeWindowBuffer = nullptr;\n"
        "    }\n"
        "#endif",
        "ColorBufferGl.cpp destroy m_ohosNativeWindowBuffer in destructor",
    )
    patch_file(
        cbgl_cpp,
        "std::unique_ptr<BorrowedImageInfo> ColorBufferGl::getBorrowedImageInfo() {",
        "#ifdef __OHOS__\n"
        "bool ColorBufferGl::importOhosNativeBuffer(void* ohNativeBuffer) {\n"
        "    if (!ohNativeBuffer) return false;\n"
        "    OHNativeWindowBuffer* nwb = OH_NativeWindow_CreateNativeWindowBufferFromNativeBuffer(\n"
        "        static_cast<OH_NativeBuffer*>(ohNativeBuffer));\n"
        "    if (!nwb) {\n"
        "        ERR(\"ColorBufferGl::importOhosNativeBuffer: CreateNativeWindowBuffer failed\");\n"
        "        return false;\n"
        "    }\n"
        "    const EGLint imgAttribs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};\n"
        "    EGLImageKHR image = s_egl.eglCreateImageKHR(\n"
        "        m_display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_OHOS,\n"
        "        reinterpret_cast<EGLClientBuffer>(nwb), imgAttribs);\n"
        "    if (image == EGL_NO_IMAGE_KHR) {\n"
        "        ERR(\"ColorBufferGl::importOhosNativeBuffer: eglCreateImageKHR failed err=0x%x\",\n"
        "            s_egl.eglGetError());\n"
        "        OH_NativeWindow_DestroyNativeWindowBuffer(nwb);\n"
        "        return false;\n"
        "    }\n"
        "    if (s_egl.eglSetImageInfoANDROID(m_display, image, m_width, m_height, m_internalFormat) != EGL_TRUE) {\n"
        "        ERR(\"ColorBufferGl::importOhosNativeBuffer: eglSetImageInfoANDROID failed\");\n"
        "        s_egl.eglDestroyImageKHR(m_display, image);\n"
        "        OH_NativeWindow_DestroyNativeWindowBuffer(nwb);\n"
        "        return false;\n"
        "    }\n"
        "    RecursiveScopedContextBind context(m_helper);\n"
        "    if (m_eglImage) {\n"
        "        s_egl.eglDestroyImageKHR(m_display, m_eglImage);\n"
        "    }\n"
        "    if (m_ohosNativeWindowBuffer) {\n"
        "        OH_NativeWindow_DestroyNativeWindowBuffer(\n"
        "            static_cast<OHNativeWindowBuffer*>(m_ohosNativeWindowBuffer));\n"
        "    }\n"
        "    m_eglImage = image;\n"
        "    m_sync = nullptr;\n"
        "    m_ohosNativeWindowBuffer = nwb;\n"
        "    m_importedMemory = true;\n"
        "    m_needFboReattach = true;\n"
        "    s_gles2.glBindTexture(GL_TEXTURE_2D, m_tex);\n"
        "    s_gles2.glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)m_eglImage);\n"
        "    return true;\n"
        "}\n"
        "#endif\n\n"
        "std::unique_ptr<BorrowedImageInfo> ColorBufferGl::getBorrowedImageInfo() {",
        "ColorBufferGl.cpp implement importOhosNativeBuffer",
    )

    cb_cpp = os.path.join(gfx, "host/ColorBuffer.cpp")
    patch_file(
        cb_cpp,
        "    if ((!stream || vkSnapshotEnabled) && colorBuffer->mColorBufferGl && colorBuffer->mColorBufferVk &&\n"
        "        shouldAttemptExternalMemorySharing(frameworkFormat)) {\n"
        "        colorBuffer->touch();\n"
        "        auto memoryExport = emulationVk->exportColorBufferMemory(handle);",
        "    if ((!stream || vkSnapshotEnabled) && colorBuffer->mColorBufferGl && colorBuffer->mColorBufferVk &&\n"
        "        shouldAttemptExternalMemorySharing(frameworkFormat)) {\n"
        "        colorBuffer->touch();\n"
        "#ifdef __OHOS__\n"
        "        if (auto* nb = emulationVk->getColorBufferOhosNativeBuffer(handle)) {\n"
        "            if (colorBuffer->mColorBufferGl->importOhosNativeBuffer(nb)) {\n"
        "                emulationVk->setColorBufferGlExported(handle);\n"
        "                colorBuffer->mGlAndVkAreSharingExternalMemory = true;\n"
        "            } else {\n"
        "                ERR(\"Failed to import OH_NativeBuffer to ColorBufferGl:%d\", handle);\n"
        "            }\n"
        "        }\n"
        "#else\n"
        "        auto memoryExport = emulationVk->exportColorBufferMemory(handle);",
        "ColorBuffer.cpp OHOS zero-copy OH_NativeBuffer GL-Vk interop start",
    )
    patch_file(
        cb_cpp,
        "            } else {\n"
        "                ERR(\"Failed to import memory to ColorBufferGl:%d\", handle);\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "#endif",
        "            } else {\n"
        "                ERR(\"Failed to import memory to ColorBufferGl:%d\", handle);\n"
        "            }\n"
        "        }\n"
        "#endif\n"
        "    }\n"
        "#endif",
        "ColorBuffer.cpp OHOS zero-copy OH_NativeBuffer GL-Vk interop end",
    )

    # 14. VkAndroidNativeBuffer.cpp: sync QSRI fence before returning -1 fence fd on OHOS
    #     (no kernel goldfish_sync), plus log ANB vkCreateImage errors.
    vkanb = os.path.join(gfx, "host/vulkan/VkAndroidNativeBuffer.cpp")
    patch_file(
        vkanb,
        "        VkResult createResult =\n"
        "            vk->vkCreateImage(out->mDevice, &createImageCi, pAllocator, &out->mImage);\n"
        "        if (createResult != VK_SUCCESS) {\n"
        "            return nullptr;\n"
        "        }",
        "        VkResult createResult =\n"
        "            vk->vkCreateImage(out->mDevice, &createImageCi, pAllocator, &out->mImage);\n"
        "        if (createResult != VK_SUCCESS) {\n"
        "            VK_ANB_ERR(\"VK_ANDROID_native_buffer: vkCreateImage failed res=%d fmt=%d usage=0x%x flags=0x%x ext=0x%x\",\n"
        "                       (int)createResult, (int)createImageCi.format, (unsigned)createImageCi.usage,\n"
        "                       (unsigned)createImageCi.flags, (unsigned)extImageCi.handleTypes);\n"
        "            return nullptr;\n"
        "        }",
        "VkAndroidNativeBuffer log vkCreateImage failure",
    )
    patch_file(
        vkanb,
        "    auto fb = FrameBuffer::getFB();\n"
        "    fb->lock();\n",
        "#ifdef __OHOS__\n"
        "    // Ensure any previous async QSRI wait on this exact image's queueState.cb\n"
        "    // has completed before we re-record queueState.cb (0 ms on triple-buffered swapchains).\n"
        "    if (queueFamilyIndex < mQueueStates.size() && mQueueStates[queueFamilyIndex].latestUse) {\n"
        "        mQueueStates[queueFamilyIndex].latestUse->wait();\n"
        "        mQueueStates[queueFamilyIndex].latestUse.reset();\n"
        "    }\n"
        "#endif\n"
        "    auto fb = FrameBuffer::getFB();\n"
        "    fb->lock();\n",
        "VkAndroidNativeBuffer wait previous async QSRI before re-recording cb",
    )
    patch_file(
        vkanb,
        "    if (mUseVulkanNativeImage) {\n"
        "        VK_ANB_DEBUG_OBJ(this, \"using native image, so use sync thread to wait\");\n"
        "        // Queue wait to sync thread with completion callback\n"
        "        // Pass anbInfo by value to get a ref\n"
        "        auto waitable = emu->getCallbacks().scheduleAsyncWork(\n"
        "            [waitForQsriFenceTask = std::move(waitForQsriFenceTask), this]() mutable {\n"
        "                waitForQsriFenceTask();\n"
        "                mQsriTimeline->signalNextPresentAndPoll();\n"
        "            },\n"
        "            \"wait for the guest Qsri VkFence signaled\");\n\n"
        "        queueState.latestUse = std::move(waitable);\n"
        "    } else {",
        "    if (mUseVulkanNativeImage) {\n"
        "        VK_ANB_DEBUG_OBJ(this, \"using native image, so use sync thread to wait\");\n"
        "        // Queue wait to sync thread with completion callback so the guest Vulkan\n"
        "        // thread can pipeline CPU frame N+1 with GPU frame N. On __OHOS__, register\n"
        "        // the future on the ColorBuffer so SurfaceFlinger/DisplayVk consumers wait\n"
        "        // on their own thread right before sampling the OH_NativeBuffer.\n"
        "        auto waitable = emu->getCallbacks().scheduleAsyncWork(\n"
        "            [waitForQsriFenceTask = std::move(waitForQsriFenceTask), this]() mutable {\n"
        "                waitForQsriFenceTask();\n"
        "                mQsriTimeline->signalNextPresentAndPoll();\n"
        "            },\n"
        "            \"wait for the guest Qsri VkFence signaled\");\n"
        "#ifdef __OHOS__\n"
        "        emu->setColorBufferPendingQsri(mColorBufferHandle, waitable);\n"
        "#endif\n"
        "        queueState.latestUse = std::move(waitable);\n"
        "    } else {",
        "VkAndroidNativeBuffer OHOS async QSRI with consumer-side pending future",
    )
    # Consumer-side QSRI waits (called BEFORE locking FrameBuffer::m_lock / VkEmulation::mMutex)
    patch_file(
        vkops,
        "bool VkEmulation::teardownVkColorBuffer(uint32_t colorBufferHandle) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    return teardownVkColorBufferLocked(colorBufferHandle);\n"
        "}",
        "bool VkEmulation::teardownVkColorBuffer(uint32_t colorBufferHandle) {\n"
        "#ifdef __OHOS__\n"
        "    waitColorBufferPendingQsri(colorBufferHandle);\n"
        "#endif\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    return teardownVkColorBufferLocked(colorBufferHandle);\n"
        "}",
        "VkEmulation::teardownVkColorBuffer wait pending QSRI",
    )
    patch_file(
        vkops,
        "std::unique_ptr<BorrowedImageInfoVk> VkEmulation::borrowColorBufferForComposition(\n"
        "    uint32_t colorBufferHandle, bool colorBufferIsTarget) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);",
        "std::unique_ptr<BorrowedImageInfoVk> VkEmulation::borrowColorBufferForComposition(\n"
        "    uint32_t colorBufferHandle, bool colorBufferIsTarget) {\n"
        "#ifdef __OHOS__\n"
        "    waitColorBufferPendingQsri(colorBufferHandle);\n"
        "#endif\n"
        "    std::lock_guard<std::mutex> lock(mMutex);",
        "VkEmulation::borrowColorBufferForComposition wait pending QSRI",
    )
    patch_file(
        vkops,
        "std::unique_ptr<BorrowedImageInfoVk> VkEmulation::borrowColorBufferForDisplay(\n"
        "    uint32_t colorBufferHandle) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);",
        "std::unique_ptr<BorrowedImageInfoVk> VkEmulation::borrowColorBufferForDisplay(\n"
        "    uint32_t colorBufferHandle) {\n"
        "#ifdef __OHOS__\n"
        "    waitColorBufferPendingQsri(colorBufferHandle);\n"
        "#endif\n"
        "    std::lock_guard<std::mutex> lock(mMutex);",
        "VkEmulation::borrowColorBufferForDisplay wait pending QSRI",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::bindColorBufferToTexture(HandleType p_colorbuffer) {",
        "bool FrameBuffer::bindColorBufferToTexture(HandleType p_colorbuffer) {\n"
        "#ifdef __OHOS__\n"
        "    if (m_emulationVk) m_emulationVk->waitColorBufferPendingQsri(p_colorbuffer);\n"
        "#endif",
        "FrameBuffer::bindColorBufferToTexture wait pending QSRI",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::bindColorBufferToTexture2(HandleType p_colorbuffer) {\n"
        "    // This is only called when using multi window display",
        "bool FrameBuffer::bindColorBufferToTexture2(HandleType p_colorbuffer) {\n"
        "#ifdef __OHOS__\n"
        "    if (m_emulationVk) m_emulationVk->waitColorBufferPendingQsri(p_colorbuffer);\n"
        "#endif\n"
        "    // This is only called when using multi window display",
        "FrameBuffer::bindColorBufferToTexture2 wait pending QSRI",
    )
    patch_file(
        fb_cpp,
        "void FrameBuffer::readColorBuffer(HandleType p_colorbuffer, int x, int y, int width, int height,\n"
        "                                  GLenum format, GLenum type, void* outPixels, uint64_t outPixelsSize) {\n"
        "    GFXSTREAM_TRACE_EVENT(GFXSTREAM_TRACE_DEFAULT_CATEGORY, \"FrameBuffer::readColorBuffer()\",\n"
        "                          \"ColorBuffer\", p_colorbuffer);\n\n"
        "    AutoLock mutex(m_lock);",
        "void FrameBuffer::readColorBuffer(HandleType p_colorbuffer, int x, int y, int width, int height,\n"
        "                                  GLenum format, GLenum type, void* outPixels, uint64_t outPixelsSize) {\n"
        "    GFXSTREAM_TRACE_EVENT(GFXSTREAM_TRACE_DEFAULT_CATEGORY, \"FrameBuffer::readColorBuffer()\",\n"
        "                          \"ColorBuffer\", p_colorbuffer);\n\n"
        "#ifdef __OHOS__\n"
        "    if (m_emulationVk) m_emulationVk->waitColorBufferPendingQsri(p_colorbuffer);\n"
        "#endif\n"
        "    AutoLock mutex(m_lock);",
        "FrameBuffer::readColorBuffer wait pending QSRI",
    )

    # 15. VkEmulatedPhysicalDeviceMemory: over AF_UNIX pipe (!GlDirectMem), strip
    #     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT from primary HOST_VISIBLE / HOST_CACHED
    #     memory types so modern Vulkan engines (Unity, Unreal, VMA, ANGLE) use explicit
    #     vkFlushMappedMemoryRanges for only dirty slices instead of multi-GB per-submit
    #     software memcmp scans, while appending one Vulkan 1.0 spec-compliant fallback
    #     HOST_VISIBLE | HOST_COHERENT type for callers that strictly require coherency.
    vkmem_h = os.path.join(gfx, "host/vulkan/VkEmulatedPhysicalDeviceMemory.h")
    vkmem = os.path.join(gfx, "host/vulkan/VkEmulatedPhysicalDeviceMemory.cpp")
    patch_file(
        vkmem_h,
        "    uint32_t mGuestColorBufferMemoryTypeIndex;",
        "    uint32_t mGuestColorBufferMemoryTypeIndex;\n"
        "    bool mHasDedicatedAhbMemoryType = false;",
        "VkEmulatedPhysicalDeviceMemory.h mHasDedicatedAhbMemoryType",
    )
    patch_file(
        vkmem,
        "    // Coherent memory in the guest requires one of these features:\n"
        "    if (!features.GlDirectMem.enabled && !features.VirtioGpuNext.enabled) {\n"
        "        for (uint32_t i = 0; i < mGuestMemoryProperties.memoryTypeCount; i++) {\n"
        "            mGuestMemoryProperties.memoryTypes[i].propertyFlags =\n"
        "                mGuestMemoryProperties.memoryTypes[i].propertyFlags &\n"
        "                ~(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);\n"
        "        }\n"
        "    }",
        "    // Coherent memory in the guest requires one of these features:\n"
        "    if (!features.GlDirectMem.enabled && !features.VirtioGpuNext.enabled) {\n"
        "#ifdef __OHOS__\n"
        "        uint32_t firstHostCoherent = kInvalidMemoryTypeIndex;\n"
        "        for (uint32_t i = 0; i < mHostMemoryProperties.memoryTypeCount; i++) {\n"
        "            auto flags = mHostMemoryProperties.memoryTypes[i].propertyFlags;\n"
        "            if ((flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |\n"
        "                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==\n"
        "                (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |\n"
        "                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {\n"
        "                if (firstHostCoherent == kInvalidMemoryTypeIndex ||\n"
        "                    !(flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {\n"
        "                    firstHostCoherent = i;\n"
        "                    if (!(flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) break;\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "#endif\n"
        "        for (uint32_t i = 0; i < mGuestMemoryProperties.memoryTypeCount; i++) {\n"
        "            mGuestMemoryProperties.memoryTypes[i].propertyFlags =\n"
        "                mGuestMemoryProperties.memoryTypes[i].propertyFlags &\n"
        "                ~(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);\n"
        "        }\n"
        "#ifdef __OHOS__\n"
        "        if (firstHostCoherent != kInvalidMemoryTypeIndex &&\n"
        "            mGuestMemoryProperties.memoryTypeCount < VK_MAX_MEMORY_TYPES) {\n"
        "            uint32_t cohIdx = mGuestMemoryProperties.memoryTypeCount++;\n"
        "            VkMemoryType& cohType = mGuestMemoryProperties.memoryTypes[cohIdx];\n"
        "            cohType.propertyFlags =\n"
        "                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;\n"
        "            cohType.heapIndex = mHostMemoryProperties.memoryTypes[firstHostCoherent].heapIndex;\n"
        "            mGuestToHostMemoryTypeIndexMap[cohIdx] = firstHostCoherent;\n"
        "        }\n"
        "#endif\n"
        "    }",
        "VkEmulatedPhysicalDeviceMemory OHOS non-coherent primary + coherent fallback",
    )
    patch_file(
        vkmem,
        "        mGuestColorBufferMemoryTypeIndex = ahbMemoryTypeIndex;",
        "        mGuestColorBufferMemoryTypeIndex = ahbMemoryTypeIndex;\n"
        "        mHasDedicatedAhbMemoryType = true;",
        "VkEmulatedPhysicalDeviceMemory record mHasDedicatedAhbMemoryType",
    )
    patch_file(
        vkmem,
        "    const uint32_t hostMemoryTypeBits = memoryRequirements->memoryTypeBits;\n"
        "    for (uint32_t hostMemoryTypeIndex = 0;\n"
        "         hostMemoryTypeIndex < mHostMemoryProperties.memoryTypeCount; hostMemoryTypeIndex++) {\n"
        "        if (!(hostMemoryTypeBits & (1u << hostMemoryTypeIndex))) {\n"
        "            continue;\n"
        "        }\n\n"
        "        uint32_t guestMemoryTypeIndex = mHostToGuestMemoryTypeIndexMap[hostMemoryTypeIndex];\n"
        "        if (guestMemoryTypeIndex == kInvalidMemoryTypeIndex) {\n"
        "            continue;\n"
        "        }\n\n"
        "        guestMemoryTypeBits |= (1u << guestMemoryTypeIndex);\n"
        "    }",
        "    const uint32_t hostMemoryTypeBits = memoryRequirements->memoryTypeBits;\n"
        "    for (uint32_t guestMemoryTypeIndex = 0;\n"
        "         guestMemoryTypeIndex < mGuestMemoryProperties.memoryTypeCount; guestMemoryTypeIndex++) {\n"
        "        if (mHasDedicatedAhbMemoryType &&\n"
        "            guestMemoryTypeIndex == mGuestColorBufferMemoryTypeIndex) {\n"
        "            continue;\n"
        "        }\n"
        "        uint32_t hostMemoryTypeIndex = mGuestToHostMemoryTypeIndexMap[guestMemoryTypeIndex];\n"
        "        if (hostMemoryTypeIndex == kInvalidMemoryTypeIndex ||\n"
        "            !(hostMemoryTypeBits & (1u << hostMemoryTypeIndex))) {\n"
        "            continue;\n"
        "        }\n"
        "        guestMemoryTypeBits |= (1u << guestMemoryTypeIndex);\n"
        "    }",
        "VkEmulatedPhysicalDeviceMemory transformToGuestMemoryRequirements support alias types",
    )

    # Secondary DisplayVk factory for multi-window zero-copy Vulkan presentation.
    vkops_h = os.path.join(gfx, "host/vulkan/VkCommonOperations.h")
    patch_file(
        vkops_h,
        "    DisplayVk* getDisplay();\n",
        "    DisplayVk* getDisplay();\n"
        "    std::unique_ptr<DisplayVk> createSecondaryDisplay();\n",
        "VkEmulation::createSecondaryDisplay header",
    )
    vkops_cpp = os.path.join(gfx, "host/vulkan/VkCommonOperations.cpp")
    patch_file(
        vkops_cpp,
        "DisplayVk* VkEmulation::getDisplay() { return mDisplayVk.get(); }\n",
        "DisplayVk* VkEmulation::getDisplay() { return mDisplayVk.get(); }\n\n"
        "std::unique_ptr<DisplayVk> VkEmulation::createSecondaryDisplay() {\n"
        "    if (!mIvk || !mPhysicalDevice || !mDevice || !mQueue || !mQueueLock) {\n"
        "        return nullptr;\n"
        "    }\n"
        "    return std::make_unique<DisplayVk>(*mIvk, mPhysicalDevice, mQueueFamilyIndex,\n"
        "                                       mQueueFamilyIndex, mDevice, mQueue, mQueueLock,\n"
        "                                       mQueue, mQueueLock);\n"
        "}\n",
        "VkEmulation::createSecondaryDisplay impl",
    )
    patch_file(
        vkops_cpp,
        "    if (x != 0 || y != 0 || w != colorBufferInfo->imageCreateInfoShallow.extent.width ||\n"
        "        h != colorBufferInfo->imageCreateInfoShallow.extent.height) {\n"
        "        ERR(\"Failed to read from ColorBuffer:%d, unhandled subrect.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n\n"
        "    VkDeviceSize bufferCopySize = 0;\n"
        "    std::vector<VkBufferImageCopy> bufferImageCopies;\n"
        "    if (!getFormatTransferInfo(colorBufferInfo->imageCreateInfoShallow.format,\n"
        "                               colorBufferInfo->imageCreateInfoShallow.extent.width,\n"
        "                               colorBufferInfo->imageCreateInfoShallow.extent.height,\n"
        "                               &bufferCopySize, &bufferImageCopies)) {\n"
        "        ERR(\"Failed to read ColorBuffer:%d, unable to get transfer info.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n",
        "    const uint32_t extW = colorBufferInfo->imageCreateInfoShallow.extent.width;\n"
        "    const uint32_t extH = colorBufferInfo->imageCreateInfoShallow.extent.height;\n"
        "    const bool isSubrect = (x != 0 || y != 0 || w != extW || h != extH);\n"
        "    if (w == 0 || h == 0 || x + w > extW || y + h > extH) {\n"
        "        ERR(\"Failed to read from ColorBuffer:%d, out-of-bounds subrect.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n\n"
        "    VkDeviceSize bufferCopySize = 0;\n"
        "    std::vector<VkBufferImageCopy> bufferImageCopies;\n"
        "    if (!getFormatTransferInfo(colorBufferInfo->imageCreateInfoShallow.format, w, h,\n"
        "                               &bufferCopySize, &bufferImageCopies)) {\n"
        "        ERR(\"Failed to read ColorBuffer:%d, unable to get transfer info.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n"
        "    if (isSubrect) {\n"
        "        if (bufferImageCopies.size() != 1) {\n"
        "            ERR(\"Failed to read from ColorBuffer:%d, unhandled multi-plane subrect.\", colorBufferHandle);\n"
        "            return false;\n"
        "        }\n"
        "        bufferImageCopies[0].imageOffset.x = static_cast<int32_t>(x);\n"
        "        bufferImageCopies[0].imageOffset.y = static_cast<int32_t>(y);\n"
        "    }\n",
        "VkEmulation::readColorBufferToBytesLocked single-plane subrect support",
    )

    # 16. SwapChainStateVk.cpp: prefer MAILBOX / IMMEDIATE present mode over FIFO on __OHOS__
    #     so Vulkan presentation does not throttle RenderWindow/PostWorker below 120Hz (matching
    #     EglOsApi_egl.cpp eglSwapInterval(0)).
    sc_cpp = os.path.join(gfx, "host/vulkan/SwapChainStateVk.cpp")
    patch_file(
        sc_cpp,
        "    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;\n"
        "    if (!presentModes.count(VK_PRESENT_MODE_FIFO_KHR)) {\n"
        "        ERR(\"Failed to create swapchain: FIFO present mode not supported.\");\n"
        "        return std::nullopt;\n"
        "    }",
        "    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;\n"
        "#ifdef __OHOS__\n"
        "    if (presentModes.count(VK_PRESENT_MODE_MAILBOX_KHR)) {\n"
        "        presentMode = VK_PRESENT_MODE_MAILBOX_KHR;\n"
        "    } else if (presentModes.count(VK_PRESENT_MODE_IMMEDIATE_KHR)) {\n"
        "        presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;\n"
        "    } else if (!presentModes.count(VK_PRESENT_MODE_FIFO_KHR)) {\n"
        "        ERR(\"Failed to create swapchain: no supported present mode.\");\n"
        "        return std::nullopt;\n"
        "    }\n"
        "    INFO(\"SwapChainStateVk: selected presentMode=%d (available=%zu)\",\n"
        "         static_cast<int>(presentMode), presentModes.size());\n"
        "#else\n"
        "    if (!presentModes.count(VK_PRESENT_MODE_FIFO_KHR)) {\n"
        "        ERR(\"Failed to create swapchain: FIFO present mode not supported.\");\n"
        "        return std::nullopt;\n"
        "    }\n"
        "#endif",
        "SwapChainStateVk OHOS prefer MAILBOX/IMMEDIATE present mode",
    )

    # 17. VkDecoder.cpp: make OP_vkFlushMappedMemoryRanges async (fire-and-forget) on __OHOS__
    #     paired with guest VkEncoder.cpp to eliminate full IPC round-trip stalls on every
    #     vkQueueSubmit / vkUnmapMemory coherent shadow flush.
    vkdec = os.path.join(gfx, "host/vulkan/VkDecoder.cpp")
    patch_file(
        vkdec,
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkFlushMappedMemoryRanges_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "                vkStream->unsetHandleMapping();\n"
        "#ifndef __OHOS__\n"
        "                vkStream->write(&vkFlushMappedMemoryRanges_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#endif\n",
        "VkDecoder OHOS async fire-and-forget OP_vkFlushMappedMemoryRanges",
    )

    # 18. RenderThread.cpp & RenderWindow.cpp: boost host GPU worker threads to
    #     OHOS QOS_USER_INTERACTIVE (5) so HarmonyOS schedules them on BIG cores at max clock.
    rt_cpp = os.path.join(gfx, "host/RenderThread.cpp")
    patch_file(
        rt_cpp,
        "#include <unordered_map>\n",
        "#include <unordered_map>\n#ifdef __OHOS__\n#include <dlfcn.h>\n#endif\n",
        "RenderThread OHOS include dlfcn",
    )
    patch_file(
        rt_cpp,
        "intptr_t RenderThread::main() {\n"
        "    if (mFinished.load(std::memory_order_relaxed)) {\n",
        "intptr_t RenderThread::main() {\n"
        "#ifdef __OHOS__\n"
        "    {\n"
        "        using SetQoSFn = int (*)(int);\n"
        "        static SetQoSFn sSetQoS = []() -> SetQoSFn {\n"
        "            void* h = dlopen(\"libqos.so\", RTLD_NOW | RTLD_LOCAL);\n"
        "            return h ? reinterpret_cast<SetQoSFn>(dlsym(h, \"OH_QoS_SetThreadQoS\")) : nullptr;\n"
        "        }();\n"
        "        if (sSetQoS) sSetQoS(5 /* QOS_USER_INTERACTIVE */);\n"
        "    }\n"
        "#endif\n"
        "    if (mFinished.load(std::memory_order_relaxed)) {\n",
        "RenderThread OHOS QOS_USER_INTERACTIVE boost",
    )
    rw_cpp = os.path.join(gfx, "host/RenderWindow.cpp")
    patch_file(
        rw_cpp,
        "#include <stdio.h>\n",
        "#include <stdio.h>\n#ifdef __OHOS__\n#include <dlfcn.h>\n#endif\n",
        "RenderWindow OHOS include dlfcn",
    )
    patch_file(
        rw_cpp,
        "    virtual intptr_t main() {\n"
        "        D(\"Entering render window thread thread\\n\");\n",
        "    virtual intptr_t main() {\n"
        "        D(\"Entering render window thread thread\\n\");\n"
        "#ifdef __OHOS__\n"
        "        {\n"
        "            using SetQoSFn = int (*)(int);\n"
        "            static SetQoSFn sSetQoS = []() -> SetQoSFn {\n"
        "                void* h = dlopen(\"libqos.so\", RTLD_NOW | RTLD_LOCAL);\n"
        "                return h ? reinterpret_cast<SetQoSFn>(dlsym(h, \"OH_QoS_SetThreadQoS\")) : nullptr;\n"
        "            }();\n"
        "            if (sSetQoS) sSetQoS(5 /* QOS_USER_INTERACTIVE */);\n"
        "        }\n"
        "#endif\n",
        "RenderWindowThread OHOS QOS_USER_INTERACTIVE boost",
    )


    # 19. RenderChannel direct read/write fast-path: let RenderThread read/write
    #     the guest AF_UNIX socket directly without bouncing through eventfd + gfx-epoll.
    rc_h = os.path.join(gfx, "include/render-utils/RenderChannel.h")
    rci_h = os.path.join(gfx, "host/RenderChannelImpl.h")
    rci_cpp = os.path.join(gfx, "host/RenderChannelImpl.cpp")
    patch_file(
        rc_h,
        "    using EventCallback = std::function<void(State)>;\n",
        "    using EventCallback = std::function<void(State)>;\n"
        "    using DirectWriteCallback = std::function<size_t(const char* data, size_t size)>;\n"
        "    using DirectCloseCallback = std::function<void()>;\n",
        "RenderChannel.h DirectWriteCallback/DirectCloseCallback typedefs",
    )
    patch_file(
        rc_h,
        "    virtual void setEventCallback(EventCallback&& callback) = 0;\n",
        "    virtual void setEventCallback(EventCallback&& callback) = 0;\n"
        "    virtual void setDirectWriteCallback(DirectWriteCallback&&) {}\n"
        "    virtual void setDirectReadFd(int /*fd*/, DirectCloseCallback&& /*onClose*/ = nullptr) {}\n",
        "RenderChannel.h setDirectWriteCallback/setDirectReadFd decls",
    )
    patch_file(
        rci_h,
        "    virtual void setEventCallback(EventCallback&& callback) override final;\n",
        "    virtual void setEventCallback(EventCallback&& callback) override final;\n"
        "    virtual void setDirectWriteCallback(DirectWriteCallback&& callback) override final;\n"
        "    virtual void setDirectReadFd(int fd, DirectCloseCallback&& onClose = nullptr) override final;\n",
        "RenderChannelImpl.h setDirectWriteCallback/setDirectReadFd decls",
    )
    patch_file(
        rci_h,
        "    IoResult readFromGuest(Buffer* buffer, bool blocking);\n",
        "    IoResult readFromGuest(Buffer* buffer, bool blocking);\n\n"
        "    // Zero-copy direct socket read into caller buffer when DirectReadFd is active.\n"
        "    // Returns true if handled via direct socket (with outRes & outRead set),\n"
        "    // false if caller should fall back to readFromGuest().\n"
        "    bool readRawFromGuest(void* dst, size_t maxBytes, bool blocking,\n"
        "                          IoResult* outRes, size_t* outRead);\n",
        "RenderChannelImpl.h readRawFromGuest decl",
    )
    patch_file(
        rci_h,
        "    EventCallback mEventCallback;\n",
        "    EventCallback mEventCallback;\n"
        "    DirectWriteCallback mDirectWriteCallback;\n"
        "    DirectCloseCallback mDirectCloseCallback;\n"
        "    int mDirectReadFd = -1;\n",
        "RenderChannelImpl.h direct socket members",
    )
    patch_file(
        rci_cpp,
        "#include <assert.h>\n"
        "#include <string.h>\n",
        "#include <assert.h>\n"
        "#include <errno.h>\n"
        "#include <string.h>\n"
        "#ifndef _WIN32\n"
        "#include <sys/socket.h>\n"
        "#include <unistd.h>\n"
        "#endif\n",
        "RenderChannelImpl.cpp socket includes",
    )
    patch_file(
        rci_cpp,
        "void RenderChannelImpl::stop() {\n"
        "    D(\"enter\");\n"
        "    AutoLock lock(mLock);\n"
        "    mFromGuest.closeLocked();\n"
        "    mToGuest.closeLocked();\n"
        "    mEventCallback = [](State state) {};\n"
        "}\n\n"
        "bool RenderChannelImpl::writeToGuest(Buffer&& buffer) {\n"
        "    D(\"buffer size=%d\", (int)buffer.size());\n"
        "    AutoLock lock(mLock);\n"
        "    IoResult result = mToGuest.pushLocked(std::move(buffer));\n"
        "    updateStateLocked();\n"
        "    D(\"mToGuest.pushLocked() returned %d, state %d\", (int)result, (int)mState);\n"
        "    notifyStateChangeLocked();\n"
        "    return result == IoResult::Ok;\n"
        "}",
        "void RenderChannelImpl::setDirectWriteCallback(DirectWriteCallback&& callback) {\n"
        "    AutoLock lock(mLock);\n"
        "    mDirectWriteCallback = std::move(callback);\n"
        "}\n\n"
        "void RenderChannelImpl::setDirectReadFd(int fd, DirectCloseCallback&& onClose) {\n"
        "    AutoLock lock(mLock);\n"
        "    mDirectReadFd = fd;\n"
        "    mDirectCloseCallback = std::move(onClose);\n"
        "    if (fd >= 0 && !mFromGuest.canPopLocked() && !mFromGuest.isClosedLocked()) {\n"
        "        // Wake RenderThread if it is already blocked inside mFromGuest.popLocked().\n"
        "        Buffer wakeSentinel;\n"
        "        (void)mFromGuest.tryPushLocked(std::move(wakeSentinel));\n"
        "    }\n"
        "}\n\n"
        "void RenderChannelImpl::stop() {\n"
        "    D(\"enter\");\n"
        "    int directFd = -1;\n"
        "    {\n"
        "        AutoLock lock(mLock);\n"
        "        mFromGuest.closeLocked();\n"
        "        mToGuest.closeLocked();\n"
        "        mEventCallback = [](State state) {};\n"
        "        mDirectWriteCallback = nullptr;\n"
        "        directFd = mDirectReadFd;\n"
        "    }\n"
        "#ifndef _WIN32\n"
        "    if (directFd >= 0) {\n"
        "        ::shutdown(directFd, SHUT_RDWR);\n"
        "    }\n"
        "#endif\n"
        "}\n\n"
        "bool RenderChannelImpl::writeToGuest(Buffer&& buffer) {\n"
        "    D(\"buffer size=%d\", (int)buffer.size());\n"
        "    DirectWriteCallback directCb;\n"
        "    {\n"
        "        AutoLock lock(mLock);\n"
        "        if (mDirectWriteCallback && !mToGuest.canPopLocked() && !mToGuest.isClosedLocked()) {\n"
        "            directCb = mDirectWriteCallback;\n"
        "        }\n"
        "    }\n"
        "    if (directCb && !buffer.empty()) {\n"
        "        size_t sent = directCb(buffer.data(), buffer.size());\n"
        "        if (sent == buffer.size()) {\n"
        "            return true;\n"
        "        }\n"
        "        if (sent > 0) {\n"
        "            Buffer rem;\n"
        "            rem.resize_noinit(buffer.size() - sent);\n"
        "            memcpy(rem.data(), buffer.data() + sent, buffer.size() - sent);\n"
        "            buffer = std::move(rem);\n"
        "        }\n"
        "    }\n"
        "    AutoLock lock(mLock);\n"
        "    IoResult result = mToGuest.pushLocked(std::move(buffer));\n"
        "    updateStateLocked();\n"
        "    D(\"mToGuest.pushLocked() returned %d, state %d\", (int)result, (int)mState);\n"
        "    notifyStateChangeLocked();\n"
        "    return result == IoResult::Ok;\n"
        "}",
        "RenderChannelImpl direct write/read setup & stop",
    )
    patch_file(
        rci_cpp,
        "IoResult RenderChannelImpl::readFromGuest(Buffer* buffer, bool blocking) {\n"
        "    D(\"enter\");\n"
        "    AutoLock lock(mLock);\n"
        "    IoResult result;\n"
        "    if (blocking) {\n"
        "        result = mFromGuest.popLocked(buffer);\n"
        "    } else {\n"
        "        result = mFromGuest.tryPopLocked(buffer);\n"
        "    }\n"
        "    updateStateLocked();\n"
        "    DD(\"mFromGuest.%s() return %d, buffer size %d, state %d\",\n"
        "       blocking ? \"popLocked\" : \"tryPopLocked\", (int)result,\n"
        "       (int)buffer->size(), (int)mState);\n"
        "    notifyStateChangeLocked();\n"
        "    return result;\n"
        "}\n\n"
        "void RenderChannelImpl::stopFromHost() {\n"
        "    D(\"enter\");\n\n"
        "    AutoLock lock(mLock);\n"
        "    mFromGuest.closeLocked();\n"
        "    mToGuest.closeLocked();\n"
        "    mState |= State::Stopped;\n"
        "    notifyStateChangeLocked();\n"
        "    mEventCallback = [](State state) {};\n"
        "}",
        "bool RenderChannelImpl::readRawFromGuest(void* dst, size_t maxBytes, bool blocking,\n"
        "                                         IoResult* outRes, size_t* outRead) {\n"
        "#ifndef _WIN32\n"
        "    int directFd = -1;\n"
        "    bool stopped = false;\n"
        "    {\n"
        "        AutoLock lock(mLock);\n"
        "        if (mDirectReadFd < 0 || mFromGuest.canPopLocked()) {\n"
        "            return false;\n"
        "        }\n"
        "        directFd = mDirectReadFd;\n"
        "        stopped = (mState & State::Stopped) != 0 || mFromGuest.isClosedLocked();\n"
        "    }\n"
        "    if (stopped) {\n"
        "        *outRes = IoResult::Error;\n"
        "        *outRead = 0;\n"
        "        return true;\n"
        "    }\n"
        "    const int flags = blocking ? 0 : MSG_DONTWAIT;\n"
        "    for (;;) {\n"
        "        ssize_t n = ::recv(directFd, dst, maxBytes, flags);\n"
        "        if (n > 0) {\n"
        "            *outRes = IoResult::Ok;\n"
        "            *outRead = static_cast<size_t>(n);\n"
        "            return true;\n"
        "        }\n"
        "        if (n < 0 && errno == EINTR) {\n"
        "            continue;\n"
        "        }\n"
        "        if (n < 0 && !blocking && (errno == EAGAIN || errno == EWOULDBLOCK)) {\n"
        "            *outRes = IoResult::TryAgain;\n"
        "            *outRead = 0;\n"
        "            return true;\n"
        "        }\n"
        "        *outRes = IoResult::Error;\n"
        "        *outRead = 0;\n"
        "        return true;\n"
        "    }\n"
        "#else\n"
        "    (void)dst; (void)maxBytes; (void)blocking; (void)outRes; (void)outRead;\n"
        "    return false;\n"
        "#endif\n"
        "}\n\n"
        "IoResult RenderChannelImpl::readFromGuest(Buffer* buffer, bool blocking) {\n"
        "    D(\"enter\");\n"
        "#ifndef _WIN32\n"
        "    int directFd = -1;\n"
        "    bool stopped = false;\n"
        "    {\n"
        "        AutoLock lock(mLock);\n"
        "        if (mDirectReadFd >= 0) {\n"
        "            while (mFromGuest.canPopLocked()) {\n"
        "                IoResult qres = mFromGuest.tryPopLocked(buffer);\n"
        "                if (qres == IoResult::Ok && !buffer->empty()) {\n"
        "                    return IoResult::Ok;\n"
        "                }\n"
        "            }\n"
        "            directFd = mDirectReadFd;\n"
        "            stopped = (mState & State::Stopped) != 0 || mFromGuest.isClosedLocked();\n"
        "        }\n"
        "    }\n"
        "    if (directFd >= 0) {\n"
        "        if (stopped) return IoResult::Error;\n"
        "        constexpr size_t kDirectRecvChunk = 256 * 1024;\n"
        "        buffer->resize_noinit(kDirectRecvChunk);\n"
        "        const int flags = blocking ? 0 : MSG_DONTWAIT;\n"
        "        for (;;) {\n"
        "            ssize_t n = ::recv(directFd, buffer->data(), kDirectRecvChunk, flags);\n"
        "            if (n > 0) {\n"
        "                buffer->resize(static_cast<size_t>(n));\n"
        "                return IoResult::Ok;\n"
        "            }\n"
        "            if (n < 0 && errno == EINTR) {\n"
        "                continue;\n"
        "            }\n"
        "            if (n < 0 && !blocking && (errno == EAGAIN || errno == EWOULDBLOCK)) {\n"
        "                buffer->resize(0);\n"
        "                return IoResult::TryAgain;\n"
        "            }\n"
        "            buffer->resize(0);\n"
        "            return IoResult::Error;\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    AutoLock lock(mLock);\n"
        "    IoResult result;\n"
        "    if (blocking) {\n"
        "        result = mFromGuest.popLocked(buffer);\n"
        "    } else {\n"
        "        result = mFromGuest.tryPopLocked(buffer);\n"
        "    }\n"
        "    updateStateLocked();\n"
        "    DD(\"mFromGuest.%s() return %d, buffer size %d, state %d\",\n"
        "       blocking ? \"popLocked\" : \"tryPopLocked\", (int)result,\n"
        "       (int)buffer->size(), (int)mState);\n"
        "    notifyStateChangeLocked();\n"
        "    if (result == IoResult::Ok && buffer->empty() && mDirectReadFd >= 0) {\n"
        "        lock.unlock();\n"
        "        return readFromGuest(buffer, blocking);\n"
        "    }\n"
        "    return result;\n"
        "}\n\n"
        "void RenderChannelImpl::stopFromHost() {\n"
        "    D(\"enter\");\n\n"
        "    int directFd = -1;\n"
        "    {\n"
        "        AutoLock lock(mLock);\n"
        "        mFromGuest.closeLocked();\n"
        "        mToGuest.closeLocked();\n"
        "        mState |= State::Stopped;\n"
        "        notifyStateChangeLocked();\n"
        "        mEventCallback = [](State state) {};\n"
        "        mDirectWriteCallback = nullptr;\n"
        "        directFd = mDirectReadFd;\n"
        "    }\n"
        "#ifndef _WIN32\n"
        "    if (directFd >= 0) {\n"
        "        ::shutdown(directFd, SHUT_RDWR);\n"
        "    }\n"
        "#endif\n"
        "}",
        "RenderChannelImpl direct readFromGuest/readRawFromGuest & stopFromHost",
    )
    patch_file(
        os.path.join(gfx, "host/ChannelStream.cpp"),
        "        bool blocking = (count == 0);\n"
        "        auto result = mChannel->readFromGuest(&mReadBuffer, blocking);",
        "        bool blocking = (count == 0);\n"
        "        if (wanted - count >= 32768) {\n"
        "            IoResult directRes = IoResult::Error;\n"
        "            size_t directGot = 0;\n"
        "            if (mChannel->readRawFromGuest(dst + count, wanted - count, blocking,\n"
        "                                           &directRes, &directGot)) {\n"
        "                if (directRes == IoResult::Ok && directGot > 0) {\n"
        "                    count += directGot;\n"
        "                    continue;\n"
        "                }\n"
        "                if (count > 0) {\n"
        "                    break;\n"
        "                }\n"
        "                return nullptr;\n"
        "            }\n"
        "        }\n"
        "        auto result = mChannel->readFromGuest(&mReadBuffer, blocking);",
        "ChannelStream zero-copy readRawFromGuest fast-path",
    )
    patch_file(
        os.path.join(gfx, "host/gl/glestranslator/GLES_V2/GLESv2Context.cpp"),
        "    if (glSupport.ext_GL_EXT_clip_cull_distance) {\n"
        "        ext += \"GL_EXT_clip_cull_distance \";\n"
        "    }\n"
        "}",
        "    if (glSupport.ext_GL_EXT_clip_cull_distance) {\n"
        "        ext += \"GL_EXT_clip_cull_distance \";\n"
        "    }\n"
        "    if (glSupport.ext_GL_KHR_texture_compression_astc_ldr) {\n"
        "        ext += \"GL_KHR_texture_compression_astc_ldr \";\n"
        "    }\n"
        "}",
        "GLESv2Context advertise GL_KHR_texture_compression_astc_ldr",
    )

    # 20. VkDecoder.cpp: make OP_vkBindBufferMemory, OP_vkBindImageMemory, OP_vkResetFences,
    #     and OP_vkResetCommandPool async fire-and-forget on __OHOS__ (paired with guest
    #     VkEncoder.cpp) to eliminate >1,200 sync IPC round-trips per 2 seconds.
    patch_file(
        vkdec,
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkBindBufferMemory_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifndef __OHOS__\n"
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkBindBufferMemory_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#endif\n",
        "VkDecoder OHOS async fire-and-forget OP_vkBindBufferMemory",
    )
    patch_file(
        vkdec,
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkBindImageMemory_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifndef __OHOS__\n"
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkBindImageMemory_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#endif\n",
        "VkDecoder OHOS async fire-and-forget OP_vkBindImageMemory",
    )
    patch_file(
        vkdec,
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkResetFences_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifndef __OHOS__\n"
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkResetFences_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#endif\n",
        "VkDecoder OHOS async fire-and-forget OP_vkResetFences",
    )
    patch_file(
        vkdec,
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkResetCommandPool_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifndef __OHOS__\n"
        "                vkStream->unsetHandleMapping();\n"
        "                vkStream->write(&vkResetCommandPool_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#endif\n",
        "VkDecoder OHOS async fire-and-forget OP_vkResetCommandPool",
    )


    # 21. Client-allocated boxed handle aliases (bit 63 sentinel) so guest
    #     vkCreateBufferWithRequirementsGOOGLE & vkCreateSemaphore can fire-and-forget
    #     asynchronously (eliminating ~1,850 sync round-trips / 2s in Android 14 SkiaVK).
    vbh_h = os.path.join(gfx, "host/vulkan/VulkanBoxedHandles.h")
    vbh_cpp = os.path.join(gfx, "host/vulkan/VulkanBoxedHandles.cpp")
    patch_file(
        vbh_h,
        "    void clear();\n\n   private:\n",
        "    void clear();\n"
        "#ifdef __OHOS__\n"
        "    void registerClientAlias(BoxedHandle clientHandle, BoxedHandle realHandle);\n"
        "    BoxedHandle resolveClientAlias(BoxedHandle h);\n"
        "    BoxedHandle popClientAlias(BoxedHandle h);\n"
        "#endif\n\n   private:\n",
        "VulkanBoxedHandles.h client alias methods",
    )
    patch_file(
        vbh_h,
        "    std::mutex mMutex;\n    std::unordered_map<UnboxedHandle, BoxedHandle> mReverseMap GUARDED_BY(mMutex);\n",
        "    std::mutex mMutex;\n    std::unordered_map<UnboxedHandle, BoxedHandle> mReverseMap GUARDED_BY(mMutex);\n"
        "#ifdef __OHOS__\n"
        "    std::mutex mAliasMutex;\n"
        "    std::unordered_map<BoxedHandle, BoxedHandle> mClientAliases;\n"
        "#endif\n",
        "VulkanBoxedHandles.h client alias map",
    )
    patch_file(
        vbh_cpp,
        "void BoxedHandleManager::clear() {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    mReverseMap.clear();\n"
        "    mStore.clear();\n"
        "}",
        "#ifdef __OHOS__\n"
        "void BoxedHandleManager::registerClientAlias(BoxedHandle clientHandle, BoxedHandle realHandle) {\n"
        "    std::lock_guard<std::mutex> lock(mAliasMutex);\n"
        "    mClientAliases[clientHandle] = realHandle;\n"
        "}\n\n"
        "BoxedHandle BoxedHandleManager::resolveClientAlias(BoxedHandle h) {\n"
        "    if ((h & (1ULL << 63)) == 0) return h;\n"
        "    std::lock_guard<std::mutex> lock(mAliasMutex);\n"
        "    auto it = mClientAliases.find(h);\n"
        "    return (it != mClientAliases.end()) ? it->second : 0;\n"
        "}\n\n"
        "BoxedHandle BoxedHandleManager::popClientAlias(BoxedHandle h) {\n"
        "    if ((h & (1ULL << 63)) == 0) return h;\n"
        "    std::lock_guard<std::mutex> lock(mAliasMutex);\n"
        "    auto it = mClientAliases.find(h);\n"
        "    if (it == mClientAliases.end()) return 0;\n"
        "    BoxedHandle real = it->second;\n"
        "    mClientAliases.erase(it);\n"
        "    return real;\n"
        "}\n"
        "#endif\n\n"
        "void BoxedHandleManager::clear() {\n"
        "#ifdef __OHOS__\n"
        "    {\n"
        "        std::lock_guard<std::mutex> alock(mAliasMutex);\n"
        "        mClientAliases.clear();\n"
        "    }\n"
        "#endif\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    mReverseMap.clear();\n"
        "    mStore.clear();\n"
        "}",
        "VulkanBoxedHandles.cpp client alias impl",
    )
    patch_file(
        vbh_cpp,
        "void BoxedHandleManager::update(BoxedHandle handle, const BoxedHandleInfo& item,\n"
        "                                BoxedHandleTypeTag tag) {\n"
        "    auto storedItem = mStore.get(handle);",
        "void BoxedHandleManager::update(BoxedHandle handle, const BoxedHandleInfo& item,\n"
        "                                BoxedHandleTypeTag tag) {\n"
        "#ifdef __OHOS__\n"
        "    handle = resolveClientAlias(handle);\n"
        "    if (!handle) return;\n"
        "#endif\n"
        "    auto storedItem = mStore.get(handle);",
        "VulkanBoxedHandles.cpp update resolve alias",
    )
    patch_file(
        vbh_cpp,
        "void BoxedHandleManager::remove(BoxedHandle h) {\n"
        "    auto item = get(h);",
        "void BoxedHandleManager::remove(BoxedHandle h) {\n"
        "#ifdef __OHOS__\n"
        "    h = popClientAlias(h);\n"
        "    if (!h) return;\n"
        "#endif\n"
        "    auto item = get(h);",
        "VulkanBoxedHandles.cpp remove pop alias",
    )
    patch_file(
        vbh_cpp,
        "void BoxedHandleManager::removeDelayed(uint64_t h, VkDevice device,\n"
        "                                       std::function<void()> callback) {\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    mDelayedRemoves[device].push_back({h, callback});\n"
        "}",
        "void BoxedHandleManager::removeDelayed(uint64_t h, VkDevice device,\n"
        "                                       std::function<void()> callback) {\n"
        "#ifdef __OHOS__\n"
        "    h = popClientAlias(h);\n"
        "    if (!h) {\n"
        "        if (callback) callback();\n"
        "        return;\n"
        "    }\n"
        "#endif\n"
        "    std::lock_guard<std::mutex> lock(mMutex);\n"
        "    mDelayedRemoves[device].push_back({h, callback});\n"
        "}",
        "VulkanBoxedHandles.cpp removeDelayed pop alias",
    )
    patch_file(
        vbh_cpp,
        "BoxedHandleInfo* BoxedHandleManager::get(BoxedHandle handle) {\n"
        "    return (BoxedHandleInfo*)mStore.get_const(handle);\n"
        "}",
        "BoxedHandleInfo* BoxedHandleManager::get(BoxedHandle handle) {\n"
        "#ifdef __OHOS__\n"
        "    handle = resolveClientAlias(handle);\n"
        "    if (!handle) return nullptr;\n"
        "#endif\n"
        "    return (BoxedHandleInfo*)mStore.get_const(handle);\n"
        "}",
        "VulkanBoxedHandles.cpp get resolve alias",
    )
    patch_file(
        vkdec,
        "                // Begin manual non dispatchable handle create for pBuffer;\n"
        "                vkStream->unsetHandleMapping();\n"
        "                uint64_t cgen_var_3;\n"
        "                static_assert(8 == sizeof(VkBuffer),\n"
        "                              \"handle map overwrite requires VkBuffer to be 8 bytes long\");\n"
        "                vkStream->handleMapping()->mapHandles_VkBuffer((VkBuffer*)pBuffer, 1);\n"
        "                vkStream->write((VkBuffer*)pBuffer, 8 * 1);\n"
        "                // Begin manual non dispatchable handle create for pBuffer;\n"
        "                vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                if (pMemoryRequirements) {\n"
        "                    transform_fromhost_VkMemoryRequirements(\n"
        "                        m_state, (VkMemoryRequirements*)(pMemoryRequirements));\n"
        "                }\n"
        "                marshal_VkMemoryRequirements(vkStream, VK_STRUCTURE_TYPE_MAX_ENUM,\n"
        "                                             (VkMemoryRequirements*)(pMemoryRequirements));\n"
        "                vkStream->write(&vkCreateBufferWithRequirementsGOOGLE_VkResult_return,\n"
        "                                sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifdef __OHOS__\n"
        "                if ((cgen_var_2 & (1ULL << 63)) != 0) {\n"
        "                    vkStream->unsetHandleMapping();\n"
        "                    vkStream->handleMapping()->mapHandles_VkBuffer((VkBuffer*)pBuffer, 1);\n"
        "                    sBoxedHandleManager.registerClientAlias(cgen_var_2, (uint64_t)(*pBuffer));\n"
        "                    vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                } else {\n"
        "#endif\n"
        "                // Begin manual non dispatchable handle create for pBuffer;\n"
        "                vkStream->unsetHandleMapping();\n"
        "                uint64_t cgen_var_3;\n"
        "                static_assert(8 == sizeof(VkBuffer),\n"
        "                              \"handle map overwrite requires VkBuffer to be 8 bytes long\");\n"
        "                vkStream->handleMapping()->mapHandles_VkBuffer((VkBuffer*)pBuffer, 1);\n"
        "                vkStream->write((VkBuffer*)pBuffer, 8 * 1);\n"
        "                // Begin manual non dispatchable handle create for pBuffer;\n"
        "                vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                if (pMemoryRequirements) {\n"
        "                    transform_fromhost_VkMemoryRequirements(\n"
        "                        m_state, (VkMemoryRequirements*)(pMemoryRequirements));\n"
        "                }\n"
        "                marshal_VkMemoryRequirements(vkStream, VK_STRUCTURE_TYPE_MAX_ENUM,\n"
        "                                             (VkMemoryRequirements*)(pMemoryRequirements));\n"
        "                vkStream->write(&vkCreateBufferWithRequirementsGOOGLE_VkResult_return,\n"
        "                                sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#ifdef __OHOS__\n"
        "                }\n"
        "#endif\n",
        "VkDecoder OHOS async client-alias OP_vkCreateBufferWithRequirementsGOOGLE",
    )
    patch_file(
        vkdec,
        "                // Begin manual non dispatchable handle create for pSemaphore;\n"
        "                vkStream->unsetHandleMapping();\n"
        "                uint64_t cgen_var_3;\n"
        "                static_assert(8 == sizeof(VkSemaphore),\n"
        "                              \"handle map overwrite requires VkSemaphore to be 8 bytes long\");\n"
        "                vkStream->handleMapping()->mapHandles_VkSemaphore((VkSemaphore*)pSemaphore, 1);\n"
        "                vkStream->write((VkSemaphore*)pSemaphore, 8 * 1);\n"
        "                // Begin manual non dispatchable handle create for pSemaphore;\n"
        "                vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                vkStream->write(&vkCreateSemaphore_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n",
        "#ifdef __OHOS__\n"
        "                if ((cgen_var_2 & (1ULL << 63)) != 0) {\n"
        "                    vkStream->unsetHandleMapping();\n"
        "                    vkStream->handleMapping()->mapHandles_VkSemaphore((VkSemaphore*)pSemaphore, 1);\n"
        "                    sBoxedHandleManager.registerClientAlias(cgen_var_2, (uint64_t)(*pSemaphore));\n"
        "                    vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                } else {\n"
        "#endif\n"
        "                // Begin manual non dispatchable handle create for pSemaphore;\n"
        "                vkStream->unsetHandleMapping();\n"
        "                uint64_t cgen_var_3;\n"
        "                static_assert(8 == sizeof(VkSemaphore),\n"
        "                              \"handle map overwrite requires VkSemaphore to be 8 bytes long\");\n"
        "                vkStream->handleMapping()->mapHandles_VkSemaphore((VkSemaphore*)pSemaphore, 1);\n"
        "                vkStream->write((VkSemaphore*)pSemaphore, 8 * 1);\n"
        "                // Begin manual non dispatchable handle create for pSemaphore;\n"
        "                vkStream->setHandleMapping(&m_boxedHandleUnwrapMapping);\n"
        "                vkStream->write(&vkCreateSemaphore_VkResult_return, sizeof(VkResult));\n"
        "                vkStream->commitWrite();\n"
        "#ifdef __OHOS__\n"
        "                }\n"
        "#endif\n",
        "VkDecoder OHOS async client-alias OP_vkCreateSemaphore",
    )

    # 22. ColorBufferGl::readPixelsYUVCached: defensive null guard on m_yuv_converter.
    #     When a ColorBuffer was created with FRAMEWORK_FORMAT_GL_COMPATIBLE (e.g.
    #     rcCreateColorBuffer without GlDma), m_yuv_converter is null; dereferencing it
    #     crashes RenderThread with SIGSEGV.
    patch_file(
        cbgl_cpp,
        "    m_yuv_converter->readPixels((uint8_t*)pixels, pixels_size);\n\n    return true;\n}",
        "    if (!m_yuv_converter) {\n"
        "        memset(pixels, 0, pixels_size);\n"
        "        return false;\n"
        "    }\n"
        "    m_yuv_converter->readPixels((uint8_t*)pixels, pixels_size);\n\n    return true;\n}",
        "ColorBufferGl::readPixelsYUVCached null-guard m_yuv_converter",
    )

    # 23. ColorBufferGl::readPixels: free temporary 4-bpp buffer on GL_RGB readback
    #     (prevents multi-MB/frame host memory leak during software Codec2 playback).
    patch_file(
        cbgl_cpp,
        "        if ((p_format == GL_RGB || p_format == GL_RGB8) && p_type == GL_UNSIGNED_BYTE) {\n"
        "            // GL_RGB reads fail with SwiftShader.\n"
        "            uint8_t* tmpPixels = new uint8_t[width * height * 4];\n"
        "            s_gles2.glReadPixels(x, y, width, height, GL_RGBA, p_type, tmpPixels);\n"
        "            convertRgbaToRgbPixels(pixels, tmpPixels, width, height);\n"
        "        } else {\n",
        "        if ((p_format == GL_RGB || p_format == GL_RGB8) && p_type == GL_UNSIGNED_BYTE) {\n"
        "            // GL_RGB reads fail with SwiftShader.\n"
        "            std::vector<uint8_t> tmpPixels(static_cast<size_t>(width) * height * 4);\n"
        "            s_gles2.glReadPixels(x, y, width, height, GL_RGBA, p_type, tmpPixels.data());\n"
        "            convertRgbaToRgbPixels(pixels, tmpPixels.data(), width, height);\n"
        "        } else {\n",
        "ColorBufferGl::readPixels fix GL_RGB tmpPixels leak",
    )

    # 24. VkDecoder.cpp: cooperative ARM64 yield/backoff in seqno ordering spinloop so a
    #     RenderThread waiting for a peer thread's seqno does not starve cores on aarch64.
    patch_file(
        vkdec,
        "#include <functional>\n#include <optional>\n#include <unordered_map>\n",
        "#include <functional>\n#include <optional>\n#include <thread>\n#include <unordered_map>\n"
        "#ifdef __OHOS__\n#include \"ohos_hang_tracker.h\"\n#endif\n",
        "VkDecoder include <thread> and ohos_hang_tracker.h",
    )
    patch_file(
        vkdec,
        "                    while ((seqno - seqnoPtr->load(std::memory_order_seq_cst) != 1)) {\n"
        "#if (defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64)))\n"
        "                        _mm_pause();\n"
        "#elif (defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__)))\n"
        "                        __asm__ __volatile__(\"pause;\");\n"
        "#endif\n"
        "                    }\n",
        "                    uint32_t seqnoSpins = 0;\n"
        "#ifdef __OHOS__\n"
        "                    svbox_hang_set_op(opcode);\n"
        "                    svbox_hang::StageScope ohosSeqStage(\"wait:vkSeqno\");\n"
        "#endif\n"
        "                    while ((seqno - seqnoPtr->load(std::memory_order_seq_cst) != 1)) {\n"
        "#if (defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64)))\n"
        "                        _mm_pause();\n"
        "#elif (defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__)))\n"
        "                        __asm__ __volatile__(\"pause;\");\n"
        "#elif defined(__aarch64__)\n"
        "                        if (++seqnoSpins < 256) {\n"
        "                            __asm__ __volatile__(\"yield\");\n"
        "                        } else {\n"
        "                            std::this_thread::yield();\n"
        "                        }\n"
        "#endif\n"
        "                    }\n",
        "VkDecoder ARM64 seqno spinloop yield backoff",
    )

    # 25. VkCommonOperations.cpp: clean up & erase mColorBuffers entry whenever
    #     createVkColorBufferLocked fails (prevents leaking unbound VkImage entries
    #     that can trigger GPU MMU page faults on subsequent copy/import), and guard
    #     readColorBufferToBytesLocked / updateColorBufferFromBytesLocked on initialized.
    vkco = os.path.join(gfx, "host/vulkan/VkCommonOperations.cpp")
    patch_file(
        vkco,
        "    mColorBuffers[colorBufferHandle] = res;\n"
        "    auto infoPtr = &mColorBuffers[colorBufferHandle];\n",
        "    mColorBuffers[colorBufferHandle] = res;\n"
        "    auto infoPtr = &mColorBuffers[colorBufferHandle];\n"
        "    struct FailedCbCleanup {\n"
        "        VkEmulation* self;\n"
        "        uint32_t cb;\n"
        "        bool armed = true;\n"
        "        ~FailedCbCleanup() {\n"
        "            if (!armed) return;\n"
        "            auto it = self->mColorBuffers.find(cb);\n"
        "            if (it != self->mColorBuffers.end()) {\n"
        "                auto& info = it->second;\n"
        "                if (info.imageView) {\n"
        "                    self->mDvk->vkDestroyImageView(self->mDevice, info.imageView, nullptr);\n"
        "                }\n"
        "                if (info.ycbcrConversion && self->mDeviceInfo.hasSamplerYcbcrConversionExtension) {\n"
        "                    self->mDvk->vkDestroySamplerYcbcrConversion(self->mDevice, info.ycbcrConversion, nullptr);\n"
        "                }\n"
        "                if (info.image) {\n"
        "                    self->mDvk->vkDestroyImage(self->mDevice, info.image, nullptr);\n"
        "                }\n"
        "                if (info.memory.memory) {\n"
        "                    self->freeExternalMemoryLocked(self->mDvk, &info.memory);\n"
        "                }\n"
        "                self->mColorBuffers.erase(it);\n"
        "            }\n"
        "        }\n"
        "    } failedCbCleanup{this, colorBufferHandle};\n",
        "VkCommonOperations RAII cleanup on createVkColorBufferLocked failure",
    )
    patch_file(
        vkco,
        "        if (!allocRes) {\n"
        "            ERR(\"Failed to allocate ColorBuffer with Vulkan backing.\");\n"
        "            return false;\n"
        "        }\n",
        "        if (!allocRes) {\n"
        "            ERR(\"Failed to allocate ColorBuffer %u (%ux%u, glFmt=0x%x, fwFmt=%d, vkFmt=%d, tiling=%d, memType=%u, size=%llu) with Vulkan backing.\",\n"
        "                colorBufferHandle, infoPtr->width, infoPtr->height, infoPtr->internalFormat,\n"
        "                (int)infoPtr->frameworkFormat, (int)imageVkFormat, (int)tiling,\n"
        "                infoPtr->memory.typeIndex, (unsigned long long)infoPtr->memory.size);\n"
        "            return false;\n"
        "        }\n",
        "VkCommonOperations detailed log on ColorBuffer Vulkan alloc failure",
    )
    patch_file(
        vkco,
        "    infoPtr->initialized = true;\n\n    return true;",
        "    infoPtr->initialized = true;\n    failedCbCleanup.armed = false;\n\n    return true;",
        "VkCommonOperations disarm cleanup guard on success",
    )
    patch_file(
        vkco,
        "    if (!colorBufferInfo->image) {\n"
        "        ERR(\"Failed to read from ColorBuffer:%d, no VkImage.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n",
        "    if (!colorBufferInfo->initialized || !colorBufferInfo->image || !colorBufferInfo->memory.memory) {\n"
        "        ERR(\"Failed to read from ColorBuffer:%d, no initialized VkImage.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n",
        "VkCommonOperations guard readColorBufferToBytesLocked on initialized",
    )
    patch_file(
        vkco,
        "    if (!colorBufferInfo->image) {\n"
        "        ERR(\"Failed to update ColorBuffer:%d, no VkImage.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n",
        "    if (!colorBufferInfo->initialized || !colorBufferInfo->image || !colorBufferInfo->memory.memory) {\n"
        "        ERR(\"Failed to update ColorBuffer:%d, no initialized VkImage.\", colorBufferHandle);\n"
        "        return false;\n"
        "    }\n",
        "VkCommonOperations guard updateColorBufferFromBytesLocked on initialized",
    )

    # 26. FrameBuffer: honor display visibility on primary display slot 0 so
    #     minimizing the OHOS window (onBackground -> svbox_gfx_set_visible(0))
    #     skips host DisplayVk swapchain acquire/present instead of blocking on
    #     a paused OHNativeWindow (which caused <HM_GPU> 10s fence timeouts and
    #     SwappyVk fence stalls). On restore, setDisplayVisible(true) + repost()
    #     immediately presents m_lastPostedColorBuffer.
    fb_h = os.path.join(gfx, "host/FrameBuffer.h")
    fb_cpp = os.path.join(gfx, "host/FrameBuffer.cpp")
    patch_file(
        fb_h,
        "    bool repost(bool needLockAndBind = true);\n",
        "    bool repost(bool needLockAndBind = true);\n"
        "    void setDisplayVisible(bool visible) { m_displayVisible.store(visible, std::memory_order_release); }\n"
        "    bool isDisplayVisible() const { return m_displayVisible.load(std::memory_order_acquire); }\n",
        "FrameBuffer.h setDisplayVisible",
    )
    patch_file(
        fb_h,
        "    bool m_shuttingDown = false;\n",
        "    bool m_shuttingDown = false;\n"
        "    std::atomic<bool> m_displayVisible{true};\n",
        "FrameBuffer.h m_displayVisible field",
    )
    patch_file(
        fb_cpp,
        "    colorBuffer->touch();\n"
        "    if (m_subWin) {\n"
        "        Post postCmd;\n"
        "        postCmd.cmd = PostCmd::Post;\n"
        "        postCmd.cb = colorBuffer.get();\n"
        "        postCmd.cbHandle = p_colorbuffer;\n"
        "        postCmd.completionCallback = std::make_unique<Post::CompletionCallback>(callback);\n"
        "        sendPostWorkerCmd(std::move(postCmd));\n"
        "        ret = AsyncResult::OK_AND_CALLBACK_SCHEDULED;\n"
        "    } else {\n"
        "        // If there is no sub-window, don't display anything, the client will\n"
        "        // rely on m_onPost to get the pixels instead.\n"
        "        ret = AsyncResult::OK_AND_CALLBACK_NOT_SCHEDULED;\n"
        "    }\n",
        "    colorBuffer->touch();\n"
        "    const bool doDisplayPost = m_subWin && m_displayVisible.load(std::memory_order_acquire);\n"
        "    if (doDisplayPost) {\n"
        "        Post postCmd;\n"
        "        postCmd.cmd = PostCmd::Post;\n"
        "        postCmd.cb = colorBuffer.get();\n"
        "        postCmd.cbHandle = p_colorbuffer;\n"
        "        postCmd.completionCallback = std::make_unique<Post::CompletionCallback>(callback);\n"
        "        sendPostWorkerCmd(std::move(postCmd));\n"
        "        ret = AsyncResult::OK_AND_CALLBACK_SCHEDULED;\n"
        "    } else {\n"
        "        // Headless or hidden OHOS window: skip host DisplayVk post so a paused\n"
        "        // OHNativeWindow never blocks SurfaceFlinger / SwappyVk fences.\n"
        "        ret = AsyncResult::OK_AND_CALLBACK_NOT_SCHEDULED;\n"
        "    }\n",
        "FrameBuffer.cpp postImpl honor m_displayVisible",
    )
    patch_file(
        fb_cpp,
        "    if (!m_subWin) {  // m_subWin is supposed to be false\n"
        "        decColorBufferRefCountLocked(p_colorbuffer);\n"
        "    }\n",
        "    if (!doDisplayPost) {  // Refcount is normally decremented by PostWorker\n"
        "        decColorBufferRefCountLocked(p_colorbuffer);\n"
        "    }\n",
        "FrameBuffer.cpp postImpl decRefCount when hidden",
    )

    # 27. Harden DisplayVk / SwapChainStateVk / PostWorkerVk / FrameBuffer::repost
    #     against close/stop races (SEGV_MAPERR in SWAPCHAIN::AcquireNextImageKHR)
    #     and OHOS surface-loss aborts/hangs.
    dvk_h = os.path.join(gfx, "host/vulkan/DisplayVk.h")
    patch_file(
        dvk_h,
        "#include <deque>",
        "#include <atomic>\n#include <deque>",
        "DisplayVk.h include atomic",
    )
    patch_file(
        dvk_h,
        "    std::unique_ptr<SwapChainStateVk> m_swapChainStateVk;\n"
        "    bool m_needToRecreateSwapChain = true;",
        "    std::unique_ptr<SwapChainStateVk> m_swapChainStateVk;\n"
        "    std::atomic<bool> m_needToRecreateSwapChain{true};\n"
        "    uint32_t m_consecutiveAcquireTimeouts = 0;",
        "DisplayVk.h atomic m_needToRecreateSwapChain",
    )
    dvk_cpp = os.path.join(gfx, "host/vulkan/DisplayVk.cpp")
    patch_file(
        dvk_cpp,
        "#include \"vulkan/vk_enum_string_helper.h\"",
        "#include \"vulkan/vk_enum_string_helper.h\"\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif",
        "DisplayVk.cpp include ohos_hang_tracker",
    )
    patch_file(
        dvk_cpp,
        "void DisplayVk::drainQueues() {\n"
        "    {\n"
        "        android::base::AutoLock lock(*m_swapChainVkQueueLock);\n"
        "        VK_CHECK(vk_util::waitForVkQueueIdleWithRetry(m_vk, m_swapChainVkQueue));\n"
        "    }\n"
        "    // We don't assume all VkCommandBuffer submitted to m_compositorVkQueueLock is always followed\n"
        "    // by another operation on the m_swapChainVkQueue. Therefore, only waiting for the\n"
        "    // m_swapChainVkQueue is not enough to guarantee all resources used are free to be destroyed.\n"
        "    {\n"
        "        android::base::AutoLock lock(*m_compositorVkQueueLock);\n"
        "        VK_CHECK(vk_util::waitForVkQueueIdleWithRetry(m_vk, m_compositorVkQueue));\n"
        "    }\n"
        "}",
        "void DisplayVk::drainQueues() {\n"
        "    {\n"
        "        android::base::AutoLock lock(*m_swapChainVkQueueLock);\n"
        "        VkResult res = vk_util::waitForVkQueueIdleWithRetry(m_vk, m_swapChainVkQueue);\n"
        "        if (res != VK_SUCCESS) {\n"
        "            ERR(\"DisplayVk::drainQueues swapChainQueue idle failed: %s\", string_VkResult(res));\n"
        "        }\n"
        "    }\n"
        "    // We don't assume all VkCommandBuffer submitted to m_compositorVkQueueLock is always followed\n"
        "    // by another operation on the m_swapChainVkQueue. Therefore, only waiting for the\n"
        "    // m_swapChainVkQueue is not enough to guarantee all resources used are free to be destroyed.\n"
        "    {\n"
        "        android::base::AutoLock lock(*m_compositorVkQueueLock);\n"
        "        VkResult res = vk_util::waitForVkQueueIdleWithRetry(m_vk, m_compositorVkQueue);\n"
        "        if (res != VK_SUCCESS) {\n"
        "            ERR(\"DisplayVk::drainQueues compositorQueue idle failed: %s\", string_VkResult(res));\n"
        "        }\n"
        "    }\n"
        "}",
        "DisplayVk::drainQueues non-abort",
    )
    patch_file(
        dvk_cpp,
        "void DisplayVk::bindToSurfaceImpl(gfxstream::DisplaySurface* surface) {\n"
        "    m_needToRecreateSwapChain = true;\n"
        "}\n\n"
        "void DisplayVk::surfaceUpdated(gfxstream::DisplaySurface* surface) {\n"
        "    m_needToRecreateSwapChain = true;\n"
        "}",
        "void DisplayVk::bindToSurfaceImpl(gfxstream::DisplaySurface* surface) {\n"
        "    m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "}\n\n"
        "void DisplayVk::surfaceUpdated(gfxstream::DisplaySurface* surface) {\n"
        "    m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "}",
        "DisplayVk::bindToSurfaceImpl atomic m_needToRecreateSwapChain",
    )
    patch_file(
        dvk_cpp,
        "    m_swapChainStateVk.reset();\n"
        "    m_needToRecreateSwapChain = true;\n"
        "}",
        "    m_swapChainStateVk.reset();\n"
        "    m_consecutiveAcquireTimeouts = 0;\n"
        "    m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "}",
        "DisplayVk::destroySwapchain atomic m_needToRecreateSwapChain",
    )
    patch_file(
        dvk_cpp,
        "    const auto* surface = getBoundSurface();\n"
        "    if (!surface) {\n"
        "        GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER))\n"
        "            << \"DisplayVk can't create VkSwapchainKHR without a VkSurfaceKHR\";\n"
        "    }\n"
        "    const auto* surfaceVk = static_cast<const DisplaySurfaceVk*>(surface->getImpl());\n\n"
        "    if (!SwapChainStateVk::validateQueueFamilyProperties(\n"
        "            m_vk, m_vkPhysicalDevice, surfaceVk->getSurface(), m_swapChainQueueFamilyIndex)) {\n"
        "        GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER))\n"
        "            << \"DisplayVk can't create VkSwapchainKHR with given VkDevice and VkSurfaceKHR.\";\n"
        "    }",
        "    const auto* surface = getBoundSurface();\n"
        "    if (!surface) {\n"
        "        ERR(\"DisplayVk can't create VkSwapchainKHR without a VkSurfaceKHR\");\n"
        "        return false;\n"
        "    }\n"
        "    const auto* surfaceVk = static_cast<const DisplaySurfaceVk*>(surface->getImpl());\n"
        "    if (!surfaceVk) {\n"
        "        ERR(\"DisplayVk::recreateSwapchain: null DisplaySurfaceVk impl\");\n"
        "        return false;\n"
        "    }\n\n"
        "    if (!SwapChainStateVk::validateQueueFamilyProperties(\n"
        "            m_vk, m_vkPhysicalDevice, surfaceVk->getSurface(), m_swapChainQueueFamilyIndex)) {\n"
        "        ERR(\"DisplayVk can't create VkSwapchainKHR with given VkDevice and VkSurfaceKHR.\");\n"
        "        return false;\n"
        "    }",
        "DisplayVk::recreateSwapchain non-abort surface checks",
    )
    patch_file(
        dvk_cpp,
        "    if (!(formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {\n"
        "        GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER))\n"
        "            << \"DisplayVk: The image format chosen for present VkImage can't be used as the color \"\n"
        "               \"attachment, and therefore can't be used as the render target of CompositorVk.\";\n"
        "    }",
        "    if (!(formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {\n"
        "        ERR(\"DisplayVk: The image format chosen for present VkImage can't be used as the color \"\n"
        "            \"attachment.\");\n"
        "        return false;\n"
        "    }",
        "DisplayVk::recreateSwapchain non-abort format check",
    )
    patch_file(
        dvk_cpp,
        "    m_inFlightFrameIndex = 0;\n"
        "    m_needToRecreateSwapChain = false;\n"
        "    return true;",
        "    m_inFlightFrameIndex = 0;\n"
        "    m_consecutiveAcquireTimeouts = 0;\n"
        "    m_needToRecreateSwapChain.store(false, std::memory_order_release);\n"
        "    return true;",
        "DisplayVk::recreateSwapchain atomic clear",
    )
    patch_file(
        dvk_cpp,
        "    const auto* surface = getBoundSurface();\n"
        "    if (!surface) {\n"
        "        ERR(\"Trying to present to non-existing surface!\");",
        "    if (!sourceImageInfo) {\n"
        "        ERR(\"DisplayVk::post called with null sourceImageInfo\");\n"
        "        return PostResult{\n"
        "            .success = true,\n"
        "            .postCompletedWaitable = completedFuture,\n"
        "        };\n"
        "    }\n\n"
        "    // Serialize against DisplaySurfaceUser::bindToSurface / unbindFromSurface so\n"
        "    // removeSubWindow() can never destroy VkSwapchainKHR/VkSurfaceKHR/OHNativeWindow\n"
        "    // while PostWorker is mid-vkAcquireNextImageKHR or vkQueuePresentKHR.\n"
        "    android::base::AutoLock surfaceLock(mMutex);\n\n"
        "    const auto* surface = getBoundSurface();\n"
        "    if (!surface) {",
        "DisplayVk::post serialize against unbindFromSurface with mMutex",
    )
    patch_file(
        dvk_cpp,
        "    if (m_needToRecreateSwapChain) {\n"
        "        INFO(\"Recreating swapchain...\");\n\n"
        "        constexpr const int kMaxRecreateSwapchainRetries = 8;\n"
        "        int retriesRemaining = kMaxRecreateSwapchainRetries;\n"
        "        while (retriesRemaining >= 0 && !recreateSwapchain()) {\n"
        "            std::this_thread::sleep_for(std::chrono::milliseconds(1));\n"
        "            --retriesRemaining;\n"
        "            INFO(\"Swapchain recreation failed, retrying...\");\n"
        "        }\n\n"
        "        if (retriesRemaining < 0) {\n"
        "            GFXSTREAM_ABORT(FatalError(ABORT_REASON_OTHER))\n"
        "                << \"Failed to create Swapchain.\"\n"
        "                << \" w:\" << surface->getWidth() << \" h:\" << surface->getHeight();\n"
        "        }\n\n"
        "        INFO(\"Recreating swapchain completed.\");\n"
        "    }\n\n"
        "    auto result = postImpl(sourceImageInfo);\n"
        "    if (!result.success) {\n"
        "        m_needToRecreateSwapChain = true;\n"
        "    }",
        "    if (m_needToRecreateSwapChain.load(std::memory_order_acquire)) {\n"
        "        INFO(\"Recreating swapchain...\");\n\n"
        "        constexpr const int kMaxRecreateSwapchainRetries = 4;\n"
        "        int retriesRemaining = kMaxRecreateSwapchainRetries;\n"
        "        while (retriesRemaining >= 0 && !recreateSwapchain()) {\n"
        "            std::this_thread::sleep_for(std::chrono::milliseconds(1));\n"
        "            --retriesRemaining;\n"
        "            INFO(\"Swapchain recreation failed, retrying...\");\n"
        "        }\n\n"
        "        if (retriesRemaining < 0) {\n"
        "            ERR(\"Failed to recreate Swapchain (w:%u h:%u) — surface closing or lost, skipping frame.\",\n"
        "                surface->getWidth(), surface->getHeight());\n"
        "            m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "            return PostResult{\n"
        "                .success = true,\n"
        "                .postCompletedWaitable = completedFuture,\n"
        "            };\n"
        "        }\n\n"
        "        INFO(\"Recreating swapchain completed.\");\n"
        "    }\n\n"
        "    auto result = postImpl(sourceImageInfo);\n"
        "    if (!result.success) {\n"
        "        m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "    }",
        "DisplayVk::post non-abort recreateSwapchain",
    )
    patch_file(
        dvk_cpp,
        "    const auto* surface = getBoundSurface();\n"
        "    if (!m_swapChainStateVk || !surface) {\n"
        "        ERR(\"Cannot post ColorBuffer: No surface bound.\");\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }",
        "    const auto* surface = getBoundSurface();\n"
        "    if (!m_swapChainStateVk || m_swapChainStateVk->getSwapChain() == VK_NULL_HANDLE || !surface) {\n"
        "        ERR(\"Cannot post ColorBuffer: No surface bound.\");\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }",
        "DisplayVk::postImpl check VK_NULL_HANDLE swapchain",
    )
    patch_file(
        dvk_cpp,
        "    if (m_freePostResources.empty()) {\n"
        "        for (auto& postResourceFutureOpt : m_postResourceFutures) {\n"
        "            if (!postResourceFutureOpt.has_value()) {\n"
        "                continue;\n"
        "            }\n"
        "            m_freePostResources.emplace_back(postResourceFutureOpt.value().get());\n"
        "            postResourceFutureOpt = std::nullopt;\n"
        "            break;\n"
        "        }\n"
        "    }\n"
        "    std::shared_ptr<PostResource> postResource = m_freePostResources.front();\n"
        "    m_freePostResources.pop_front();\n\n"
        "    VkSemaphore imageReadySem = postResource->m_swapchainImageAcquireSemaphore;\n\n"
        "    uint32_t imageIndex;\n"
        "    VkResult acquireRes =\n"
        "        m_vk.vkAcquireNextImageKHR(m_vkDevice, m_swapChainStateVk->getSwapChain(), UINT64_MAX,\n"
        "                                   imageReadySem, VK_NULL_HANDLE, &imageIndex);\n"
        "    if (shouldRecreateSwapchain(acquireRes)) {\n"
        "        return PostResult{false, std::shared_future<void>()};\n"
        "    }\n"
        "    VK_CHECK(acquireRes);",
        "    if (m_freePostResources.empty()) {\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosWaitRes(\"wait:postResourceFuture\");\n"
        "#endif\n"
        "        for (auto& postResourceFutureOpt : m_postResourceFutures) {\n"
        "            if (!postResourceFutureOpt.has_value()) {\n"
        "                continue;\n"
        "            }\n"
        "            m_freePostResources.emplace_back(postResourceFutureOpt.value().get());\n"
        "            postResourceFutureOpt = std::nullopt;\n"
        "            break;\n"
        "        }\n"
        "    }\n"
        "    if (m_freePostResources.empty()) {\n"
        "        ERR(\"DisplayVk::postImpl: no free PostResource available; recreating swapchain.\");\n"
        "        m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }\n"
        "    std::shared_ptr<PostResource> postResource = m_freePostResources.front();\n"
        "    m_freePostResources.pop_front();\n\n"
        "    VkSemaphore imageReadySem = postResource->m_swapchainImageAcquireSemaphore;\n\n"
        "    uint32_t imageIndex = 0;\n"
        "#ifdef __OHOS__\n"
        "    constexpr uint64_t kAcquireTimeoutNs = 200ULL * 1000ULL * 1000ULL;\n"
        "    svbox_hang_set_stage(\"in:vkAcquireNextImage\");\n"
        "#else\n"
        "    constexpr uint64_t kAcquireTimeoutNs = UINT64_MAX;\n"
        "#endif\n"
        "    VkResult acquireRes =\n"
        "        m_vk.vkAcquireNextImageKHR(m_vkDevice, m_swapChainStateVk->getSwapChain(), kAcquireTimeoutNs,\n"
        "                                   imageReadySem, VK_NULL_HANDLE, &imageIndex);\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_set_stage(nullptr);\n"
        "#endif\n"
        "    if (acquireRes == VK_TIMEOUT || acquireRes == VK_NOT_READY) {\n"
        "        m_freePostResources.push_front(std::move(postResource));\n"
        "        m_consecutiveAcquireTimeouts++;\n"
        "        if (m_consecutiveAcquireTimeouts >= 3) {\n"
        "            ERR(\"DisplayVk::postImpl: %u consecutive vkAcquireNextImageKHR timeouts — recreating swapchain.\",\n"
        "                m_consecutiveAcquireTimeouts);\n"
        "            m_consecutiveAcquireTimeouts = 0;\n"
        "            return PostResult{false, std::shared_future<void>()};\n"
        "        }\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }\n"
        "    if (shouldRecreateSwapchain(acquireRes)) {\n"
        "        m_freePostResources.push_front(std::move(postResource));\n"
        "        m_consecutiveAcquireTimeouts = 0;\n"
        "        return PostResult{false, std::shared_future<void>()};\n"
        "    }\n"
        "    if (acquireRes != VK_SUCCESS) {\n"
        "        m_freePostResources.push_front(std::move(postResource));\n"
        "        m_consecutiveAcquireTimeouts = 0;\n"
        "        ERR(\"DisplayVk::postImpl: vkAcquireNextImageKHR failed (%s); skipping frame.\",\n"
        "            string_VkResult(acquireRes));\n"
        "        m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }\n"
        "    m_consecutiveAcquireTimeouts = 0;\n"
        "    if (imageIndex >= m_postResourceFutures.size()) {\n"
        "        m_freePostResources.push_front(std::move(postResource));\n"
        "        ERR(\"DisplayVk::postImpl: imageIndex=%u out of range (%zu).\",\n"
        "            imageIndex, m_postResourceFutures.size());\n"
        "        m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }",
        "DisplayVk::postImpl bounded acquireNextImageKHR and non-abort error handling",
    )
    patch_file(
        dvk_cpp,
        "    {\n"
        "        android::base::AutoLock lock(*m_compositorVkQueueLock);\n"
        "        VK_CHECK(m_vk.vkQueueSubmit(m_compositorVkQueue, 1, &submitInfo, postCompleteFence));\n"
        "    }",
        "    {\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosSubStage(\"in:vkQueueSubmit(post)\");\n"
        "#endif\n"
        "        android::base::AutoLock lock(*m_compositorVkQueueLock);\n"
        "        VK_CHECK(m_vk.vkQueueSubmit(m_compositorVkQueue, 1, &submitInfo, postCompleteFence));\n"
        "    }",
        "DisplayVk::postImpl hang stage vkQueueSubmit",
    )
    patch_file(
        dvk_cpp,
        "    VkResult presentRes;\n"
        "    {\n"
        "        android::base::AutoLock lock(*m_swapChainVkQueueLock);\n"
        "        presentRes = m_vk.vkQueuePresentKHR(m_swapChainVkQueue, &presentInfo);\n"
        "    }\n"
        "    if (shouldRecreateSwapchain(presentRes)) {\n"
        "        postResourceFuture.wait();\n"
        "        return PostResult{false, std::shared_future<void>()};\n"
        "    }\n"
        "    VK_CHECK(presentRes);",
        "    VkResult presentRes;\n"
        "    {\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosPresStage(\"in:vkQueuePresent\");\n"
        "#endif\n"
        "        android::base::AutoLock lock(*m_swapChainVkQueueLock);\n"
        "        presentRes = m_vk.vkQueuePresentKHR(m_swapChainVkQueue, &presentInfo);\n"
        "    }\n"
        "    if (shouldRecreateSwapchain(presentRes)) {\n"
        "        postResourceFuture.wait();\n"
        "        return PostResult{false, std::shared_future<void>()};\n"
        "    }\n"
        "    if (presentRes != VK_SUCCESS) {\n"
        "        postResourceFuture.wait();\n"
        "        ERR(\"DisplayVk::postImpl: vkQueuePresentKHR failed (%s); skipping frame.\",\n"
        "            string_VkResult(presentRes));\n"
        "        m_needToRecreateSwapChain.store(true, std::memory_order_release);\n"
        "        return PostResult{true, std::move(completedFuture)};\n"
        "    }",
        "DisplayVk::postImpl hang stage and non-abort vkQueuePresentKHR",
    )
    patch_file(
        sc_cpp,
        "VkResult SwapChainStateVk::initSwapChainStateVk(const VkSwapchainCreateInfoKHR& swapChainCi) {\n"
        "    VkResult res = m_vk.vkCreateSwapchainKHR(m_vkDevice, &swapChainCi, nullptr, &m_vkSwapChain);\n"
        "    if (res == VK_ERROR_INITIALIZATION_FAILED) return res;\n"
        "    VK_CHECK(res);\n"
        "    uint32_t imageCount = 0;\n"
        "    VK_CHECK(m_vk.vkGetSwapchainImagesKHR(m_vkDevice, m_vkSwapChain, &imageCount, nullptr));\n"
        "    m_vkImageExtent = swapChainCi.imageExtent;\n"
        "    m_vkImages.resize(imageCount);\n"
        "    VK_CHECK(\n"
        "        m_vk.vkGetSwapchainImagesKHR(m_vkDevice, m_vkSwapChain, &imageCount, m_vkImages.data()));",
        "VkResult SwapChainStateVk::initSwapChainStateVk(const VkSwapchainCreateInfoKHR& swapChainCi) {\n"
        "    VkResult res = m_vk.vkCreateSwapchainKHR(m_vkDevice, &swapChainCi, nullptr, &m_vkSwapChain);\n"
        "    if (res != VK_SUCCESS) {\n"
        "        ERR(\"SwapChainStateVk: vkCreateSwapchainKHR failed (%s)\", string_VkResult(res));\n"
        "        m_vkSwapChain = VK_NULL_HANDLE;\n"
        "        return res;\n"
        "    }\n"
        "    uint32_t imageCount = 0;\n"
        "    res = m_vk.vkGetSwapchainImagesKHR(m_vkDevice, m_vkSwapChain, &imageCount, nullptr);\n"
        "    if (res != VK_SUCCESS || imageCount == 0) {\n"
        "        ERR(\"SwapChainStateVk: vkGetSwapchainImagesKHR(count) failed (%s)\", string_VkResult(res));\n"
        "        return res != VK_SUCCESS ? res : VK_ERROR_INITIALIZATION_FAILED;\n"
        "    }\n"
        "    m_vkImageExtent = swapChainCi.imageExtent;\n"
        "    m_vkImages.resize(imageCount);\n"
        "    res = m_vk.vkGetSwapchainImagesKHR(m_vkDevice, m_vkSwapChain, &imageCount, m_vkImages.data());\n"
        "    if (res != VK_SUCCESS) {\n"
        "        ERR(\"SwapChainStateVk: vkGetSwapchainImagesKHR(data) failed (%s)\", string_VkResult(res));\n"
        "        return res;\n"
        "    }",
        "SwapChainStateVk::initSwapChainStateVk non-abort",
    )
    patch_file(
        sc_cpp,
        "    VkBool32 presentSupport = VK_FALSE;\n"
        "    VK_CHECK(vk.vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, queueFamilyIndex, surface,\n"
        "                                                     &presentSupport));\n"
        "    return presentSupport;",
        "    VkBool32 presentSupport = VK_FALSE;\n"
        "    VkResult res = vk.vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, queueFamilyIndex,\n"
        "                                                           surface, &presentSupport);\n"
        "    if (res != VK_SUCCESS) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfaceSupportKHR failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return false;\n"
        "    }\n"
        "    return presentSupport;",
        "SwapChainStateVk::validateQueueFamilyProperties non-abort",
    )
    patch_file(
        sc_cpp,
        "    uint32_t formatCount = 0;\n"
        "    VK_CHECK(\n"
        "        vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, nullptr));\n"
        "    std::vector<VkSurfaceFormatKHR> formats(formatCount);\n"
        "    VkResult res = vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount,\n"
        "                                                           formats.data());",
        "    uint32_t formatCount = 0;\n"
        "    VkResult res =\n"
        "        vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, nullptr);\n"
        "    if (res != VK_SUCCESS || formatCount == 0) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfaceFormatsKHR(count) failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return std::nullopt;\n"
        "    }\n"
        "    std::vector<VkSurfaceFormatKHR> formats(formatCount);\n"
        "    res = vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount,\n"
        "                                                  formats.data());",
        "SwapChainStateVk::createSwapChainCi non-abort surface formats",
    )
    patch_file(
        sc_cpp,
        "        INFO(\n"
        "            \"VK_INCOMPLETE still returned by vkGetPhysicalDeviceSurfaceFormatsKHR with retry. A \"\n"
        "            \"possible driver bug.\");\n"
        "    } else {\n"
        "        VK_CHECK(res);\n"
        "    }",
        "        INFO(\n"
        "            \"VK_INCOMPLETE still returned by vkGetPhysicalDeviceSurfaceFormatsKHR with retry. A \"\n"
        "            \"possible driver bug.\");\n"
        "    } else if (res != VK_SUCCESS) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfaceFormatsKHR failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return std::nullopt;\n"
        "    }",
        "SwapChainStateVk::createSwapChainCi non-abort surface formats retry",
    )
    patch_file(
        sc_cpp,
        "    uint32_t presentModeCount = 0;\n"
        "    VK_CHECK(vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,\n"
        "                                                          &presentModeCount, nullptr));\n"
        "    std::vector<VkPresentModeKHR> presentModes_(presentModeCount);\n"
        "    VK_CHECK(vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,\n"
        "                                                          &presentModeCount, presentModes_.data()));",
        "    uint32_t presentModeCount = 0;\n"
        "    res = vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,\n"
        "                                                       &presentModeCount, nullptr);\n"
        "    if (res != VK_SUCCESS || presentModeCount == 0) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfacePresentModesKHR(count) failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return std::nullopt;\n"
        "    }\n"
        "    std::vector<VkPresentModeKHR> presentModes_(presentModeCount);\n"
        "    res = vk.vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,\n"
        "                                                       &presentModeCount, presentModes_.data());\n"
        "    if (res != VK_SUCCESS && res != VK_INCOMPLETE) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfacePresentModesKHR failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return std::nullopt;\n"
        "    }",
        "SwapChainStateVk::createSwapChainCi non-abort present modes",
    )
    patch_file(
        sc_cpp,
        "    VkSurfaceCapabilitiesKHR surfaceCaps;\n"
        "    VK_CHECK(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &surfaceCaps));",
        "    VkSurfaceCapabilitiesKHR surfaceCaps;\n"
        "    res = vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &surfaceCaps);\n"
        "    if (res != VK_SUCCESS) {\n"
        "        ERR(\"SwapChainStateVk: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (%s)\",\n"
        "            string_VkResult(res));\n"
        "        return std::nullopt;\n"
        "    }",
        "SwapChainStateVk::createSwapChainCi non-abort surface capabilities",
    )
    pwvk_cpp = os.path.join(gfx, "host/vulkan/PostWorkerVk.cpp")
    patch_file(
        pwvk_cpp,
        "        const auto imageInfo = mFb->borrowColorBufferForDisplay(cb->getHndl());\n"
        "        auto result = m_displayVk->post(imageInfo.get());",
        "        const auto imageInfo = mFb->borrowColorBufferForDisplay(cb->getHndl());\n"
        "        if (!imageInfo) {\n"
        "            return completedFuture;\n"
        "        }\n"
        "        auto result = m_displayVk->post(imageInfo.get());",
        "PostWorkerVk null-check borrowed imageInfo",
    )

    # 28. Maleoon 916 glFinish/GLsync hang prevention + EglImage::syncMutex race fix
    #     + FrameBuffer m_contextStructureLock / cleanupProcGLObjects global deadlock fix.
    tr_ifaces = os.path.join(gfx, "host/gl/glestranslator/GLcommon/include/GLcommon/TranslatorIfaces.h")
    patch_file(
        tr_ifaces,
        "#include <memory>\n#include <unordered_map>\n#include <functional>",
        "#include <memory>\n#include <mutex>\n#include <unordered_map>\n#include <functional>",
        "TranslatorIfaces.h include mutex",
    )
    patch_file(
        tr_ifaces,
        "    bool needRestore;\n    GLsync sync;\n};",
        "    bool needRestore;\n    GLsync sync;\n    mutable std::mutex syncMutex;\n};",
        "TranslatorIfaces.h EglImage::syncMutex",
    )

    egl_imp = os.path.join(gfx, "host/gl/glestranslator/EGL/EglImp.cpp")
    patch_file(
        egl_imp,
        "    if (img->sync) {\n"
        "        iface->deleteSync((GLsync)img->sync);\n"
        "        img->sync = nullptr;\n"
        "    }\n\n"
        "    if (img->isNative && !img->isImported) {",
        "    {\n"
        "        std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "        if (img->sync) {\n"
        "            iface->deleteSync((GLsync)img->sync);\n"
        "            img->sync = nullptr;\n"
        "        }\n"
        "    }\n\n"
        "    if (img->isNative && !img->isImported) {",
        "EglImp eglDestroyImageKHR protect img->sync",
    )
    patch_file(
        egl_imp,
        "    if (img->sync) {\n"
        "        iface->deleteSync((GLsync)img->sync);\n"
        "        img->sync = nullptr;\n"
        "    }\n\n"
        "    GLsync res = iface->fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "    iface->flush();\n"
        "    img->sync = res;\n"
        "    return (void*)res;",
        "    GLsync res = iface->fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "    iface->flush();\n"
        "    {\n"
        "        std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "        if (img->sync) {\n"
        "            iface->deleteSync((GLsync)img->sync);\n"
        "        }\n"
        "        img->sync = res;\n"
        "    }\n"
        "    return (void*)res;",
        "EglImp eglSetImageFenceANDROID protect img->sync",
    )

    patch_file(
        egl_imp,
        "    const GLESiface* iface = g_eglInfo->getIface(GLES_2_0);\n"
        "    GLsync res = iface->fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "    return (EGLSyncKHR)res;\n"
        "}\n\n"
        "EGLAPI EGLint EGLAPIENTRY eglClientWaitSyncKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint flags, EGLTimeKHR timeout) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "    if (!g_eglInfo->isEgl2EglSyncSafeToUse()) {\n"
        "        return EGL_CONDITION_SATISFIED_KHR;\n"
        "    }",
        "    const GLESiface* iface = g_eglInfo->getIface(GLES_2_0);\n"
        "    GLsync res = iface->fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "#ifdef __OHOS__\n"
        "    if (res) {\n"
        "        iface->flush();\n"
        "    }\n"
        "#endif\n"
        "    return (EGLSyncKHR)res;\n"
        "}\n\n"
        "EGLAPI EGLint EGLAPIENTRY eglClientWaitSyncKHR(EGLDisplay dpy, EGLSyncKHR sync, EGLint flags, EGLTimeKHR timeout) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "#ifndef __OHOS__\n"
        "    // Do NOT hold the global graphicsDriverLock across a blocking GPU fence wait:\n"
        "    // on OHOS Maleoon 916, holding graphicsDriverLock during eglClientWaitSyncKHR\n"
        "    // freezes every eglMakeCurrent / eglCreateContext / eglSwapBuffers across\n"
        "    // SurfaceFlinger, system_server (causing Watchdog kill), and all apps.\n"
        "    android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "#endif\n"
        "    if (!g_eglInfo->isEgl2EglSyncSafeToUse()) {\n"
        "        return EGL_CONDITION_SATISFIED_KHR;\n"
        "    }",
        "EglImp OHOS flush eglCreateSyncKHR and do not hold graphicsDriverLock in eglClientWaitSyncKHR",
    )

    gles2_imp = os.path.join(gfx, "host/gl/glestranslator/GLES_V2/GLESv2Imp.cpp")
    patch_file(
        gles2_imp,
        "GL_APICALL void  GL_APIENTRY glFinish(void){\n"
        "    GET_CTX();\n"
        "    ctx->dispatcher().glFinish();\n"
        "}",
        "GL_APICALL void  GL_APIENTRY glFinish(void){\n"
        "    GET_CTX_V2();\n"
        "#ifdef __OHOS__\n"
        "    // Maleoon 916 (libhvgr_v210.so) glFinish() can block indefinitely in sem_timedwait\n"
        "    // on a stalled context during WebView/surface teardown. A fence sync + flush +\n"
        "    // bounded glClientWaitSync provides identical completion semantics (~0.15ms normal)\n"
        "    // while guaranteeing bounded recovery instead of hanging the RenderThread forever.\n"
        "    if (ctx->dispatcher().glFenceSync && ctx->dispatcher().glClientWaitSync &&\n"
        "        ctx->dispatcher().glDeleteSync) {\n"
        "        GLsync fence = ctx->dispatcher().glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "        if (fence) {\n"
        "            ctx->dispatcher().glFlush();\n"
        "            GLenum waitRes = ctx->dispatcher().glClientWaitSync(\n"
        "                fence, GL_SYNC_FLUSH_COMMANDS_BIT, 250000000ULL);\n"
        "            ctx->dispatcher().glDeleteSync(fence);\n"
        "            if (waitRes == GL_TIMEOUT_EXPIRED || waitRes == GL_WAIT_FAILED) {\n"
        "                GLenum resetSt = ctx->dispatcher().glGetGraphicsResetStatusEXT\n"
        "                    ? ctx->dispatcher().glGetGraphicsResetStatusEXT()\n"
        "                    : 0;\n"
        "                GLuint curProg = ctx->getCurrentProgram();\n"
        "                GLuint drawFbo = ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER);\n"
        "                GLuint readFbo = ctx->getFramebufferBinding(GL_READ_FRAMEBUFFER);\n"
        "                ERR(\"GLESv2 glFinish: Maleoon fence wait returned 0x%x after 250ms; resetStatus=0x%x curProg=%u drawFbo=%u readFbo=%u\",\n"
        "                    static_cast<unsigned>(waitRes), static_cast<unsigned>(resetSt),\n"
        "                    curProg, drawFbo, readFbo);\n"
        "                uint32_t lastProg = svbox_hang_dump_thread_history(\"GLESv2::glFinish-timeout\");\n"
        "                static std::atomic<int> sShaderDumps{0};\n"
        "                if (ctx->shareGroup().get() && sShaderDumps.fetch_add(1) < 2) {\n"
        "                    uint32_t progs[18] = {};\n"
        "                    size_t nProgs = svbox_hang_collect_gl_progs(progs, 16);\n"
        "                    auto appendUnique = [&](uint32_t p) {\n"
        "                        if (!p || nProgs >= 18) return;\n"
        "                        for (size_t j = 0; j < nProgs; ++j) {\n"
        "                            if (progs[j] == p) return;\n"
        "                        }\n"
        "                        progs[nProgs++] = p;\n"
        "                    };\n"
        "                    appendUnique(lastProg);\n"
        "                    appendUnique(curProg);\n"
        "                    const char* dumpPath = std::getenv(\"SVBOX_HUNG_SHADER_DUMP\");\n"
        "                    FILE* fp = (dumpPath && dumpPath[0]) ? std::fopen(dumpPath, \"a\") : nullptr;\n"
        "                    if (fp) {\n"
        "                        std::fprintf(fp, \"\\n=== GLESv2::glFinish timeout curProg=%u drawFbo=%u readFbo=%u progs=%zu ===\\n\",\n"
        "                                     curProg, drawFbo, readFbo, nProgs);\n"
        "                        for (size_t pi = 0; pi < nProgs; ++pi) {\n"
        "                            GLuint targetProg = progs[pi];\n"
        "                            ObjectDataPtr pObj = ctx->shareGroup()->getObjectDataPtr(\n"
        "                                NamedObjectType::SHADER_OR_PROGRAM, targetProg);\n"
        "                            if (!pObj.get() || pObj->getDataType() != PROGRAM_DATA) continue;\n"
        "                            ProgramData* pData = static_cast<ProgramData*>(pObj.get());\n"
        "                            GLuint shIds[2] = { pData->getAttachedVertexShader(),\n"
        "                                                pData->getAttachedFragmentShader() };\n"
        "                            const char* shTags[2] = { \"VS\", \"FS\" };\n"
        "                            for (int si = 0; si < 2; ++si) {\n"
        "                                if (!shIds[si]) continue;\n"
        "                                ObjectDataPtr sObj = ctx->shareGroup()->getObjectDataPtr(\n"
        "                                    NamedObjectType::SHADER_OR_PROGRAM, shIds[si]);\n"
        "                                if (!sObj.get() || sObj->getDataType() != SHADER_DATA) continue;\n"
        "                                const std::string& src =\n"
        "                                    static_cast<ShaderParser*>(sObj.get())->getOriginalSrc();\n"
        "                                std::fprintf(fp, \"--- prog=%u %s(id=%u len=%zu) ---\\n%s\\n\",\n"
        "                                             targetProg, shTags[si], shIds[si], src.size(), src.c_str());\n"
        "                            }\n"
        "                        }\n"
        "                        std::fflush(fp);\n"
        "                        std::fclose(fp);\n"
        "                        ERR(\"[GL-SHADER] dumped %zu programs to %s\", nProgs, dumpPath);\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "            return;\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    ctx->dispatcher().glFinish();\n"
        "}",
        "GLESv2Imp OHOS bounded fence glFinish",
    )
    patch_file(
        gles2_imp,
        "                if (img->sync) {\n"
        "                    // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                    ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "                }",
        "                {\n"
        "                    std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "                    if (img->sync) {\n"
        "                        // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                        ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "                    }\n"
        "                }",
        "GLESv2Imp native glEGLImageTargetTexture2DOES syncMutex",
    )
    patch_file(
        gles2_imp,
        "            if (img->sync) {\n"
        "                // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "            }",
        "            {\n"
        "                std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "                if (img->sync) {\n"
        "                    // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                    ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "                }\n"
        "            }",
        "GLESv2Imp non-native glEGLImageTargetTexture2DOES syncMutex",
    )

    gles1_imp = os.path.join(gfx, "host/gl/glestranslator/GLES_CM/GLEScmImp.cpp")
    patch_file(
        gles1_imp,
        "GL_API void GL_APIENTRY  glFinish( void) {\n"
        "    GET_CTX()\n"
        "    GLES_CM_TRACE()\n"
        "    ctx->dispatcher().glFinish();\n"
        "}",
        "GL_API void GL_APIENTRY  glFinish( void) {\n"
        "    GET_CTX()\n"
        "    GLES_CM_TRACE()\n"
        "#ifdef __OHOS__\n"
        "    if (ctx->dispatcher().glFenceSync && ctx->dispatcher().glClientWaitSync &&\n"
        "        ctx->dispatcher().glDeleteSync) {\n"
        "        GLsync fence = ctx->dispatcher().glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);\n"
        "        if (fence) {\n"
        "            ctx->dispatcher().glFlush();\n"
        "            GLenum waitRes = ctx->dispatcher().glClientWaitSync(\n"
        "                fence, GL_SYNC_FLUSH_COMMANDS_BIT, 250000000ULL);\n"
        "            ctx->dispatcher().glDeleteSync(fence);\n"
        "            if (waitRes == GL_TIMEOUT_EXPIRED || waitRes == GL_WAIT_FAILED) {\n"
        "                ERR(\"GLESv1 glFinish: Maleoon fence wait returned 0x%x after 250ms; recovering\",\n"
        "                    static_cast<unsigned>(waitRes));\n"
        "            }\n"
        "            return;\n"
        "        }\n"
        "    }\n"
        "#endif\n"
        "    ctx->dispatcher().glFinish();\n"
        "}",
        "GLEScmImp OHOS bounded fence glFinish",
    )
    patch_file(
        gles1_imp,
        "            if (img->sync) {\n"
        "                // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "            }",
        "            {\n"
        "                std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "                if (img->sync) {\n"
        "                    // insert gpu side fence to make sure we are done with any blit ops.\n"
        "                    ctx->dispatcher().glWaitSync(img->sync, 0, GL_TIMEOUT_IGNORED);\n"
        "                }\n"
        "            }",
        "GLEScmImp glEGLImageTargetTexture2DOES syncMutex",
    )

    gles30_imp = os.path.join(gfx, "host/gl/glestranslator/GLES_V2/GLESv30Imp.cpp")
    patch_file(
        gles30_imp,
        "static GLenum internal_glClientWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2_RET(GL_WAIT_FAILED);\n"
        "    if (!ctx->dispatcher().glFenceSync) {\n"
        "        return GL_ALREADY_SIGNALED;\n"
        "    }\n"
        "    GLenum glClientWaitSyncRET = ctx->dispatcher().glClientWaitSync(wait_on, flags, timeout);\n"
        "    return glClientWaitSyncRET;\n"
        "}",
        "static GLenum internal_glClientWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2_RET(GL_WAIT_FAILED);\n"
        "    if (!ctx->dispatcher().glFenceSync) {\n"
        "        return GL_ALREADY_SIGNALED;\n"
        "    }\n"
        "#ifdef __OHOS__\n"
        "    // Cap multi-second/infinite waits on Maleoon 916 for BOTH glClientWaitSync and\n"
        "    // eglClientWaitSyncKHR (which calls internal_glClientWaitSync directly via GLESiface).\n"
        "    const bool infiniteWait = (timeout == GL_TIMEOUT_IGNORED || timeout > 10000000000ULL);\n"
        "    const GLuint64 cappedTimeout = (timeout > 1000000000ULL) ? 1000000000ULL : timeout;\n"
        "    GLenum glClientWaitSyncRET = ctx->dispatcher().glClientWaitSync(wait_on, flags, cappedTimeout);\n"
        "    if (glClientWaitSyncRET == GL_TIMEOUT_EXPIRED && cappedTimeout >= 1000000000ULL) {\n"
        "        ERR(\"internal_glClientWaitSync: Maleoon sync %p timed out after 1000ms (origTimeout=%llu); recovering\",\n"
        "            wait_on, static_cast<unsigned long long>(timeout));\n"
        "        if (infiniteWait) {\n"
        "            return GL_CONDITION_SATISFIED;\n"
        "        }\n"
        "    }\n"
        "    return glClientWaitSyncRET;\n"
        "#else\n"
        "    GLenum glClientWaitSyncRET = ctx->dispatcher().glClientWaitSync(wait_on, flags, timeout);\n"
        "    return glClientWaitSyncRET;\n"
        "#endif\n"
        "}",
        "GLESv30Imp OHOS cap internal_glClientWaitSync timeout and log via ERR",
    )
    patch_file(
        gles30_imp,
        "GL_APICALL GLsync GL_APIENTRY glFenceSync(GLenum condition, GLbitfield flags) {\n"
        "    GET_CTX_V2_RET(0);\n\n"
        "    android::base::AutoLock lock(sSyncs()->lock());\n"
        "    GLsync hostSync = internal_glFenceSync(condition, flags);\n"
        "    GLsync guestSync = sSyncs()->create(hostSync);\n"
        "    return guestSync;\n"
        "}\n\n"
        "GL_APICALL GLenum GL_APIENTRY glClientWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2_RET(GL_WAIT_FAILED);\n"
        "    GLint err = GL_NO_ERROR;\n\n"
        "    android::base::AutoLock lock(sSyncs()->lock());\n"
        "    GLsync hostSync = sSyncs()->lookupWithError(wait_on, &err);\n"
        "    RET_AND_SET_ERROR_IF(err != GL_NO_ERROR, err, GL_WAIT_FAILED);\n"
        "    return internal_glClientWaitSync(hostSync, flags, timeout);\n"
        "}",
        "GL_APICALL GLsync GL_APIENTRY glFenceSync(GLenum condition, GLbitfield flags) {\n"
        "    GET_CTX_V2_RET(0);\n\n"
        "    GLsync hostSync = internal_glFenceSync(condition, flags);\n"
        "#ifdef __OHOS__\n"
        "    // Ensure the sync command is visible in the GPU stream before another\n"
        "    // RenderThread can call glWaitSync/glClientWaitSync on it across contexts.\n"
        "    if (hostSync) {\n"
        "        ctx->dispatcher().glFlush();\n"
        "    }\n"
        "#endif\n"
        "    android::base::AutoLock lock(sSyncs()->lock());\n"
        "    GLsync guestSync = sSyncs()->create(hostSync);\n"
        "    return guestSync;\n"
        "}\n\n"
        "GL_APICALL GLenum GL_APIENTRY glClientWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2_RET(GL_WAIT_FAILED);\n"
        "    GLint err = GL_NO_ERROR;\n\n"
        "    GLsync hostSync = nullptr;\n"
        "    {\n"
        "        android::base::AutoLock lock(sSyncs()->lock());\n"
        "        hostSync = sSyncs()->lookupWithError(wait_on, &err);\n"
        "    }\n"
        "    RET_AND_SET_ERROR_IF(err != GL_NO_ERROR, err, GL_WAIT_FAILED);\n"
        "    return internal_glClientWaitSync(hostSync, flags, timeout);\n"
        "}",
        "GLESv30Imp OHOS flush glFenceSync and unlock glClientWaitSync",
    )

    rc_impl = os.path.join(gfx, "host/RenderChannelImpl.cpp")
    patch_file(
        rc_impl,
        "RenderChannelImpl::~RenderChannelImpl() {\n"
        "    // Make sure the render thread is stopped before the channel is gone.\n"
        "    mRenderThread->waitForFinished();\n"
        "    {\n"
        "        AutoLock lock(*graphicsDriverLock());\n"
        "        mRenderThread->sendExitSignal();\n"
        "        mRenderThread->wait();\n"
        "    }\n"
        "}",
        "RenderChannelImpl::~RenderChannelImpl() {\n"
        "    // Make sure the render thread is stopped before the channel is gone.\n"
        "    mRenderThread->waitForFinished();\n"
        "    {\n"
        "#ifndef __OHOS__\n"
        "        AutoLock lock(*graphicsDriverLock());\n"
        "#endif\n"
        "        mRenderThread->sendExitSignal();\n"
        "        mRenderThread->wait();\n"
        "    }\n"
        "#ifndef _WIN32\n"
        "    if (mDirectReadFd >= 0) {\n"
        "        ::close(mDirectReadFd);\n"
        "        mDirectReadFd = -1;\n"
        "    }\n"
        "#endif\n"
        "    if (mDirectCloseCallback) {\n"
        "        auto cb = std::move(mDirectCloseCallback);\n"
        "        cb();\n"
        "    }\n"
        "}",
        "RenderChannelImpl OHOS skip graphicsDriverLock & close DirectReadFd",
    )

    fb_h = os.path.join(gfx, "host/FrameBuffer.h")
    patch_file(
        fb_h,
        "    void lockContextStructureRead() { m_contextStructureLock.lockRead(); }\n"
        "    void unlockContextStructureRead() { m_contextStructureLock.unlockRead(); }",
        "#ifdef __OHOS__\n"
        "    // m_contextStructureLock is a 2016 Linux NVIDIA Quadro K2200 GLX workaround.\n"
        "    // All m_contexts accesses already hold FrameBuffer::m_lock; taking a global rwlock\n"
        "    // read-lock across GLES decoding turns any single slow/stalled app RenderThread into\n"
        "    // a global FrameBuffer::m_lock deadlock freezing SurfaceFlinger and all apps.\n"
        "    void lockContextStructureRead() {}\n"
        "    void unlockContextStructureRead() {}\n"
        "#else\n"
        "    void lockContextStructureRead() { m_contextStructureLock.lockRead(); }\n"
        "    void unlockContextStructureRead() { m_contextStructureLock.unlockRead(); }\n"
        "#endif",
        "FrameBuffer.h OHOS disable NVIDIA GLX m_contextStructureLock read lock",
    )
    patch_file(
        fb_cpp,
        "void FrameBuffer::cleanupProcGLObjects(uint64_t puid) {\n"
        "    bool renderThreadWithThisPuidExists = false;\n\n"
        "    do {\n"
        "        renderThreadWithThisPuidExists = false;\n"
        "        RenderThreadInfo::forAllRenderThreadInfos(\n"
        "            [puid, &renderThreadWithThisPuidExists](RenderThreadInfo* i) {\n"
        "            if (i->m_puid == puid) {\n"
        "                renderThreadWithThisPuidExists = true;\n"
        "            }\n"
        "        });\n"
        "        android::base::sleepUs(10000);\n"
        "    } while (renderThreadWithThisPuidExists);",
        "void FrameBuffer::cleanupProcGLObjects(uint64_t puid) {\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_thread_set_info(\"ProcessCleanup\", puid);\n"
        "    svbox_hang::Scope ohosCleanScope(\"cleanup\", static_cast<uint32_t>(puid));\n"
        "#endif\n"
        "    bool renderThreadWithThisPuidExists = false;\n"
        "#ifdef __OHOS__\n"
        "    int waitIters = 0;\n"
        "    constexpr int kMaxWaitIters = 500; // 5s upper bound so one stuck thread never starves cleanup\n"
        "#endif\n\n"
        "    do {\n"
        "        renderThreadWithThisPuidExists = false;\n"
        "        RenderThreadInfo::forAllRenderThreadInfos(\n"
        "            [puid, &renderThreadWithThisPuidExists](RenderThreadInfo* i) {\n"
        "            if (i->m_puid == puid) {\n"
        "                renderThreadWithThisPuidExists = true;\n"
        "            }\n"
        "        });\n"
        "#ifdef __OHOS__\n"
        "        if (renderThreadWithThisPuidExists && ++waitIters >= kMaxWaitIters) {\n"
        "            ERR(\"cleanupProcGLObjects(puid=%llu): timed out waiting for RenderThread after 5s; deferring cleanup\",\n"
        "                static_cast<unsigned long long>(puid));\n"
        "            return;\n"
        "        }\n"
        "#endif\n"
        "        android::base::sleepUs(10000);\n"
        "    } while (renderThreadWithThisPuidExists);",
        "FrameBuffer.cpp OHOS bound cleanupProcGLObjects wait loop",
    )
    # Guard all 4 m_contextStructureLock write locks in FrameBuffer.cpp with #ifndef __OHOS__
    with open(fb_cpp, "r", encoding="utf-8") as f:
        fb_src = f.read()
    old_wl = "    android::base::AutoWriteLock contextLock(m_contextStructureLock);"
    new_wl = "#ifndef __OHOS__\n    android::base::AutoWriteLock contextLock(m_contextStructureLock);\n#endif"
    if new_wl not in fb_src and old_wl in fb_src:
        fb_src = fb_src.replace(old_wl, new_wl)
        with open(fb_cpp, "w", encoding="utf-8") as f:
            f.write(fb_src)
        print("[patch] applied: FrameBuffer.cpp OHOS skip NVIDIA GLX m_contextStructureLock write locks")
    else:
        print("[patch] already applied: FrameBuffer.cpp OHOS skip NVIDIA GLX m_contextStructureLock write locks")

    # 29. Maleoon 916 WebView/2FA freeze root fix + video/RGB888 upload fix + GL/Vk sync safety:
    #     - Disable GL_EXT_shader_framebuffer_fetch on __OHOS__ (triggers Maleoon 916 GPU hang
    #       in Chromium/Skia WebView shaders during Google 2FA).
    #     - ColorBufferGl::subUpdateFromFrameworkFormat: do not reformat imported OH_NativeBuffer
    #       EGLImages; expand 3-byte RGB888 -> 4-byte RGBA8888 (A=255) for RGBA8 EGLImage backings;
    #       log glTexSubImage2D errors via ERR().
    #     - ColorBufferGl::waitSync + eglWaitImageFenceANDROID: look up EglImage handle under
    #       img->syncMutex instead of passing raw unowned GLsync pointer (prevents UAF).
    #     - FrameBuffer::decColorBufferRefCountLocked: destroy ColorBuffer after releasing map lock.
    #     - VkCommonOperations::teardownVkColorBufferLocked: bounded fence wait instead of unbounded
    #       vkQueueWaitIdle.
    #     - GLESv30Imp: guard null hostSync in internal_glWaitSync and release sSyncs()->lock()
    #       before internal_glWaitSync; log GLESv2 glCompileShader failures via ERR().
    gles_ctx = os.path.join(gfx, "host/gl/glestranslator/GLcommon/GLEScontext.cpp")
    patch_file(
        gles_ctx,
        "    // b/203446380\n"
        "    // Does not really work on hardware GPUs\n"
        "    if (strstr(cstring,\"GL_EXT_shader_framebuffer_fetch\")!=NULL\n"
        "            && isGles2Gles()) {\n"
        "        glSupport.ext_GL_EXT_shader_framebuffer_fetch = true;\n"
        "    }",
        "    // b/203446380\n"
        "    // Does not really work on hardware GPUs\n"
        "#ifndef __OHOS__\n"
        "    if (strstr(cstring,\"GL_EXT_shader_framebuffer_fetch\")!=NULL\n"
        "            && isGles2Gles()) {\n"
        "        glSupport.ext_GL_EXT_shader_framebuffer_fetch = true;\n"
        "    }\n"
        "#endif",
        "GLEScontext OHOS disable GL_EXT_shader_framebuffer_fetch",
    )

    cb_gl_cpp = os.path.join(gfx, "host/gl/ColorBufferGl.cpp")
    patch_file(
        cb_gl_cpp,
        "    if (m_needFormatCheck) {\n"
        "        if (p_type != m_type || p_format != m_format) {\n"
        "            reformat((GLint)p_format, p_type);\n"
        "        }\n"
        "        m_needFormatCheck = false;\n"
        "    }",
        "    if (m_needFormatCheck) {\n"
        "        if (!m_importedMemory && (p_type != m_type || p_format != m_format)) {\n"
        "            reformat((GLint)p_format, p_type);\n"
        "        }\n"
        "        m_needFormatCheck = false;\n"
        "    }",
        "ColorBufferGl::subUpdate skip reformat on imported OH_NativeBuffer",
    )
    patch_file(
        cb_gl_cpp,
        "    } else {\n"
        "        s_gles2.glBindTexture(GL_TEXTURE_2D, m_tex);\n"
        "        s_gles2.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);\n\n"
        "        s_gles2.glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, p_unsizedFormat,\n"
        "                                p_type, pixels);\n"
        "    }",
        "    } else {\n"
        "        if (width <= 0 || height <= 0 || !pixels) {\n"
        "            return true;\n"
        "        }\n"
        "        s_gles2.glBindTexture(GL_TEXTURE_2D, m_tex);\n"
        "        s_gles2.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);\n\n"
        "#ifdef __OHOS__\n"
        "        // On OHOS Vulkan mode, VkEmulation backs GL_RGB/GL_RGB8 ColorBuffers with\n"
        "        // VK_FORMAT_R8G8B8A8_UNORM OH_NativeBuffer (imported via EGL_NATIVE_BUFFER_OHOS).\n"
        "        // OpenGL ES 3.0 rejects glTexSubImage2D(..., GL_RGB, GL_UNSIGNED_BYTE, ...) on\n"
        "        // an RGBA8 EGLImage with GL_INVALID_OPERATION (silently dropping every video\n"
        "        // frame into all-black pixels). Expand 3-byte RGB888 to 4-byte RGBA8888 (A=255).\n"
        "        const bool ohosRgbIntoRgbaBacking =\n"
        "            m_importedMemory &&\n"
        "            (m_internalFormat == GL_RGB || m_sizedInternalFormat == GL_RGB8) &&\n"
        "            (p_unsizedFormat == GL_RGB) &&\n"
        "            (p_type == GL_UNSIGNED_BYTE);\n"
        "        if (ohosRgbIntoRgbaBacking) {\n"
        "            const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);\n"
        "            std::vector<uint8_t> rgbaBuf(pixelCount * 4);\n"
        "            const uint8_t* src = static_cast<const uint8_t*>(pixels);\n"
        "            uint8_t* dst = rgbaBuf.data();\n"
        "            for (size_t i = 0; i < pixelCount; ++i) {\n"
        "                dst[0] = src[0];\n"
        "                dst[1] = src[1];\n"
        "                dst[2] = src[2];\n"
        "                dst[3] = 255;\n"
        "                src += 3;\n"
        "                dst += 4;\n"
        "            }\n"
        "            s_gles2.glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, GL_RGBA,\n"
        "                                    GL_UNSIGNED_BYTE, rgbaBuf.data());\n"
        "        } else\n"
        "#endif\n"
        "        {\n"
        "            s_gles2.glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, p_unsizedFormat,\n"
        "                                    p_type, pixels);\n"
        "        }\n"
        "#ifdef __OHOS__\n"
        "        GLenum uploadErr = s_gles2.glGetError();\n"
        "        if (uploadErr != GL_NO_ERROR) {\n"
        "            static int sUploadErrLogs = 0;\n"
        "            if (sUploadErrLogs < 8) {\n"
        "                ++sUploadErrLogs;\n"
        "                ERR(\"ColorBufferGl::subUpdate(hndl=%u): glTexSubImage2D err=0x%x \"\n"
        "                    \"imported=%d intFmt=0x%x sizedFmt=0x%x pFmt=0x%x pType=0x%x rect=(%d,%d %dx%d)\",\n"
        "                    mHndl, uploadErr, m_importedMemory ? 1 : 0, m_internalFormat,\n"
        "                    m_sizedInternalFormat, p_unsizedFormat, p_type, x, y, width, height);\n"
        "            }\n"
        "        }\n"
        "#endif\n"
        "    }",
        "ColorBufferGl::subUpdate OHOS RGB888->RGBA8888 expansion and error logging",
    )
    patch_file(
        cb_gl_cpp,
        "void ColorBufferGl::waitSync(bool debug) {\n"
        "    if (debug) fprintf(stderr, \"%s: %u sync %p\\n\", __func__, getHndl(), m_sync);\n"
        "    if (m_sync) {\n"
        "        s_egl.eglWaitImageFenceANDROID(m_display, m_sync);\n"
        "    }\n"
        "}",
        "void ColorBufferGl::waitSync(bool debug) {\n"
        "    if (debug) fprintf(stderr, \"%s: %u sync %p\\n\", __func__, getHndl(), m_sync);\n"
        "#ifdef __OHOS__\n"
        "    // Pass the EGLImage handle rather than the raw unowned GLsync pointer so\n"
        "    // eglWaitImageFenceANDROID can lock img->syncMutex safely (avoiding UAF\n"
        "    // when another thread replaces/deletes img->sync).\n"
        "    if (m_eglImage) {\n"
        "        s_egl.eglWaitImageFenceANDROID(m_display, (void*)m_eglImage);\n"
        "    }\n"
        "#else\n"
        "    if (m_sync) {\n"
        "        s_egl.eglWaitImageFenceANDROID(m_display, m_sync);\n"
        "    }\n"
        "#endif\n"
        "}",
        "ColorBufferGl::waitSync pass m_eglImage handle under syncMutex",
    )
    patch_file(
        egl_imp,
        "EGLAPI void EGLAPIENTRY eglWaitImageFenceANDROID(EGLDisplay dpy, void* fence) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    const GLESiface* iface = g_eglInfo->getIface(GLES_2_0);\n"
        "    iface->waitSync((GLsync)fence, 0, -1);\n"
        "}",
        "EGLAPI void EGLAPIENTRY eglWaitImageFenceANDROID(EGLDisplay dpy, void* fence) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    const GLESiface* iface = g_eglInfo->getIface(GLES_2_0);\n"
        "#ifdef __OHOS__\n"
        "    unsigned int imagehndl = SafeUIntFromPointer(fence);\n"
        "    ImagePtr img = getEGLImage(imagehndl);\n"
        "    if (!img) return;\n"
        "    std::lock_guard<std::mutex> syncLk(img->syncMutex);\n"
        "    if (img->sync) {\n"
        "        iface->waitSync((GLsync)img->sync, 0, -1);\n"
        "    }\n"
        "#else\n"
        "    iface->waitSync((GLsync)fence, 0, -1);\n"
        "#endif\n"
        "}",
        "EglImp eglWaitImageFenceANDROID lookup EGLImage under syncMutex",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::decColorBufferRefCountLocked(HandleType p_colorbuffer) {\n"
        "    AutoLock colorBufferMapLock(m_colorBufferMapLock);\n"
        "    const auto& it = m_colorbuffers.find(p_colorbuffer);\n"
        "    if (it != m_colorbuffers.end()) {\n"
        "        it->second.refcount -= 1;\n"
        "        if (it->second.refcount == 0) {\n"
        "            m_colorbuffers.erase(p_colorbuffer);\n"
        "            return true;\n"
        "        }\n"
        "    }\n"
        "    return false;\n"
        "}",
        "bool FrameBuffer::decColorBufferRefCountLocked(HandleType p_colorbuffer) {\n"
        "    ColorBufferPtr deadCb;\n"
        "    {\n"
        "        AutoLock colorBufferMapLock(m_colorBufferMapLock);\n"
        "        const auto& it = m_colorbuffers.find(p_colorbuffer);\n"
        "        if (it != m_colorbuffers.end()) {\n"
        "            it->second.refcount -= 1;\n"
        "            if (it->second.refcount == 0) {\n"
        "                deadCb = std::move(it->second.cb);\n"
        "                m_colorbuffers.erase(it);\n"
        "                // Destroy deadCb after releasing m_colorBufferMapLock.\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return deadCb != nullptr;\n"
        "}",
        "FrameBuffer::decColorBufferRefCountLocked destroy deadCb outside map lock",
    )
    patch_file(
        vkops,
        "    if (infoPtr->initialized) {\n"
        "        auto& info = *infoPtr;\n"
        "        {\n"
        "            android::base::AutoLock queueLock(*mQueueLock);\n"
        "            VK_CHECK(vk->vkQueueWaitIdle(mQueue));\n"
        "        }",
        "    if (infoPtr->initialized) {\n"
        "        auto& info = *infoPtr;\n"
        "#ifdef __OHOS__\n"
        "        {\n"
        "            svbox_hang::StageScope ohosTdStage(\"in:teardownVkCB(wait)\");\n"
        "            VkFenceCreateInfo fenceCi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};\n"
        "            VkFence waitFence = VK_NULL_HANDLE;\n"
        "            if (vk->vkCreateFence(mDevice, &fenceCi, nullptr, &waitFence) == VK_SUCCESS) {\n"
        "                VkResult subRes;\n"
        "                {\n"
        "                    android::base::AutoLock queueLock(*mQueueLock);\n"
        "                    subRes = vk->vkQueueSubmit(mQueue, 0, nullptr, waitFence);\n"
        "                }\n"
        "                if (subRes == VK_SUCCESS) {\n"
        "                    VkResult waitRes =\n"
        "                        vk->vkWaitForFences(mDevice, 1, &waitFence, VK_TRUE, 1500000000ULL);\n"
        "                    if (waitRes == VK_SUCCESS) {\n"
        "                        vk->vkDestroyFence(mDevice, waitFence, nullptr);\n"
        "                    } else {\n"
        "                        ERR(\"teardownVkColorBufferLocked(cb=%u): Maleoon queue wait returned %d after 1500ms; recovering\",\n"
        "                            colorBufferHandle, static_cast<int>(waitRes));\n"
        "                    }\n"
        "                } else {\n"
        "                    vk->vkDestroyFence(mDevice, waitFence, nullptr);\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "#else\n"
        "        {\n"
        "            android::base::AutoLock queueLock(*mQueueLock);\n"
        "            VK_CHECK(vk->vkQueueWaitIdle(mQueue));\n"
        "        }\n"
        "#endif",
        "VkCommonOperations::teardownVkColorBufferLocked bounded fence wait on OHOS",
    )
    patch_file(
        gles30_imp,
        "static void internal_glWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2();\n"
        "    if (!ctx->dispatcher().glFenceSync) {\n"
        "        return;\n"
        "    }",
        "static void internal_glWaitSync(GLsync wait_on, GLbitfield flags, GLuint64 timeout) {\n"
        "    GET_CTX_V2();\n"
        "    if (!ctx->dispatcher().glFenceSync || !wait_on) {\n"
        "        return;\n"
        "    }",
        "GLESv30Imp internal_glWaitSync null guard",
    )
    patch_file(
        gles30_imp,
        "    android::base::AutoLock lock(sSyncs()->lock());\n"
        "    GLsync hostSync = sSyncs()->lookupWithError(wait_on, &err);\n"
        "    SET_ERROR_IF(err != GL_NO_ERROR, err);\n"
        "    internal_glWaitSync(hostSync, flags, timeout);",
        "    GLsync hostSync = nullptr;\n"
        "    {\n"
        "        android::base::AutoLock lock(sSyncs()->lock());\n"
        "        hostSync = sSyncs()->lookupWithError(wait_on, &err);\n"
        "    }\n"
        "    SET_ERROR_IF(err != GL_NO_ERROR, err);\n"
        "    internal_glWaitSync(hostSync, flags, timeout);",
        "GLESv30Imp glWaitSync release sSyncs lock before wait",
    )
    patch_file(
        gles2_imp,
        "            ctx->dispatcher().glGetShaderiv(globalShaderName,GL_COMPILE_STATUS,&compileStatus);\n"
        "            sp->setCompileStatus(compileStatus == GL_FALSE ? false : true);\n"
        "        } else {",
        "            ctx->dispatcher().glGetShaderiv(globalShaderName,GL_COMPILE_STATUS,&compileStatus);\n"
        "            sp->setCompileStatus(compileStatus == GL_FALSE ? false : true);\n"
        "#ifdef __OHOS__\n"
        "            if (compileStatus == GL_FALSE) {\n"
        "                static int sCompileFailLogs = 0;\n"
        "                if (sCompileFailLogs < 10) {\n"
        "                    ++sCompileFailLogs;\n"
        "                    ERR(\"GLESv2 glCompileShader FAILED (shader=%u host=%u): %.320s\",\n"
        "                        shader, globalShaderName, infoLog ? infoLog : \"\");\n"
        "                }\n"
        "            }\n"
        "#endif\n"
        "        } else {",
        "GLESv2Imp log shader compile failures via ERR",
    )

    # 30. Lightweight lock-free hang-tracker instrumentation across gfxstream host threads
    #     (RenderThread, PostWorker, SyncThread, ProcessCleanup, FrameBuffer, EglImp,
    #     GLESv2/v30, VkDecoder, VkDecoderGlobalState, gles2_dec, renderControl_dec).
    patch_file(
        fb_cpp,
        "#include \"vulkan/VkDecoderGlobalState.h\"\n",
        "#include \"vulkan/VkDecoderGlobalState.h\"\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#define OHOS_FB_LOCK(var, site) \\\n"
        "    svbox_hang_set_stage(\"wait:fbLock/\" site); \\\n"
        "    AutoLock var(m_lock); \\\n"
        "    svbox_hang::LockOwnerScope var##_owner(svbox_hang::kFrameBufferLock, site); \\\n"
        "    svbox_hang::StageScope var##_stage(\"in:fb/\" site)\n"
        "#else\n"
        "#define OHOS_FB_LOCK(var, site) AutoLock var(m_lock)\n"
        "#endif\n",
        "FrameBuffer.cpp include ohos_hang_tracker and OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "WorkerProcessingResult FrameBuffer::postWorkerFunc(Post& post) {\n"
        "    auto annotations = std::make_unique<EventHangMetadata::HangAnnotations>();",
        "WorkerProcessingResult FrameBuffer::postWorkerFunc(Post& post) {\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_thread_set_info(\"PostWorker\", 0);\n"
        "    svbox_hang::Scope ohosPostScope(\"post\", static_cast<uint32_t>(post.cmd));\n"
        "#endif\n"
        "    auto annotations = std::make_unique<EventHangMetadata::HangAnnotations>();",
        "FrameBuffer::postWorkerFunc hang scope",
    )
    patch_file(
        fb_cpp,
        "                                          GLenum p_internalFormat,\n"
        "                                          FrameworkFormat p_frameworkFormat) {\n\n"
        "    AutoLock mutex(m_lock);\n"
        "    sweepColorBuffersLocked();\n"
        "    AutoLock colorBufferMapLock(m_colorBufferMapLock);",
        "                                          GLenum p_internalFormat,\n"
        "                                          FrameworkFormat p_frameworkFormat) {\n\n"
        "    OHOS_FB_LOCK(mutex, \"createCB\");\n"
        "    sweepColorBuffersLocked();\n"
        "    AutoLock colorBufferMapLock(m_colorBufferMapLock);",
        "FrameBuffer::createColorBuffer OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "                                                      FrameworkFormat p_frameworkFormat,\n"
        "                                                      HandleType handle) {\n"
        "    {\n"
        "        AutoLock mutex(m_lock);\n"
        "        sweepColorBuffersLocked();\n\n"
        "        AutoLock colorBufferMapLock(m_colorBufferMapLock);",
        "                                                      FrameworkFormat p_frameworkFormat,\n"
        "                                                      HandleType handle) {\n"
        "    {\n"
        "        OHOS_FB_LOCK(mutex, \"createCBHandle\");\n"
        "        sweepColorBuffersLocked();\n\n"
        "        AutoLock colorBufferMapLock(m_colorBufferMapLock);",
        "FrameBuffer::createColorBufferWithHandle OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "    if (posted.CallbackScheduledOrFired()) {\n"
        "        completeFuture.wait();\n"
        "    }",
        "    if (posted.CallbackScheduledOrFired()) {\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosWaitPost(\"wait:postImplSync\");\n"
        "#endif\n"
        "        completeFuture.wait();\n"
        "    }",
        "FrameBuffer::postImplSync hang stage",
    )
    patch_file(
        fb_cpp,
        "void FrameBuffer::destroyEmulatedEglContext(HandleType contextHandle) {\n"
        "    AutoLock mutex(m_lock);\n"
        "    sweepColorBuffersLocked();",
        "void FrameBuffer::destroyEmulatedEglContext(HandleType contextHandle) {\n"
        "    OHOS_FB_LOCK(mutex, \"destroyCtx\");\n"
        "    sweepColorBuffersLocked();",
        "FrameBuffer::destroyEmulatedEglContext OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::flushEmulatedEglWindowSurfaceColorBuffer(HandleType p_surface) {\n"
        "    AutoLock mutex(m_lock);\n\n"
        "    auto it = m_windows.find(p_surface);",
        "bool FrameBuffer::flushEmulatedEglWindowSurfaceColorBuffer(HandleType p_surface) {\n"
        "    OHOS_FB_LOCK(mutex, \"flushWinCB\");\n\n"
        "    auto it = m_windows.find(p_surface);",
        "FrameBuffer::flushEmulatedEglWindowSurfaceColorBuffer OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "bool FrameBuffer::bindColorBufferToTexture(HandleType p_colorbuffer) {\n"
        "#ifdef __OHOS__\n"
        "    if (m_emulationVk) m_emulationVk->waitColorBufferPendingQsri(p_colorbuffer);\n"
        "#endif\n"
        "    AutoLock mutex(m_lock);",
        "bool FrameBuffer::bindColorBufferToTexture(HandleType p_colorbuffer) {\n"
        "#ifdef __OHOS__\n"
        "    if (m_emulationVk) m_emulationVk->waitColorBufferPendingQsri(p_colorbuffer);\n"
        "#endif\n"
        "    OHOS_FB_LOCK(mutex, \"bindCBToTex\");",
        "FrameBuffer::bindColorBufferToTexture OHOS_FB_LOCK",
    )
    patch_file(
        fb_cpp,
        "    if (m_shuttingDown) {\n"
        "        return false;\n"
        "    }\n\n"
        "    AutoLock mutex(m_lock);\n\n"
        "    EmulatedEglWindowSurfacePtr draw, read;",
        "    if (m_shuttingDown) {\n"
        "        return false;\n"
        "    }\n\n"
        "    OHOS_FB_LOCK(mutex, \"bindContext\");\n\n"
        "    EmulatedEglWindowSurfacePtr draw, read;",
        "FrameBuffer::bindContext OHOS_FB_LOCK",
    )

    rc_cpp = os.path.join(gfx, "host/RenderControl.cpp")
    patch_file(
        rc_cpp,
        "#include \"vulkan/VkDecoderGlobalState.h\"\n",
        "#include \"vulkan/VkDecoderGlobalState.h\"\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "RenderControl.cpp include ohos_hang_tracker",
    )
    patch_file(
        rc_cpp,
        "static int rcFlushWindowColorBuffer(uint32_t windowSurface)\n"
        "{\n"
        "    GRSYNC_DPRINT(\"waiting for gralloc cb lock\");\n"
        "    GrallocSyncPostLock lock(*sGrallocSync());\n"
        "    GRSYNC_DPRINT(\"lock gralloc cb lock {\");",
        "static int rcFlushWindowColorBuffer(uint32_t windowSurface)\n"
        "{\n"
        "    GRSYNC_DPRINT(\"waiting for gralloc cb lock\");\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_set_stage(\"wait:GrallocSync\");\n"
        "#endif\n"
        "    GrallocSyncPostLock lock(*sGrallocSync());\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang::LockOwnerScope ohosGrallocOwner(svbox_hang::kGrallocSyncLock, \"rcFlushWindowCB\");\n"
        "    svbox_hang::StageScope ohosGrallocStage(\"in:rcFlushWindowCB\");\n"
        "#endif\n"
        "    GRSYNC_DPRINT(\"lock gralloc cb lock {\");",
        "RenderControl rcFlushWindowColorBuffer hang tracking",
    )

    rt_cpp = os.path.join(gfx, "host/RenderThread.cpp")
    patch_file(
        rt_cpp,
        "#ifndef _WIN32\n#include <unistd.h>\n#endif\n",
        "#ifndef _WIN32\n#include <unistd.h>\n#endif\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "RenderThread.cpp include ohos_hang_tracker",
    )
    patch_file(
        rt_cpp,
        "                processResources = FrameBuffer::getFB()->getProcessResources(tInfo->m_puid);\n"
        "            }\n\n"
        "            progress = false;",
        "                processResources = FrameBuffer::getFB()->getProcessResources(tInfo->m_puid);\n"
        "            }\n\n"
        "#ifdef __OHOS__\n"
        "            svbox_hang_thread_set_info(contextName ? contextName : \"RenderThread\", tInfo->m_puid);\n"
        "            uint32_t ohosFirstOp = (readBuf.validData() >= 4) ? *(uint32_t*)readBuf.buf() : 0;\n"
        "#endif\n"
        "            progress = false;",
        "RenderThread.cpp set hang thread info",
    )
    patch_file(
        rt_cpp,
        "                    .metricsLogger = &metricsLogger,\n"
        "                };\n"
        "                last = tInfo->m_vkInfo->m_vkDec.decode(readBuf.buf(), readBuf.validData(), ioStream,",
        "                    .metricsLogger = &metricsLogger,\n"
        "                };\n"
        "#ifdef __OHOS__\n"
        "                svbox_hang::Scope ohosVkScope(\"vk\", ohosFirstOp);\n"
        "#endif\n"
        "                last = tInfo->m_vkInfo->m_vkDec.decode(readBuf.buf(), readBuf.validData(), ioStream,",
        "RenderThread.cpp vk hang scope",
    )
    patch_file(
        rt_cpp,
        "            if (tInfo->m_glInfo) {\n"
        "                {\n"
        "                    last = tInfo->m_glInfo->m_glDec.decode(\n"
        "                            readBuf.buf(), readBuf.validData(), ioStream, &checksumCalc);",
        "            if (tInfo->m_glInfo) {\n"
        "                {\n"
        "#ifdef __OHOS__\n"
        "                    uint32_t op1 = (readBuf.validData() >= 4) ? *(uint32_t*)readBuf.buf() : 0;\n"
        "                    svbox_hang::Scope ohosGl1Scope(\"gles1\", op1);\n"
        "#endif\n"
        "                    last = tInfo->m_glInfo->m_glDec.decode(\n"
        "                            readBuf.buf(), readBuf.validData(), ioStream, &checksumCalc);",
        "RenderThread.cpp gles1 hang scope",
    )
    patch_file(
        rt_cpp,
        "                // decoder\n"
        "                //\n"
        "                {\n"
        "                    last = tInfo->m_glInfo->m_gl2Dec.decode(readBuf.buf(), readBuf.validData(),",
        "                // decoder\n"
        "                //\n"
        "                {\n"
        "#ifdef __OHOS__\n"
        "                    uint32_t op2 = (readBuf.validData() >= 4) ? *(uint32_t*)readBuf.buf() : 0;\n"
        "                    svbox_hang::Scope ohosGl2Scope(\"gles2\", op2);\n"
        "#endif\n"
        "                    last = tInfo->m_glInfo->m_gl2Dec.decode(readBuf.buf(), readBuf.validData(),",
        "RenderThread.cpp gles2 hang scope",
    )
    patch_file(
        rt_cpp,
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "            {\n"
        "                last = tInfo->m_rcDec.decode(readBuf.buf(), readBuf.validData(),",
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "            {\n"
        "#ifdef __OHOS__\n"
        "                uint32_t opRc = (readBuf.validData() >= 4) ? *(uint32_t*)readBuf.buf() : 0;\n"
        "                svbox_hang::Scope ohosRcScope(\"rc\", opRc);\n"
        "#endif\n"
        "                last = tInfo->m_rcDec.decode(readBuf.buf(), readBuf.validData(),",
        "RenderThread.cpp rc hang scope",
    )
    patch_file(
        rt_cpp,
        "    if (dumpFP) {\n"
        "        fclose(dumpFP);\n"
        "    }\n\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (tInfo->m_glInfo) {\n"
        "        FrameBuffer::getFB()->drainGlRenderThreadResources();\n"
        "    }\n"
        "#endif\n\n"
        "    setFinished();\n"
        "    // Since we now control when the thread exits, we must make sure the RenderThreadInfo is\n"
        "    // destroyed after the RenderThread is finished, as the RenderThreadInfo cleanup thread is\n"
        "    // waiting on the object to be destroyed.\n"
        "    tInfo.reset();\n"
        "    waitForExitSignal();",
        "    if (dumpFP) {\n"
        "        fclose(dumpFP);\n"
        "    }\n\n"
        "#ifdef __OHOS__\n"
        "    {\n"
        "        svbox_hang::Scope ohosTearScope(\"teardown\", 0);\n"
        "#endif\n"
        "#if GFXSTREAM_ENABLE_HOST_GLES\n"
        "    if (tInfo->m_glInfo) {\n"
        "        FrameBuffer::getFB()->drainGlRenderThreadResources();\n"
        "    }\n"
        "#endif\n\n"
        "    setFinished();\n"
        "    // Since we now control when the thread exits, we must make sure the RenderThreadInfo is\n"
        "    // destroyed after the RenderThread is finished, as the RenderThreadInfo cleanup thread is\n"
        "    // waiting on the object to be destroyed.\n"
        "    tInfo.reset();\n"
        "#ifdef __OHOS__\n"
        "    }\n"
        "    svbox_hang_thread_unregister();\n"
        "#endif\n"
        "    waitForExitSignal();",
        "RenderThread.cpp teardown hang scope and unregister",
    )

    sync_cpp = os.path.join(gfx, "host/SyncThread.cpp")
    patch_file(
        sync_cpp,
        "#include \"host-common/sync_device.h\"\n",
        "#include \"host-common/sync_device.h\"\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "SyncThread.cpp include ohos_hang_tracker",
    )
    patch_file(
        sync_cpp,
        "                        .setAnnotations(std::move(syncThreadData))\n"
        "                        .build();\n"
        "    command.mTask(workerId);",
        "                        .setAnnotations(std::move(syncThreadData))\n"
        "                        .build();\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_thread_set_info(\"SyncThread\", workerId);\n"
        "    svbox_hang::Scope ohosSyncScope(\"sync\", static_cast<uint32_t>(workerId));\n"
        "    svbox_hang::StageScope ohosSyncStage(command.mDescription.c_str());\n"
        "#endif\n"
        "    command.mTask(workerId);",
        "SyncThread.cpp hang scope",
    )

    gles2_dec = os.path.join(gfx, "host/gl/gles2_dec/gles2_dec.cpp")
    patch_file(
        gles2_dec,
        "#include <stdio.h>\n",
        "#include <stdio.h>\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "gles2_dec.cpp include ohos_hang_tracker",
    )
    patch_file(
        gles2_dec,
        "\t\tif (end - ptr < packetLen) return ptr - (unsigned char*)buf;\n"
        "\t\tswitch(opcode) {\n"
        "\t\tcase OP_glActiveTexture: {",
        "\t\tif (end - ptr < packetLen) return ptr - (unsigned char*)buf;\n"
        "#ifdef __OHOS__\n"
        "\t\tsvbox_hang_set_op(opcode);\n"
        "#endif\n"
        "\t\tswitch(opcode) {\n"
        "\t\tcase OP_glActiveTexture: {",
        "gles2_dec.cpp svbox_hang_set_op",
    )

    rc_dec = os.path.join(gfx, "host/renderControl_dec/renderControl_dec.cpp")
    patch_file(
        rc_dec,
        "#include <stdio.h>\n",
        "#include <stdio.h>\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "renderControl_dec.cpp include ohos_hang_tracker",
    )
    patch_file(
        rc_dec,
        "        const bool useChecksum = checksumSize > 0;\n"
        "\t\tswitch(opcode) {\n"
        "\t\tcase OP_rcGetRendererVersion: {",
        "        const bool useChecksum = checksumSize > 0;\n"
        "#ifdef __OHOS__\n"
        "\t\tsvbox_hang_set_op(opcode);\n"
        "#endif\n"
        "\t\tswitch(opcode) {\n"
        "\t\tcase OP_rcGetRendererVersion: {",
        "renderControl_dec.cpp svbox_hang_set_op",
    )

    patch_file(
        egl_imp,
        "using emugl::FatalError;\n"
        "using gfxstream::graphicsDriverLock;\n",
        "using emugl::FatalError;\n"
        "using gfxstream::graphicsDriverLock;\n\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#define OHOS_DRV_LOCK(var, site) \\\n"
        "    svbox_hang_set_stage(\"wait:drvLock/\" site); \\\n"
        "    android::base::AutoLock var(*graphicsDriverLock()); \\\n"
        "    svbox_hang::LockOwnerScope var##_owner(svbox_hang::kGraphicsDriverLock, site); \\\n"
        "    svbox_hang::StageScope var##_stage(\"in:\" site)\n"
        "#else\n"
        "#define OHOS_DRV_LOCK(var, site) android::base::AutoLock var(*graphicsDriverLock())\n"
        "#endif\n",
        "EglImp.cpp define OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "    android::base::AutoLock mutex(*graphicsDriverLock());\n\n"
        "    ContextPtr ctx(new EglContext(dpy, shareGroupId, cfg,",
        "    OHOS_DRV_LOCK(mutex, \"eglCreateContext\");\n\n"
        "    ContextPtr ctx(new EglContext(dpy, shareGroupId, cfg,",
        "EglImp eglCreateContext OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "    android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "    dpy->removeContext(context);",
        "    OHOS_DRV_LOCK(mutex, \"eglDestroyContext\");\n"
        "    dpy->removeContext(context);",
        "EglImp eglDestroyContext OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "           g_eglInfo->getIface(prevCtx->version())->flush();\n"
        "           android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "           if(!dpy->nativeType()->makeCurrent(NULL,NULL,NULL)) {",
        "           g_eglInfo->getIface(prevCtx->version())->flush();\n"
        "           OHOS_DRV_LOCK(mutex, \"eglMakeCurrent(null)\");\n"
        "           if(!dpy->nativeType()->makeCurrent(NULL,NULL,NULL)) {",
        "EglImp eglMakeCurrent(null) OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "        {\n"
        "            android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "            if (!dpy->nativeType()->makeCurrent(",
        "        {\n"
        "            OHOS_DRV_LOCK(mutex, \"eglMakeCurrent(bind)\");\n"
        "            if (!dpy->nativeType()->makeCurrent(",
        "EglImp eglMakeCurrent(bind) OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "    {\n"
        "        android::base::AutoLock mutex(*graphicsDriverLock());\n"
        "        dpy->nativeType()->swapBuffers(Srfc->native());\n"
        "    }",
        "    {\n"
        "        OHOS_DRV_LOCK(mutex, \"eglSwapBuffers\");\n"
        "        dpy->nativeType()->swapBuffers(Srfc->native());\n"
        "    }",
        "EglImp eglSwapBuffers OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "EGLAPI EGLContext EGLAPIENTRY eglGetCurrentContext(void) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    android::base::AutoLock mutex(*graphicsDriverLock());",
        "EGLAPI EGLContext EGLAPIENTRY eglGetCurrentContext(void) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    OHOS_DRV_LOCK(mutex, \"eglGetCurrentContext\");",
        "EglImp eglGetCurrentContext OHOS_DRV_LOCK",
    )
    patch_file(
        egl_imp,
        "EGLAPI EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint readdraw) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    android::base::AutoLock mutex(*graphicsDriverLock());",
        "EGLAPI EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint readdraw) {\n"
        "    MEM_TRACE(\"EMUGL\");\n"
        "    OHOS_DRV_LOCK(mutex, \"eglGetCurrentSurface\");",
        "EglImp eglGetCurrentSurface OHOS_DRV_LOCK",
    )

    patch_file(
        gles2_imp,
        "#include \"host-common/logging.h\"\n",
        "#include \"host-common/logging.h\"\n"
        "#ifdef __OHOS__\n"
        "#include <cstdlib>\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "GLESv2Imp.cpp include ohos_hang_tracker",
    )
    patch_file(
        gles2_imp,
        "    if (isDefaultFBO) {\n"
        "       globalFrameBufferName = ctx->getDefaultFBOGlobalName();\n"
        "       ctx->dispatcher().glBindFramebuffer(target, globalFrameBufferName);",
        "    if (isDefaultFBO) {\n"
        "       globalFrameBufferName = ctx->getDefaultFBOGlobalName();\n"
        "#ifdef __OHOS__\n"
        "       svbox_hang_record_gl(\"bindFBO\", ctx->getCurrentProgram(), 0, target, globalFrameBufferName, 0);\n"
        "       svbox_hang::StageScope ohosFboStage(\"in:nativeBindFBO(def)\");\n"
        "#endif\n"
        "       ctx->dispatcher().glBindFramebuffer(target, globalFrameBufferName);",
        "GLESv2Imp glBindFramebuffer(def) hang record",
    )
    patch_file(
        gles2_imp,
        "            fbObj->setBoundAtLeastOnce();\n"
        "        }\n"
        "        ctx->dispatcher().glBindFramebuffer(target,globalFrameBufferName);",
        "            fbObj->setBoundAtLeastOnce();\n"
        "        }\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang_record_gl(\"bindFBO\", ctx->getCurrentProgram(), framebuffer, target, globalFrameBufferName, 0);\n"
        "        svbox_hang::StageScope ohosFboStage(\"in:nativeBindFBO\");\n"
        "#endif\n"
        "        ctx->dispatcher().glBindFramebuffer(target,globalFrameBufferName);",
        "GLESv2Imp glBindFramebuffer hang record",
    )
    patch_file(
        gles2_imp,
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!GLESv2Validate::drawMode(mode),GL_INVALID_ENUM);\n\n"
        "    if (ctx->vertexAttributesBufferBacked()) {",
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!GLESv2Validate::drawMode(mode),GL_INVALID_ENUM);\n\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_record_gl(\"drawArr\", ctx->getCurrentProgram(),\n"
        "                         ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER),\n"
        "                         mode, static_cast<uint32_t>(first), static_cast<uint32_t>(count));\n"
        "#endif\n"
        "    if (ctx->vertexAttributesBufferBacked()) {",
        "GLESv2Imp glDrawArrays hang record",
    )
    patch_file(
        gles2_imp,
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode) && GLESv2Validate::drawType(type)),GL_INVALID_ENUM);\n\n"
        "    if (ctx->isBindedBuffer(GL_ELEMENT_ARRAY_BUFFER) &&",
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode) && GLESv2Validate::drawType(type)),GL_INVALID_ENUM);\n\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_record_gl(\"drawElem\", ctx->getCurrentProgram(),\n"
        "                         ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER),\n"
        "                         mode, static_cast<uint32_t>(count), static_cast<uint32_t>(type));\n"
        "#endif\n"
        "    if (ctx->isBindedBuffer(GL_ELEMENT_ARRAY_BUFFER) &&",
        "GLESv2Imp glDrawElements hang record",
    )
    patch_file(
        gles30_imp,
        "    GET_CTX_V2();\n"
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode)),GL_INVALID_ENUM);\n"
        "    if (ctx->vertexAttributesBufferBacked()) {\n"
        "        s_glDrawPre(ctx, mode);\n"
        "        ctx->dispatcher().glDrawArraysInstanced(mode, first, count, primcount);",
        "    GET_CTX_V2();\n"
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode)),GL_INVALID_ENUM);\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_record_gl(\"drawArrInst\", ctx->getCurrentProgram(),\n"
        "                         ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER),\n"
        "                         mode, static_cast<uint32_t>(count), static_cast<uint32_t>(primcount));\n"
        "#endif\n"
        "    if (ctx->vertexAttributesBufferBacked()) {\n"
        "        s_glDrawPre(ctx, mode);\n"
        "        ctx->dispatcher().glDrawArraysInstanced(mode, first, count, primcount);",
        "GLESv30Imp glDrawArraysInstanced hang record",
    )
    patch_file(
        gles30_imp,
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode) && GLESv2Validate::drawType(type)),GL_INVALID_ENUM);\n\n"
        "    if (ctx->isBindedBuffer(GL_ELEMENT_ARRAY_BUFFER) &&\n"
        "        ctx->vertexAttributesBufferBacked()) {\n"
        "        s_glDrawPre(ctx, mode, type);\n"
        "        ctx->dispatcher().glDrawElementsInstanced(",
        "    SET_ERROR_IF(count < 0,GL_INVALID_VALUE)\n"
        "    SET_ERROR_IF(!(GLESv2Validate::drawMode(mode) && GLESv2Validate::drawType(type)),GL_INVALID_ENUM);\n\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_record_gl(\"drawElemInst\", ctx->getCurrentProgram(),\n"
        "                         ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER),\n"
        "                         mode, static_cast<uint32_t>(count), static_cast<uint32_t>(primcount));\n"
        "#endif\n"
        "    if (ctx->isBindedBuffer(GL_ELEMENT_ARRAY_BUFFER) &&\n"
        "        ctx->vertexAttributesBufferBacked()) {\n"
        "        s_glDrawPre(ctx, mode, type);\n"
        "        ctx->dispatcher().glDrawElementsInstanced(",
        "GLESv30Imp glDrawElementsInstanced hang record",
    )
    patch_file(
        gles30_imp,
        "GL_APICALL void GL_APIENTRY glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {\n"
        "    GET_CTX_V2();\n"
        "    ctx->dispatcher().glBlitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);\n"
        "}",
        "GL_APICALL void GL_APIENTRY glBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) {\n"
        "    GET_CTX_V2();\n"
        "#ifdef __OHOS__\n"
        "    svbox_hang_record_gl(\"blitFBO\", ctx->getCurrentProgram(),\n"
        "                         ctx->getFramebufferBinding(GL_DRAW_FRAMEBUFFER),\n"
        "                         ctx->getFramebufferBinding(GL_READ_FRAMEBUFFER),\n"
        "                         static_cast<uint32_t>(dstX1 - dstX0), static_cast<uint32_t>(dstY1 - dstY0));\n"
        "#endif\n"
        "    ctx->dispatcher().glBlitFramebuffer(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter);\n"
        "}",
        "GLESv30Imp glBlitFramebuffer hang record",
    )
    patch_file(
        vkdec,
        "                .setAnnotations(std::move(executionData))\n"
        "                .build();\n\n"
        "        switch (opcode) {\n"
        "#ifdef VK_VERSION_1_0\n"
        "            case OP_vkCreateInstance: {",
        "                .setAnnotations(std::move(executionData))\n"
        "                .build();\n\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang_set_op(opcode);\n"
        "#endif\n"
        "        switch (opcode) {\n"
        "#ifdef VK_VERSION_1_0\n"
        "            case OP_vkCreateInstance: {",
        "VkDecoder.cpp svbox_hang_set_op",
    )

    vkdg = os.path.join(gfx, "host/vulkan/VkDecoderGlobalState.cpp")
    patch_file(
        vkdg,
        "#ifndef _WIN32\n#include <unistd.h>\n#endif\n",
        "#ifndef _WIN32\n#include <unistd.h>\n#endif\n"
        "#ifdef __OHOS__\n"
        "#include \"ohos_hang_tracker.h\"\n"
        "#endif\n",
        "VkDecoderGlobalState.cpp include ohos_hang_tracker",
    )
    patch_file(
        vkdg,
        "        // Run the underlying API call.\n"
        "        {\n"
        "            AutoLock lock(*graphicsDriverLock());\n"
        "            m_vk->vkDestroyDevice(device, pAllocator);\n"
        "        }",
        "        // Run the underlying API call.\n"
        "        {\n"
        "#ifdef __OHOS__\n"
        "            svbox_hang_set_stage(\"wait:drvLock/vkDestroyDevice\");\n"
        "#endif\n"
        "            AutoLock lock(*graphicsDriverLock());\n"
        "#ifdef __OHOS__\n"
        "            svbox_hang::LockOwnerScope ohosDrvOwner(svbox_hang::kGraphicsDriverLock, \"vkDestroyDevice\");\n"
        "            svbox_hang::StageScope ohosDrvStage(\"in:vkDestroyDevice\");\n"
        "#endif\n"
        "            m_vk->vkDestroyDevice(device, pAllocator);\n"
        "        }",
        "VkDecoderGlobalState vkDestroyDevice hang tracking",
    )
    patch_file(
        vkdg,
        "        // TODO(b/397501277): wait state checks cause test failures on old API levels\n"
        "        return waitForFences(device, vk, fenceCount, pFences, waitAll, timeout, false);",
        "        // TODO(b/397501277): wait state checks cause test failures on old API levels\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosWaitFences(\"in:vkWaitForFences\");\n"
        "#endif\n"
        "        return waitForFences(device, vk, fenceCount, pFences, waitAll, timeout, false);",
        "VkDecoderGlobalState vkWaitForFences hang stage",
    )
    patch_file(
        vkdg,
        "        std::lock_guard<std::mutex> queueLock(*queueMutex);\n"
        "        return vk->vkQueueWaitIdle(queue);",
        "        std::lock_guard<std::mutex> queueLock(*queueMutex);\n"
        "#ifdef __OHOS__\n"
        "        svbox_hang::StageScope ohosQueueIdle(\"in:vkQueueWaitIdle\");\n"
        "#endif\n"
        "        return vk->vkQueueWaitIdle(queue);",
        "VkDecoderGlobalState vkQueueWaitIdle hang stage",
    )

    # 31. Rotation/resize scaling fixes:
    #     - DisplayGl: sync glViewport with actual EGLSurface dimensions on every post
    #     - DisplaySurfaceVk/DisplayVk: re-assert OH_SCALING_MODE_SCALE_TO_WINDOW_V2 on swapchain recreate
    #     - SwapChainStateVk: clamp requested extent to [minImageExtent, maxImageExtent] fallback
    dgl = os.path.join(gfx, "host/gl/DisplayGl.cpp")
    patch_file(
        dgl,
        "    const auto* surfaceGl = static_cast<const DisplaySurfaceGl*>(surface->getImpl());\n\n"
        "    bool hasDrawLayer = false;",
        "    const auto* surfaceGl = static_cast<const DisplaySurfaceGl*>(surface->getImpl());\n"
        "    if (surfaceGl && surfaceGl->mDisplay != EGL_NO_DISPLAY && surfaceGl->mSurface != EGL_NO_SURFACE) {\n"
        "        EGLint surfW = 0;\n"
        "        EGLint surfH = 0;\n"
        "        if (s_egl.eglQuerySurface(surfaceGl->mDisplay, surfaceGl->mSurface, EGL_WIDTH, &surfW) &&\n"
        "            s_egl.eglQuerySurface(surfaceGl->mDisplay, surfaceGl->mSurface, EGL_HEIGHT, &surfH) &&\n"
        "            surfW > 0 && surfH > 0 &&\n"
        "            (surfW != mViewportWidth || surfH != mViewportHeight)) {\n"
        "            viewport(surfW, surfH);\n"
        "        }\n"
        "    }\n\n"
        "    bool hasDrawLayer = false;",
        "DisplayGl::post sync glViewport with actual EGLSurface dimensions",
    )
    dsvk_h = os.path.join(gfx, "host/vulkan/DisplaySurfaceVk.h")
    patch_file(
        dsvk_h,
        "   VkSurfaceKHR getSurface() const { return mSurface; }\n\n"
        "  private:\n"
        "   DisplaySurfaceVk(const VulkanDispatch& vk, VkInstance vkInstance, VkSurfaceKHR vkSurface);\n\n"
        "   const VulkanDispatch& mVk;\n"
        "   VkInstance mInstance = VK_NULL_HANDLE;\n"
        "   VkSurfaceKHR mSurface = VK_NULL_HANDLE;\n"
        "};",
        "   VkSurfaceKHR getSurface() const { return mSurface; }\n"
        "#ifdef __OHOS__\n"
        "   FBNativeWindowType getNativeWindow() const { return mNativeWindow; }\n"
        "#endif\n\n"
        "  private:\n"
        "   DisplaySurfaceVk(const VulkanDispatch& vk, VkInstance vkInstance, VkSurfaceKHR vkSurface\n"
        "#ifdef __OHOS__\n"
        "                    , FBNativeWindowType nativeWindow\n"
        "#endif\n"
        "   );\n\n"
        "   const VulkanDispatch& mVk;\n"
        "   VkInstance mInstance = VK_NULL_HANDLE;\n"
        "   VkSurfaceKHR mSurface = VK_NULL_HANDLE;\n"
        "#ifdef __OHOS__\n"
        "   FBNativeWindowType mNativeWindow = nullptr;\n"
        "#endif\n"
        "};",
        "DisplaySurfaceVk.h store OHOS FBNativeWindowType",
    )
    patch_file(
        dsvk,
        "    return std::unique_ptr<DisplaySurfaceVk>(new DisplaySurfaceVk(vk, instance, surface));\n"
        "}\n\n"
        "DisplaySurfaceVk::DisplaySurfaceVk(const VulkanDispatch& vk, VkInstance instance,\n"
        "                                   VkSurfaceKHR surface)\n"
        "    : mVk(vk), mInstance(instance), mSurface(surface) {}",
        "#ifdef __OHOS__\n"
        "    return std::unique_ptr<DisplaySurfaceVk>(new DisplaySurfaceVk(vk, instance, surface, window));\n"
        "#else\n"
        "    return std::unique_ptr<DisplaySurfaceVk>(new DisplaySurfaceVk(vk, instance, surface));\n"
        "#endif\n"
        "}\n\n"
        "DisplaySurfaceVk::DisplaySurfaceVk(const VulkanDispatch& vk, VkInstance instance,\n"
        "                                   VkSurfaceKHR surface\n"
        "#ifdef __OHOS__\n"
        "                                   , FBNativeWindowType nativeWindow\n"
        "#endif\n"
        ")\n"
        "    : mVk(vk), mInstance(instance), mSurface(surface)\n"
        "#ifdef __OHOS__\n"
        "      , mNativeWindow(nativeWindow)\n"
        "#endif\n"
        "{}",
        "DisplaySurfaceVk.cpp keep nativeWindow pointer on OHOS",
    )
    dvk = os.path.join(gfx, "host/vulkan/DisplayVk.cpp")
    patch_file(
        dvk,
        "#ifdef __OHOS__\n#include \"ohos_hang_tracker.h\"\n#endif",
        "#ifdef __OHOS__\n#include \"ohos_hang_tracker.h\"\n#include <dlfcn.h>\n#include <native_window/external_window.h>\n#endif",
        "DisplayVk.cpp include external_window.h on OHOS",
    )
    patch_file(
        dvk,
        "    m_swapChainStateVk =\n"
        "        SwapChainStateVk::createSwapChainVk(m_vk, m_vkDevice, swapChainCi->mCreateInfo);\n"
        "    if (m_swapChainStateVk == nullptr) return false;",
        "    m_swapChainStateVk =\n"
        "        SwapChainStateVk::createSwapChainVk(m_vk, m_vkDevice, swapChainCi->mCreateInfo);\n"
        "    if (m_swapChainStateVk == nullptr) return false;\n"
        "#ifdef __OHOS__\n"
        "    if (OHNativeWindow* ohWin = surfaceVk->getNativeWindow()) {\n"
        "        using FnSetScalingModeV2 = int32_t (*)(OHNativeWindow*, OHScalingModeV2);\n"
        "        static FnSetScalingModeV2 sSetScalingModeV2 = []() -> FnSetScalingModeV2 {\n"
        "            void* h = dlopen(\"libnative_window.so\", RTLD_LAZY | RTLD_LOCAL);\n"
        "            return reinterpret_cast<FnSetScalingModeV2>(\n"
        "                dlsym(h ? h : RTLD_DEFAULT, \"OH_NativeWindow_NativeWindowSetScalingModeV2\"));\n"
        "        }();\n"
        "        if (sSetScalingModeV2) {\n"
        "            sSetScalingModeV2(ohWin, OH_SCALING_MODE_SCALE_TO_WINDOW_V2);\n"
        "        }\n"
        "    }\n"
        "#endif",
        "DisplayVk::recreateSwapchain enforce OH_SCALING_MODE_SCALE_TO_WINDOW_V2",
    )
    patch_file(
        scvk,
        "    } else if (width >= surfaceCaps.minImageExtent.width &&\n"
        "               width <= surfaceCaps.maxImageExtent.width &&\n"
        "               height >= surfaceCaps.minImageExtent.height &&\n"
        "               height <= surfaceCaps.maxImageExtent.height) {\n"
        "        maybeExtent = VkExtent2D({width, height});\n"
        "    }",
        "    } else if (width >= surfaceCaps.minImageExtent.width &&\n"
        "               width <= surfaceCaps.maxImageExtent.width &&\n"
        "               height >= surfaceCaps.minImageExtent.height &&\n"
        "               height <= surfaceCaps.maxImageExtent.height) {\n"
        "        maybeExtent = VkExtent2D({width, height});\n"
        "    } else if (surfaceCaps.minImageExtent.width > 0 && surfaceCaps.minImageExtent.height > 0 &&\n"
        "               surfaceCaps.maxImageExtent.width >= surfaceCaps.minImageExtent.width &&\n"
        "               surfaceCaps.maxImageExtent.height >= surfaceCaps.minImageExtent.height) {\n"
        "        uint32_t clampedW = width < surfaceCaps.minImageExtent.width\n"
        "                                ? surfaceCaps.minImageExtent.width\n"
        "                                : (width > surfaceCaps.maxImageExtent.width\n"
        "                                       ? surfaceCaps.maxImageExtent.width\n"
        "                                       : width);\n"
        "        uint32_t clampedH = height < surfaceCaps.minImageExtent.height\n"
        "                                ? surfaceCaps.minImageExtent.height\n"
        "                                : (height > surfaceCaps.maxImageExtent.height\n"
        "                                       ? surfaceCaps.maxImageExtent.height\n"
        "                                       : height);\n"
        "        maybeExtent = VkExtent2D({clampedW, clampedH});\n"
        "    }",
        "SwapChainStateVk clamp extent fallback on rotation transitions",
    )


if __name__ == "__main__":
    main()
