// SPDX-License-Identifier: Apache-2.0
// Xerosigma fork (2026-12-26): Vulkan host for an Android Surface (instance, device, swapchain, render pass and
// frame pacing), so ExternalVulkanRenderer can draw an ordinary phone view, not only an OpenXR swapchain.
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
template<typename T> T from(jlong n) { return reinterpret_cast<T>(static_cast<uintptr_t>(n)); }
template<typename T> jlong to(T p) { return static_cast<jlong>(reinterpret_cast<uintptr_t>(p)); }
template<typename T> jlong handle(T h) {
    // Non-dispatchable handles are 64-bit integers on 32-bit ABIs and pointers on 64-bit ones.
    if constexpr (std::is_pointer_v<T>) return static_cast<jlong>(reinterpret_cast<uintptr_t>(h));
    else return static_cast<jlong>(h);
}
void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": VkResult " + std::to_string(result));
}
void report(JNIEnv* env, const std::exception& e) {
    if (!env->ExceptionCheck()) {
        jclass cls = env->FindClass("java/lang/IllegalStateException");
        if (cls) env->ThrowNew(cls, e.what());
    }
}

constexpr uint32_t FRAMES_IN_FLIGHT = 2;

/** Everything a phone view needs from Vulkan. All calls on one thread; the Kotlin side owns that thread. */
struct SurfaceHost {
    ANativeWindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, FRAMES_IN_FLIGHT> commands{};
    std::array<VkFence, FRAMES_IN_FLIGHT> fences{};
    std::array<VkSemaphore, FRAMES_IN_FLIGHT> acquired{};

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{0, 0};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    // One per swapchain image: a present may still wait on it when the same frame slot comes round again.
    std::vector<VkSemaphore> rendered;
    VkImage depthImage = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory = VK_NULL_HANDLE;
    VkImageView depthView = VK_NULL_HANDLE;

    uint32_t frame = 0;
    uint32_t image = 0;
    bool stale = false;
    bool recording = false;

    ~SurfaceHost() { destroy(); }

    void create(ANativeWindow* w) {
        window = w;
        uint32_t apiVersion = VK_API_VERSION_1_0;
        auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
            vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
        if (enumerateVersion) {
            uint32_t v = 0;
            if (enumerateVersion(&v) == VK_SUCCESS && v >= VK_API_VERSION_1_1) apiVersion = VK_API_VERSION_1_1;
        }
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Joyframe";
        app.pEngineName = "Joyframe";
        app.apiVersion = apiVersion;
        const char* instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = instanceExtensions;
        check(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");

        VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        sci.window = window;
        check(vkCreateAndroidSurfaceKHR(instance, &sci, nullptr, &surface), "vkCreateAndroidSurfaceKHR");

        pickDevice();
        float priority = 1.f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = family;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = deviceExtensions;
        check(vkCreateDevice(physical, &dci, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, family, 0, &queue);

        pickFormats();
        createPass();
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = family;
        check(vkCreateCommandPool(device, &pci, nullptr, &pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = pool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = FRAMES_IN_FLIGHT;
        check(vkAllocateCommandBuffers(device, &cai, commands.data()), "vkAllocateCommandBuffers");
        for (uint32_t i = 0; i < FRAMES_IN_FLIGHT; i++) {
            VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            check(vkCreateFence(device, &fci, nullptr, &fences[i]), "vkCreateFence");
            VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(vkCreateSemaphore(device, &sem, nullptr, &acquired[i]), "vkCreateSemaphore");
        }
        createSwapchain();
    }

    void pickDevice() {
        uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
        require(count > 0, "No Vulkan device");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "vkEnumeratePhysicalDevices");
        for (auto candidate : devices) {
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> props(families);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, props.data());
            for (uint32_t i = 0; i < families; i++) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present);
                if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                    physical = candidate;
                    family = i;
                    return;
                }
            }
        }
        throw std::runtime_error("No Vulkan queue can both draw and present to this surface");
    }

    void pickFormats() {
        uint32_t count = 0;
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr), "surface formats");
        std::vector<VkSurfaceFormatKHR> formats(count);
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()), "surface formats");
        require(count > 0, "Surface offers no formats");
        // UNORM: the shaders write display-referred colour, as the GL backend does.
        colorFormat = VK_FORMAT_UNDEFINED;
        for (auto wanted : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
            for (auto& f : formats) {
                if (f.format == wanted && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { colorFormat = wanted; break; }
            }
            if (colorFormat != VK_FORMAT_UNDEFINED) break;
        }
        require(colorFormat != VK_FORMAT_UNDEFINED, "Surface offers no 8-bit UNORM format");
        for (auto wanted : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32,
                            VK_FORMAT_D16_UNORM}) {
            VkFormatProperties props;
            vkGetPhysicalDeviceFormatProperties(physical, wanted, &props);
            if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) { depthFormat = wanted; break; }
        }
        require(depthFormat != VK_FORMAT_UNDEFINED, "No depth format");
    }

    void createPass() {
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = colorFormat;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        attachments[1].format = depthFormat;
        attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        // Tile memory only: depth is never read back, so a tiler need not write it out.
        attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        subpass.pDepthStencilAttachment = &depth;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependency.dstStageMask = dependency.srcStageMask;
        dependency.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rci.attachmentCount = 2;
        rci.pAttachments = attachments;
        rci.subpassCount = 1;
        rci.pSubpasses = &subpass;
        rci.dependencyCount = 1;
        rci.pDependencies = &dependency;
        check(vkCreateRenderPass(device, &rci, nullptr, &pass), "vkCreateRenderPass");
    }

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags wanted) {
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(physical, &props);
        for (uint32_t i = 0; i < props.memoryTypeCount; i++)
            if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
        throw std::runtime_error("No suitable memory type");
    }

    void createSwapchain() {
        VkSurfaceCapabilitiesKHR caps;
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps), "surface capabilities");
        VkExtent2D size = caps.currentExtent;
        if (size.width == UINT32_MAX) {
            size.width = static_cast<uint32_t>(ANativeWindow_getWidth(window));
            size.height = static_cast<uint32_t>(ANativeWindow_getHeight(window));
        }
        size.width = std::clamp(size.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        size.height = std::clamp(size.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        require(size.width > 0 && size.height > 0, "Surface has no size");
        uint32_t images = std::max(caps.minImageCount, 3u);
        if (caps.maxImageCount > 0) images = std::min(images, caps.maxImageCount);
        // The compositor rotates the buffer, as it does for the GL view, so the projection needs no turn.
        VkSurfaceTransformFlagBitsKHR transform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
        VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        for (auto candidate : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                               VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
            if (caps.supportedCompositeAlpha & candidate) { alpha = candidate; break; }
        }
        VkSwapchainKHR old = swapchain;
        VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sci.surface = surface;
        sci.minImageCount = images;
        sci.imageFormat = colorFormat;
        sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        sci.imageExtent = size;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = transform;
        sci.compositeAlpha = alpha;
        // FIFO is the only mode every device has, and it paces to the display like the GL view.
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        sci.oldSwapchain = old;
        check(vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain), "vkCreateSwapchainKHR");
        if (old) vkDestroySwapchainKHR(device, old, nullptr);
        extent = size;

        uint32_t count = 0;
        check(vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr), "swapchain images");
        this->images.resize(count);
        check(vkGetSwapchainImagesKHR(device, swapchain, &count, this->images.data()), "swapchain images");

        VkImageCreateInfo dci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        dci.imageType = VK_IMAGE_TYPE_2D;
        dci.format = depthFormat;
        dci.extent = {extent.width, extent.height, 1};
        dci.mipLevels = 1;
        dci.arrayLayers = 1;
        dci.samples = VK_SAMPLE_COUNT_1_BIT;
        dci.tiling = VK_IMAGE_TILING_OPTIMAL;
        dci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        dci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device, &dci, nullptr, &depthImage), "depth image");
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, depthImage, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        try {
            mai.memoryTypeIndex = memoryType(req.memoryTypeBits,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT);
        } catch (const std::exception&) {
            mai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        }
        check(vkAllocateMemory(device, &mai, nullptr, &depthMemory), "depth memory");
        check(vkBindImageMemory(device, depthImage, depthMemory, 0), "bind depth memory");
        bool stencil = depthFormat == VK_FORMAT_D24_UNORM_S8_UINT;
        depthView = view(depthImage, depthFormat,
            VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0));

        for (auto image : this->images) {
            VkImageView colorView = view(image, colorFormat, VK_IMAGE_ASPECT_COLOR_BIT);
            views.push_back(colorView);
            VkImageView attachments[] = {colorView, depthView};
            VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fci.renderPass = pass;
            fci.attachmentCount = 2;
            fci.pAttachments = attachments;
            fci.width = extent.width;
            fci.height = extent.height;
            fci.layers = 1;
            VkFramebuffer framebuffer;
            check(vkCreateFramebuffer(device, &fci, nullptr, &framebuffer), "vkCreateFramebuffer");
            framebuffers.push_back(framebuffer);
            VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore done;
            check(vkCreateSemaphore(device, &sem, nullptr, &done), "vkCreateSemaphore");
            rendered.push_back(done);
        }
        stale = false;
    }

    VkImageView view(VkImage image, VkFormat format, VkImageAspectFlags aspect) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = format;
        vci.subresourceRange = {aspect, 0, 1, 0, 1};
        VkImageView out;
        check(vkCreateImageView(device, &vci, nullptr, &out), "vkCreateImageView");
        return out;
    }

    /** Frees what depends on the swapchain's size, keeping the swapchain itself to pass as the old one. */
    void releaseSized() {
        for (auto f : framebuffers) vkDestroyFramebuffer(device, f, nullptr);
        for (auto v : views) vkDestroyImageView(device, v, nullptr);
        for (auto s : rendered) vkDestroySemaphore(device, s, nullptr);
        framebuffers.clear(); views.clear(); rendered.clear(); images.clear();
        if (depthView) vkDestroyImageView(device, depthView, nullptr);
        if (depthImage) vkDestroyImage(device, depthImage, nullptr);
        if (depthMemory) vkFreeMemory(device, depthMemory, nullptr);
        depthView = VK_NULL_HANDLE; depthImage = VK_NULL_HANDLE; depthMemory = VK_NULL_HANDLE;
    }

    void recreate() {
        vkDeviceWaitIdle(device);
        releaseSized();
        createSwapchain();
    }

    /** Starts a frame: false when the swapchain had to be rebuilt and nothing was begun; call again. */
    bool begin() {
        require(!recording, "Frame already begun");
        if (stale) recreate();
        check(vkWaitForFences(device, 1, &fences[frame], VK_TRUE, UINT64_MAX), "vkWaitForFences");
        VkResult acquire = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired[frame], VK_NULL_HANDLE, &image);
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) { stale = true; return false; }
        if (acquire == VK_SUBOPTIMAL_KHR) stale = true;
        else check(acquire, "vkAcquireNextImageKHR");
        check(vkResetFences(device, 1, &fences[frame]), "vkResetFences");
        check(vkResetCommandBuffer(commands[frame], 0), "vkResetCommandBuffer");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(commands[frame], &bi), "vkBeginCommandBuffer");
        recording = true;
        return true;
    }

    void beginPass(float r, float g, float b) {
        require(recording, "No frame begun");
        VkClearValue clears[2];
        clears[0].color = {{r, g, b, 1.f}};
        clears[1].depthStencil = {1.f, 0};
        VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rbi.renderPass = pass;
        rbi.framebuffer = framebuffers[image];
        rbi.renderArea = {{0, 0}, extent};
        rbi.clearValueCount = 2;
        rbi.pClearValues = clears;
        vkCmdBeginRenderPass(commands[frame], &rbi, VK_SUBPASS_CONTENTS_INLINE);
        VkRect2D scissor{{0, 0}, extent};
        vkCmdSetScissor(commands[frame], 0, 1, &scissor);
    }

    void end() {
        require(recording, "No frame begun");
        recording = false;
        vkCmdEndRenderPass(commands[frame]);
        check(vkEndCommandBuffer(commands[frame]), "vkEndCommandBuffer");
        VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &acquired[frame];
        si.pWaitDstStageMask = &wait;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &commands[frame];
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &rendered[image];
        check(vkQueueSubmit(queue, 1, &si, fences[frame]), "vkQueueSubmit");
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered[image];
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain;
        pi.pImageIndices = &image;
        VkResult present = vkQueuePresentKHR(queue, &pi);
        if (present == VK_ERROR_OUT_OF_DATE_KHR || present == VK_SUBOPTIMAL_KHR) stale = true;
        else check(present, "vkQueuePresentKHR");
        frame = (frame + 1) % FRAMES_IN_FLIGHT;
    }

    void destroy() {
        if (device) {
            vkDeviceWaitIdle(device);
            releaseSized();
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
            for (auto f : fences) if (f) vkDestroyFence(device, f, nullptr);
            for (auto s : acquired) if (s) vkDestroySemaphore(device, s, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (pass) vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        if (window) ANativeWindow_release(window);
        swapchain = VK_NULL_HANDLE; pool = VK_NULL_HANDLE; pass = VK_NULL_HANDLE; device = VK_NULL_HANDLE;
        surface = VK_NULL_HANDLE; instance = VK_NULL_HANDLE; window = nullptr;
        fences = {}; acquired = {};
    }
};
}

#define JNI_METHOD(name) Java_io_github_rehaancubess_joyframe_vulkan_NativeVulkanSurface_##name
extern "C" {
JNIEXPORT jlong JNICALL JNI_METHOD(create)(JNIEnv* env, jobject, jobject surface) {
    try {
        ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
        require(window != nullptr, "Surface has no native window");
        auto host = std::make_unique<SurfaceHost>();
        host->create(window);
        return to(host.release());
    } catch (const std::exception& e) { report(env, e); return 0; }
}
/** physical device, device, render pass, queue, queue family. */
JNIEXPORT jlongArray JNICALL JNI_METHOD(handles)(JNIEnv* env, jobject, jlong h) {
    auto host = from<SurfaceHost*>(h);
    jlong values[] = {handle(host->physical), handle(host->device), handle(host->pass), handle(host->queue),
                      static_cast<jlong>(host->family)};
    jlongArray out = env->NewLongArray(5);
    if (out) env->SetLongArrayRegion(out, 0, 5, values);
    return out;
}
/** [command buffer, frame slot, width, height], or null when the swapchain was rebuilt; call again. */
JNIEXPORT jlongArray JNICALL JNI_METHOD(begin)(JNIEnv* env, jobject, jlong h) {
    try {
        auto host = from<SurfaceHost*>(h);
        if (!host->begin()) return nullptr;
        jlong values[] = {handle(host->commands[host->frame]), static_cast<jlong>(host->frame),
                          static_cast<jlong>(host->extent.width), static_cast<jlong>(host->extent.height)};
        jlongArray out = env->NewLongArray(4);
        if (out) env->SetLongArrayRegion(out, 0, 4, values);
        return out;
    } catch (const std::exception& e) { report(env, e); return nullptr; }
}
JNIEXPORT void JNICALL JNI_METHOD(beginPass)(JNIEnv* env, jobject, jlong h, jfloat r, jfloat g, jfloat b) {
    try { from<SurfaceHost*>(h)->beginPass(r, g, b); } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(end)(JNIEnv* env, jobject, jlong h) {
    try { from<SurfaceHost*>(h)->end(); } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(resized)(JNIEnv*, jobject, jlong h) { from<SurfaceHost*>(h)->stale = true; }
JNIEXPORT void JNICALL JNI_METHOD(waitIdle)(JNIEnv*, jobject, jlong h) {
    auto host = from<SurfaceHost*>(h);
    if (host->device) vkDeviceWaitIdle(host->device);
}
JNIEXPORT void JNICALL JNI_METHOD(destroy)(JNIEnv*, jobject, jlong h) { delete from<SurfaceHost*>(h); }
}
