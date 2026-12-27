// SPDX-License-Identifier: Apache-2.0
// Modified in the Xerosigma fork: the frame record carries the configurable sky (2026-12-26).
#include <jni.h>
#include <vulkan/vulkan.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#endif
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
template<typename T> T from(jlong n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(static_cast<uintptr_t>(n));
    else return static_cast<T>(n);
}
template<typename T> jlong to(T p) {
    if constexpr (std::is_pointer_v<T>) return static_cast<jlong>(reinterpret_cast<uintptr_t>(p));
    else return static_cast<jlong>(p);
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
struct Buffer {
    VkDevice device;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    explicit Buffer(VkDevice d) : device(d) {}
    ~Buffer() {
        if (mapped) vkUnmapMemory(device, memory);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
    }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
};
struct Mesh {
    Buffer vertex, index;
    uint32_t count = 0, vertexCount = 0;
    explicit Mesh(VkDevice d) : vertex(d), index(d) {}
};
constexpr uint32_t VERTEX_FLOATS = 8, DRAW_FLOATS = 32, FRAME_FLOATS = 180;
struct Texture {
    VkDevice device;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0, mipLevels = 1;
    explicit Texture(VkDevice d) : device(d) {}
    ~Texture() {
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (view) vkDestroyImageView(device, view, nullptr);
        if (image) vkDestroyImage(device, image, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
    }
};
struct FrameSlot {
    Buffer uniform;
    std::unique_ptr<Buffer> instances;
    size_t instanceCapacity = 0, instanceCount = 0;
    VkDevice device;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkImage shadow = VK_NULL_HANDLE;
    VkDeviceMemory shadowMemory = VK_NULL_HANDLE;
    VkImageView shadowView = VK_NULL_HANDLE;
    VkFramebuffer shadowFramebuffer = VK_NULL_HANDLE;
    explicit FrameSlot(VkDevice d) : uniform(d), device(d) {}
    ~FrameSlot() {
        if (shadowFramebuffer) vkDestroyFramebuffer(device, shadowFramebuffer, nullptr);
        if (shadowView) vkDestroyImageView(device, shadowView, nullptr);
        if (shadow) vkDestroyImage(device, shadow, nullptr);
        if (shadowMemory) vkFreeMemory(device, shadowMemory, nullptr);
    }
};
struct Renderer {
    VkPhysicalDevice physical;
    VkDevice device;
    VkRenderPass pass;
    uint32_t subpass;
    VkSampleCountFlagBits samples;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkShaderModule skyVert = VK_NULL_HANDLE, skyFrag = VK_NULL_HANDLE;
    VkShaderModule shadowVert = VK_NULL_HANDLE, shadowFrag = VK_NULL_HANDLE;
    VkRenderPass shadowPass = VK_NULL_HANDLE;
    VkSampler shadowSampler = VK_NULL_HANDLE;
    VkFormat shadowFormat = VK_FORMAT_UNDEFINED;
    uint32_t shadowSize;
    uint32_t viewCount;
    uint32_t maxInstanceIndex = UINT32_MAX;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkQueue queue;
    uint32_t queueFamily, slotCount;
    VkCommandPool uploads = VK_NULL_HANDLE;
    VkDescriptorSetLayout frameLayout = VK_NULL_HANDLE, textureLayout = VK_NULL_HANDLE;
    VkDescriptorPool framePool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<FrameSlot>> frames;
    std::map<jlong, std::unique_ptr<Texture>> textures;
    jlong nextTexture = 1;
    std::map<int, VkPipeline> pipelines;
    std::map<jlong, std::unique_ptr<Mesh>> meshes;
    jlong nextMesh = 1;

    Renderer(VkPhysicalDevice p, VkDevice d, VkRenderPass rp, uint32_t s, VkSampleCountFlagBits ms,
             VkQueue q, uint32_t family, uint32_t slots, uint32_t shadowResolution, bool multiview)
      : physical(p), device(d), pass(rp), subpass(s), samples(ms), shadowSize(shadowResolution),
        viewCount(multiview ? 2 : 1), queue(q), queueFamily(family), slotCount(slots) {}
    ~Renderer() {
        meshes.clear();
        for (auto& kv : pipelines) vkDestroyPipeline(device, kv.second, nullptr);
        textures.clear();
        if (framePool) vkDestroyDescriptorPool(device, framePool, nullptr);
        frames.clear();
        if (shadowPass) vkDestroyRenderPass(device, shadowPass, nullptr);
        if (shadowSampler) vkDestroySampler(device, shadowSampler, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (textureLayout) vkDestroyDescriptorSetLayout(device, textureLayout, nullptr);
        if (frameLayout) vkDestroyDescriptorSetLayout(device, frameLayout, nullptr);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        if (uploads) vkDestroyCommandPool(device, uploads, nullptr);
        if (vert) vkDestroyShaderModule(device, vert, nullptr);
        if (frag) vkDestroyShaderModule(device, frag, nullptr);
        if (skyVert) vkDestroyShaderModule(device, skyVert, nullptr);
        if (skyFrag) vkDestroyShaderModule(device, skyFrag, nullptr);
        if (shadowVert) vkDestroyShaderModule(device, shadowVert, nullptr);
        if (shadowFrag) vkDestroyShaderModule(device, shadowFrag, nullptr);
    }
    VkShaderModule shader(JNIEnv* env, jbyteArray code) {
        const auto size = env->GetArrayLength(code);
        require(size >= 20 && size % 4 == 0, "Invalid SPIR-V length");
        std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
        env->GetByteArrayRegion(code, 0, size, reinterpret_cast<jbyte*>(words.data()));
        require(!env->ExceptionCheck(), "SPIR-V read failed");
        require(words[0] == 0x07230203, "Invalid SPIR-V magic");
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = static_cast<size_t>(size);
        ci.pCode = words.data();
        VkShaderModule out = VK_NULL_HANDLE;
        check(vkCreateShaderModule(device, &ci, nullptr, &out), "vkCreateShaderModule");
        return out;
    }
    void init(JNIEnv* env, jbyteArray vs, jbyteArray fs, jbyteArray sv, jbyteArray sf, jbyteArray shv, jbyteArray shf) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        require((properties.limits.framebufferColorSampleCounts & samples) != 0 &&
            (properties.limits.framebufferDepthSampleCounts & samples) != 0,
            "Requested framebuffer sample count is unsupported");
        uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
        require(queueFamily < families, "Invalid graphics queue family index");
        std::vector<VkQueueFamilyProperties> familyProperties(families);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, familyProperties.data());
        require((familyProperties[queueFamily].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0,
            "Vulkan renderer requires a graphics queue family");
        if (viewCount == 2) {
            require(properties.apiVersion >= VK_API_VERSION_1_1,
                "Stereo multiview requires Vulkan 1.1 or newer");
            // Logical device enablement and compatible render-pass masks are host responsibilities.
            // Querying physical features here catches unsupported devices before pipeline creation.
            VkPhysicalDeviceMultiviewFeatures mv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            features.pNext = &mv;
            // Android exports the Vulkan 1.1 query symbols only from API 28.
            // Keep the optional module loadable at its API 26 mono baseline.
#ifdef __ANDROID__
            auto getFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
                dlsym(RTLD_DEFAULT, "vkGetPhysicalDeviceFeatures2"));
            auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
                dlsym(RTLD_DEFAULT, "vkGetPhysicalDeviceProperties2"));
            require(getFeatures && getProperties, "Vulkan 1.1 loader queries unavailable (Android API 28+)");
#else
            auto getFeatures = vkGetPhysicalDeviceFeatures2;
            auto getProperties = vkGetPhysicalDeviceProperties2;
#endif
            getFeatures(physical, &features);
            require(mv.multiview, "Physical device does not support multiview");
            VkPhysicalDeviceMultiviewProperties mp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            p2.pNext = &mp;
            getProperties(physical, &p2);
            require(mp.maxMultiviewViewCount >= 2, "Physical device supports fewer than two views");
            maxInstanceIndex = mp.maxMultiviewInstanceIndex;
        }
        vert = shader(env, vs);
        frag = shader(env, fs);
        skyVert = shader(env, sv);
        skyFrag = shader(env, sf);
        shadowVert = shader(env, shv);
        shadowFrag = shader(env, shf);
        VkDescriptorSetLayoutBinding frameBindings[] = {
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
        };
        VkDescriptorSetLayoutCreateInfo fl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        fl.bindingCount = 2; fl.pBindings = frameBindings;
        check(vkCreateDescriptorSetLayout(device, &fl, nullptr, &frameLayout), "vkCreateDescriptorSetLayout(frame)");
        textureLayout = makeLayout(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
        VkDescriptorSetLayout sets[] = {frameLayout, textureLayout};
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = 2; ci.pSetLayouts = sets;
        check(vkCreatePipelineLayout(device, &ci, nullptr, &layout), "vkCreatePipelineLayout");
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT; cp.queueFamilyIndex = queueFamily;
        check(vkCreateCommandPool(device, &cp, nullptr, &uploads), "vkCreateCommandPool");
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.maxLod = VK_LOD_CLAMP_NONE;
        check(vkCreateSampler(device, &si, nullptr, &sampler), "vkCreateSampler");
        initShadowPass();
        VkDescriptorPoolSize frameSizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, slotCount},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slotCount}
        };
        VkDescriptorPoolCreateInfo fp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        fp.maxSets = slotCount; fp.poolSizeCount = 2; fp.pPoolSizes = frameSizes;
        check(vkCreateDescriptorPool(device, &fp, nullptr, &framePool), "vkCreateDescriptorPool(frame)");
        std::vector<float> empty(FRAME_FLOATS * viewCount, 0.f);
        const VkDeviceSize uniformBytes = empty.size() * sizeof(float);
        for (uint32_t i = 0; i < slotCount; ++i) {
            auto slot = std::make_unique<FrameSlot>(device);
            upload(slot->uniform, empty.data(), uniformBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
            makeShadowTarget(*slot);
            slot->set = allocateSet(framePool, frameLayout);
            VkDescriptorBufferInfo info{slot->uniform.buffer, 0, uniformBytes};
            VkDescriptorImageInfo shadowInfo{shadowSampler, slot->shadowView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet writes[2]{};
            for (auto& write : writes) {
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = slot->set; write.descriptorCount = 1;
            }
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[0].pBufferInfo = &info;
            writes[1].dstBinding = 1; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[1].pImageInfo = &shadowInfo;
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
            frames.push_back(std::move(slot));
        }
        // Initialize layouts even for hosts using the no-shadow compatibility path.
        submitImmediate([&](VkCommandBuffer cb) {
            std::vector<VkImageMemoryBarrier> barriers;
            for (const auto& slot : frames) {
                VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = slot->shadow;
                barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers.push_back(barrier);
            }
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
        });
        pipeline(0, 0, false, true);
        pipeline(0, 0, true, false, true);
        pipeline(0, 1, true, false, true);
    }
    template<typename Record> void submitImmediate(Record record) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = uploads; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool submitted = false;
        try {
            check(vkAllocateCommandBuffers(device, &ai, &cb), "vkAllocateCommandBuffers(immediate)");
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(vkCreateFence(device, &fi, nullptr, &fence), "vkCreateFence(immediate)");
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(cb, &bi), "vkBeginCommandBuffer(immediate)");
            record(cb);
            check(vkEndCommandBuffer(cb), "vkEndCommandBuffer(immediate)");
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1; si.pCommandBuffers = &cb;
            check(vkQueueSubmit(queue, 1, &si, fence), "vkQueueSubmit(immediate)");
            submitted = true;
            check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences(immediate)");
            submitted = false;
        } catch (...) {
            if (submitted) vkQueueWaitIdle(queue);
            if (fence) vkDestroyFence(device, fence, nullptr);
            if (cb) vkFreeCommandBuffers(device, uploads, 1, &cb);
            throw;
        }
        vkDestroyFence(device, fence, nullptr);
        vkFreeCommandBuffers(device, uploads, 1, &cb);
    }
    void initShadowPass() {
        for (auto format : {VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT}) {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties(physical, format, &props);
            const auto required = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ((props.optimalTilingFeatures & required) == required) { shadowFormat = format; break; }
        }
        require(shadowFormat != VK_FORMAT_UNDEFINED, "No sampleable depth attachment format");
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        require(shadowSize <= properties.limits.maxImageDimension2D &&
            shadowSize <= properties.limits.maxFramebufferWidth && shadowSize <= properties.limits.maxFramebufferHeight,
            "Shadow target exceeds device limits");
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        si.compareEnable = VK_TRUE; si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        check(vkCreateSampler(device, &si, nullptr, &shadowSampler), "vkCreateSampler(shadow)");
        VkAttachmentDescription depth{};
        depth.format = shadowFormat; depth.samples = VK_SAMPLE_COUNT_1_BIT;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.initialLayout = depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sub.pDepthStencilAttachment = &ref;
        VkSubpassDependency dependencies[2]{};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL; dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0; dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        // Not framebuffer-local: scene fragments sample arbitrary shadow-map coordinates.
        VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ci.attachmentCount = 1; ci.pAttachments = &depth;
        ci.subpassCount = 1; ci.pSubpasses = &sub;
        ci.dependencyCount = 2; ci.pDependencies = dependencies;
        check(vkCreateRenderPass(device, &ci, nullptr, &shadowPass), "vkCreateRenderPass(shadow)");
    }
    void makeShadowTarget(FrameSlot& slot) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = shadowFormat;
        ci.extent = {shadowSize, shadowSize, 1}; ci.mipLevels = 1; ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device, &ci, nullptr, &slot.shadow), "vkCreateImage(shadow)");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, slot.shadow, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &ai, nullptr, &slot.shadowMemory), "vkAllocateMemory(shadow)");
        check(vkBindImageMemory(device, slot.shadow, slot.shadowMemory, 0), "vkBindImageMemory(shadow)");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = slot.shadow; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = shadowFormat;
        vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device, &vi, nullptr, &slot.shadowView), "vkCreateImageView(shadow)");
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = shadowPass; fb.attachmentCount = 1; fb.pAttachments = &slot.shadowView;
        fb.width = shadowSize; fb.height = shadowSize; fb.layers = 1;
        check(vkCreateFramebuffer(device, &fb, nullptr, &slot.shadowFramebuffer), "vkCreateFramebuffer(shadow)");
    }
    VkDescriptorSetLayout makeLayout(VkDescriptorType type, VkShaderStageFlags stages) {
        VkDescriptorSetLayoutBinding binding{0, type, 1, stages, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = 1; ci.pBindings = &binding;
        VkDescriptorSetLayout out = VK_NULL_HANDLE;
        check(vkCreateDescriptorSetLayout(device, &ci, nullptr, &out), "vkCreateDescriptorSetLayout");
        return out;
    }
    VkDescriptorPool makePool(VkDescriptorType type, uint32_t count) {
        VkDescriptorPoolSize size{type, count};
        VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ci.maxSets = count; ci.poolSizeCount = 1; ci.pPoolSizes = &size;
        VkDescriptorPool out = VK_NULL_HANDLE;
        check(vkCreateDescriptorPool(device, &ci, nullptr, &out), "vkCreateDescriptorPool");
        return out;
    }
    VkDescriptorSet allocateSet(VkDescriptorPool pool, VkDescriptorSetLayout setLayout) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &setLayout;
        VkDescriptorSet out = VK_NULL_HANDLE;
        check(vkAllocateDescriptorSets(device, &ai, &out), "vkAllocateDescriptorSets");
        return out;
    }
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(physical, &props);
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
            if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
        }
        throw std::runtime_error("No compatible Vulkan memory type");
    }
    void writeFrame(uint32_t slot, const float* data) {
        auto& buffer = frames.at(slot)->uniform;
        std::memcpy(buffer.mapped, data, FRAME_FLOATS * viewCount * sizeof(float));
    }
    void writeInstances(uint32_t slotIndex, const float* data, size_t count) {
        auto& slot = *frames.at(slotIndex);
        if (count == 0) { slot.instanceCount = 0; return; }
        if (count > slot.instanceCapacity) {
            // Only a retired slot may be updated by the host. Grow amortized; keep old
            // allocation if allocation or mapping fails.
            size_t capacity = std::max(count, std::max<size_t>(64, slot.instanceCapacity * 2));
            auto next = std::make_unique<Buffer>(device);
            VkDeviceSize bytes = VkDeviceSize(capacity) * DRAW_FLOATS * sizeof(float);
            allocateBuffer(*next, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            check(vkMapMemory(device, next->memory, 0, bytes, 0, &next->mapped), "vkMapMemory(instances)");
            slot.instances = std::move(next);
            slot.instanceCapacity = capacity;
        }
        std::memcpy(slot.instances->mapped, data, count * DRAW_FLOATS * sizeof(float));
        slot.instanceCount = count;
    }
    // Shared host-visible staging and device-local destination allocation.
    void allocateBuffer(Buffer& dst, VkDeviceSize size, VkBufferUsageFlags usage,
                        VkMemoryPropertyFlags flags) {
        require(size > 0, "Empty Vulkan buffer");
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device, &bi, nullptr, &dst.buffer), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, dst.buffer, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size; ai.memoryTypeIndex = memoryType(req.memoryTypeBits, flags);
        check(vkAllocateMemory(device, &ai, nullptr, &dst.memory), "vkAllocateMemory");
        check(vkBindBufferMemory(device, dst.buffer, dst.memory, 0), "vkBindBufferMemory");
    }
    void uploadGeometry(Mesh& dst, const void* vertices, VkDeviceSize vertexBytes,
                        const void* indices, VkDeviceSize indexBytes) {
        Buffer staging(device);
        const VkDeviceSize total = vertexBytes + indexBytes;
        allocateBuffer(staging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkMapMemory(device, staging.memory, 0, total, 0, &staging.mapped), "vkMapMemory(geometry)");
        std::memcpy(staging.mapped, vertices, static_cast<size_t>(vertexBytes));
        std::memcpy(static_cast<uint8_t*>(staging.mapped) + vertexBytes, indices, static_cast<size_t>(indexBytes));
        allocateBuffer(dst.vertex, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        allocateBuffer(dst.index, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        submitImmediate([&](VkCommandBuffer cb) {
            VkBufferCopy vertexCopy{0, 0, vertexBytes}, indexCopy{vertexBytes, 0, indexBytes};
            vkCmdCopyBuffer(cb, staging.buffer, dst.vertex.buffer, 1, &vertexCopy);
            vkCmdCopyBuffer(cb, staging.buffer, dst.index.buffer, 1, &indexCopy);
            VkBufferMemoryBarrier barriers[2]{};
            for (auto& barrier : barriers) {
                barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.size = VK_WHOLE_SIZE;
            }
            barriers[0].buffer = dst.vertex.buffer; barriers[0].dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            barriers[1].buffer = dst.index.buffer; barriers[1].dstAccessMask = VK_ACCESS_INDEX_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                0, 0, nullptr, 2, barriers, 0, nullptr);
        });
    }
    std::unique_ptr<Texture> makeTexture(uint32_t width, uint32_t height) {
        auto tex = std::make_unique<Texture>(device);
        tex->width = width; tex->height = height;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        VkFormatProperties formatProps{};
        vkGetPhysicalDeviceFormatProperties(physical, ci.format, &formatProps);
        const auto blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        uint32_t mipLevels = 1;
        if ((formatProps.optimalTilingFeatures & blit) == blit) {
            for (uint32_t dim = std::max(width, height); dim > 1; dim >>= 1) ++mipLevels;
        }
        tex->mipLevels = mipLevels;
        ci.extent = {width, height, 1}; ci.mipLevels = mipLevels; ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (mipLevels > 1) ci.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device, &ci, nullptr, &tex->image), "vkCreateImage");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, tex->image, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &ai, nullptr, &tex->memory), "vkAllocateMemory(image)");
        check(vkBindImageMemory(device, tex->image, tex->memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = tex->image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ci.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 1};
        check(vkCreateImageView(device, &vi, nullptr, &tex->view), "vkCreateImageView");
        tex->pool = makePool(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1);
        tex->set = allocateSet(tex->pool, textureLayout);
        VkDescriptorImageInfo info{sampler, tex->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = tex->set; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

        return tex;
    }
    void recordTexture(VkCommandBuffer cb, const Texture& tex, VkBuffer staging, VkDeviceSize offset) {
        const auto width = tex.width, height = tex.height, mipLevels = tex.mipLevels;

        auto transition = [&](uint32_t first, uint32_t count, VkImageLayout oldLayout,
                              VkImageLayout newLayout, VkAccessFlags src, VkAccessFlags dst,
                              VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = oldLayout; barrier.newLayout = newLayout;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = tex.image;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, 1};
            barrier.srcAccessMask = src; barrier.dstAccessMask = dst;
            vkCmdPipelineBarrier(cb, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        };
        transition(0, mipLevels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy region{};
        region.bufferOffset = offset;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {width, height, 1};
        vkCmdCopyBufferToImage(cb, staging, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        int32_t w = static_cast<int32_t>(width), h = static_cast<int32_t>(height);
        for (uint32_t level = 1; level < mipLevels; ++level) {
            transition(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            int32_t nextW = std::max(1, w / 2), nextH = std::max(1, h / 2);
            VkImageBlit blitRegion{};
            blitRegion.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
            blitRegion.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
            blitRegion.srcOffsets[1] = {w, h, 1};
            blitRegion.dstOffsets[1] = {nextW, nextH, 1};
            vkCmdBlitImage(cb, tex.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blitRegion, VK_FILTER_LINEAR);
            transition(level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            w = nextW; h = nextH;
        }
        transition(mipLevels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    void upload(Buffer& dst, const void* bytes, VkDeviceSize size, VkBufferUsageFlags usage, bool persistent = false) {
        allocateBuffer(dst, size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkMapMemory(device, dst.memory, 0, size, 0, &dst.mapped), "vkMapMemory");
        std::memcpy(dst.mapped, bytes, static_cast<size_t>(size));
        if (!persistent) { vkUnmapMemory(device, dst.memory); dst.mapped = nullptr; }
    }
    VkPipeline pipeline(int blend, int cull, bool depthWrite, bool sky = false, bool shadow = false) {
        require(blend >= 0 && blend <= 2 && cull >= 0 && cull <= 2, "Invalid pipeline variant");
        const int key = (shadow ? 36 : sky ? 18 : 0) + blend * 6 + cull * 2 + int(depthWrite);
        auto found = pipelines.find(key);
        if (found != pipelines.end()) return found->second;
        // Reserve map node before creating GPU resources, so allocation failures cannot leak them.
        auto slot = pipelines.emplace(key, VK_NULL_HANDLE).first;
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = shadow ? shadowVert : sky ? skyVert : vert; stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = shadow ? shadowFrag : sky ? skyFrag : frag; stages[1].pName = "main";
        VkVertexInputBindingDescription bindings[] = {
            {0, VERTEX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
            {1, DRAW_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_INSTANCE}
        };
        VkVertexInputAttributeDescription attr[] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)},
            {3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
            {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
            {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32},
            {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
            {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64},
            {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 80},
            {9, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 96},
            {10, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 112},
        };
        VkVertexInputAttributeDescription shadowAttr[] = {attr[0], attr[3], attr[4], attr[5], attr[6]};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = sky ? 0 : 2; vi.pVertexBindingDescriptions = bindings;
        vi.vertexAttributeDescriptionCount = sky ? 0 : shadow ? 5 : 11;
        vi.pVertexAttributeDescriptions = shadow ? shadowAttr : attr;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1; vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = cull == 1 ? VK_CULL_MODE_BACK_BIT : cull == 2 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.f;
        rs.depthBiasEnable = shadow;
        rs.depthBiasSlopeFactor = shadow ? 2.5f : 0.f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = shadow ? VK_SAMPLE_COUNT_1_BIT : samples;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = sky ? VK_FALSE : VK_TRUE; ds.depthWriteEnable = sky ? VK_FALSE : depthWrite; ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState ba{};
        ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        ba.blendEnable = blend != 0;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        ba.dstColorBlendFactor = blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        // Match the existing GL blendFuncSeparate alpha equation, not premultiplied alpha.
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        ba.dstAlphaBlendFactor = blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        bs.attachmentCount = shadow ? 0 : 1; bs.pAttachments = shadow ? nullptr : &ba;
        VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2; dyn.pDynamicStates = states;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vi; pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp; pi.pRasterizationState = &rs; pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds; pi.pColorBlendState = &bs; pi.pDynamicState = &dyn;
        pi.layout = layout; pi.renderPass = shadow ? shadowPass : pass; pi.subpass = shadow ? 0 : subpass;
        auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &slot->second);
        if (result != VK_SUCCESS) {
            if (slot->second) vkDestroyPipeline(device, slot->second, nullptr);
            pipelines.erase(slot);
            check(result, "vkCreateGraphicsPipelines");
        }
        return slot->second;
    }
};
}
namespace {
void recordBatches(JNIEnv* env, jlong renderer, jlong command, jlong mesh, jint frameSlot,
                   jintArray commands, jlongArray textures, jint firstBatch, jint batchCount, jboolean shadow) {
        constexpr int STRIDE = 7;
        auto& r = *from<Renderer*>(renderer);
        require(frameSlot >= 0, "Invalid frame slot");
        auto& slot = *r.frames.at(static_cast<size_t>(frameSlot));
        auto& m = *r.meshes.at(mesh);
        require(firstBatch >= 0 && batchCount >= 0, "Invalid batch range");
        const jsize count = batchCount * STRIDE;
        require(int64_t(firstBatch + batchCount) * STRIDE <= env->GetArrayLength(commands) &&
            firstBatch + batchCount <= env->GetArrayLength(textures), "Invalid batch arrays");
        std::vector<jint> cmds(count);
        std::vector<jlong> tex(batchCount);
        if (!count) return;
        env->GetIntArrayRegion(commands, firstBatch * STRIDE, count, cmds.data());
        if (!env->ExceptionCheck()) env->GetLongArrayRegion(textures, firstBatch, batchCount, tex.data());
        require(!env->ExceptionCheck() && slot.instances != nullptr, "Batch data read failed");
        const bool depthOnly = shadow == JNI_TRUE;
        auto cb = from<VkCommandBuffer>(command);
        VkBuffer buffers[] = {m.vertex.buffer, slot.instances->buffer};
        const VkDeviceSize offsets[] = {0, 0};
        vkCmdBindVertexBuffers(cb, 0, 2, buffers, offsets);
        vkCmdBindIndexBuffer(cb, m.index.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, r.layout, 0, 1, &slot.set, 0, nullptr);
        VkPipeline lastPipeline = VK_NULL_HANDLE;
        VkDescriptorSet lastTexture = VK_NULL_HANDLE;
        for (int i = 0; i < count; i += STRIDE) {
            const int first = cmds[i], indices = cmds[i+1], base = cmds[i+2];
            const int start = cmds[i+3], instances = cmds[i+4], blend = cmds[i+5], variant = cmds[i+6];
            require(first >= 0 && indices > 0 && indices % 3 == 0 &&
                uint64_t(first) + uint64_t(indices) <= m.count && base >= 0 &&
                uint32_t(base) < m.vertexCount && start >= 0 && instances > 0 &&
                uint64_t(start) + uint64_t(instances) <= slot.instanceCount &&
                variant >= 0 && variant <= 5, "Invalid batch range or variant");
            require(depthOnly || uint64_t(start) + uint64_t(instances) - 1 <= r.maxInstanceIndex,
                "Instance range exceeds device multiview limit");
            auto pipe = r.pipeline(blend, variant / 2, (variant & 1) != 0, false, depthOnly);
            if (pipe != lastPipeline) {
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                lastPipeline = pipe;
            }
            if (!depthOnly) {
                auto set = r.textures.at(tex[i / STRIDE])->set;
                if (set != lastTexture) {
                    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, r.layout, 1, 1, &set, 0, nullptr);
                    lastTexture = set;
                }
            }
            vkCmdDrawIndexed(cb, static_cast<uint32_t>(indices), static_cast<uint32_t>(instances),
                static_cast<uint32_t>(first), base, static_cast<uint32_t>(start));
        }
}
}
#define JNI_METHOD(name) Java_io_github_rehaancubess_joyframe_vulkan_NativeVulkan_##name
extern "C" {
JNIEXPORT jlong JNICALL JNI_METHOD(create)(JNIEnv* env, jobject, jlong physical, jlong device,
    jlong pass, jint subpass, jint samples, jlong queue, jint family, jint slots, jint shadowSize, jboolean multiview, jbyteArray vs, jbyteArray fs, jbyteArray sv, jbyteArray sf, jbyteArray shv, jbyteArray shf) {
    try {
        auto r = std::make_unique<Renderer>(from<VkPhysicalDevice>(physical), from<VkDevice>(device),
            from<VkRenderPass>(pass), static_cast<uint32_t>(subpass), static_cast<VkSampleCountFlagBits>(samples),
            from<VkQueue>(queue), static_cast<uint32_t>(family), static_cast<uint32_t>(slots), static_cast<uint32_t>(shadowSize), multiview == JNI_TRUE);
        r->init(env, vs, fs, sv, sf, shv, shf);
        return to(r.release());
    } catch (const std::exception& e) { report(env, e); return 0; }
}
JNIEXPORT jlong JNICALL JNI_METHOD(upload)(JNIEnv* env, jobject, jlong renderer, jfloatArray vertices, jintArray indices) {
    try {
        auto& r = *from<Renderer*>(renderer);
        auto vcount = env->GetArrayLength(vertices), icount = env->GetArrayLength(indices);
        require(vcount > 0 && vcount % VERTEX_FLOATS == 0 && icount > 0, "Invalid mesh");
        std::vector<float> v(vcount);
        std::vector<jint> i(icount);
        env->GetFloatArrayRegion(vertices, 0, vcount, v.data());
        require(!env->ExceptionCheck(), "Vertex read failed");
        env->GetIntArrayRegion(indices, 0, icount, i.data());
        require(!env->ExceptionCheck(), "Index read failed");
        for (auto idx : i) require(idx >= 0 && static_cast<uint32_t>(idx) < static_cast<uint32_t>(vcount) / VERTEX_FLOATS, "Index outside vertex buffer");
        static_assert(sizeof(jint) == sizeof(uint32_t));
        auto m = std::make_unique<Mesh>(r.device);
        r.uploadGeometry(*m, v.data(), v.size() * sizeof(float), i.data(), i.size() * sizeof(jint));
        m->count = static_cast<uint32_t>(icount);
        m->vertexCount = static_cast<uint32_t>(vcount) / VERTEX_FLOATS;
        auto id = r.nextMesh++;
        r.meshes.emplace(id, std::move(m));
        return id;
    } catch (const std::exception& e) { report(env, e); return 0; }
}
JNIEXPORT void JNICALL JNI_METHOD(releaseMesh)(JNIEnv*, jobject, jlong renderer, jlong mesh) {
    from<Renderer*>(renderer)->meshes.erase(mesh);
}
JNIEXPORT jlongArray JNICALL JNI_METHOD(uploadTextures)(JNIEnv* env, jobject, jlong renderer,
    jintArray dimensions, jobjectArray rgba) {
    try {
        auto& r = *from<Renderer*>(renderer);
        const jsize count = env->GetArrayLength(rgba);
        require(count > 0 && count <= 64 && env->GetArrayLength(dimensions) == count * 2,
            "Invalid texture batch dimensions");
        std::vector<jint> dims(count * 2);
        env->GetIntArrayRegion(dimensions, 0, count * 2, dims.data());
        require(!env->ExceptionCheck(), "Texture dimensions read failed");
        std::vector<VkDeviceSize> offsets(count);
        VkDeviceSize total = 0;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(r.physical, &props);
        for (jsize i = 0; i < count; ++i) {
            const auto w = dims[i * 2], h = dims[i * 2 + 1];
            require(w > 0 && h > 0 && uint32_t(w) <= props.limits.maxImageDimension2D &&
                uint32_t(h) <= props.limits.maxImageDimension2D, "Invalid texture dimensions");
            const uint64_t bytes = uint64_t(w) * uint64_t(h) * 4;
            auto pixels = static_cast<jbyteArray>(env->GetObjectArrayElement(rgba, i));
            require(!env->ExceptionCheck() && pixels != nullptr, "Missing texture pixels");
            const bool valid = bytes == uint64_t(env->GetArrayLength(pixels));
            env->DeleteLocalRef(pixels);
            require(valid, "Invalid texture byte count");
            offsets[i] = total;
            total += bytes;
        }
        require(total <= SIZE_MAX, "Texture staging size exceeds address space");
        require(count == 1 || total <= 32ULL * 1024 * 1024, "Texture batch exceeds staging budget");
        auto result = env->NewLongArray(count);
        require(result != nullptr && !env->ExceptionCheck(), "Texture result allocation failed");
        Buffer staging(r.device);
        r.allocateBuffer(staging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkMapMemory(r.device, staging.memory, 0, total, 0, &staging.mapped), "vkMapMemory(textures)");
        std::vector<std::unique_ptr<Texture>> pending;
        pending.reserve(count);
        for (jsize i = 0; i < count; ++i) {
            auto pixels = static_cast<jbyteArray>(env->GetObjectArrayElement(rgba, i));
            require(!env->ExceptionCheck() && pixels != nullptr, "Missing texture pixels");
            env->GetByteArrayRegion(pixels, 0, env->GetArrayLength(pixels),
                reinterpret_cast<jbyte*>(static_cast<uint8_t*>(staging.mapped) + offsets[i]));
            env->DeleteLocalRef(pixels);
            require(!env->ExceptionCheck(), "Texture read failed");
            pending.push_back(r.makeTexture(static_cast<uint32_t>(dims[i*2]), static_cast<uint32_t>(dims[i*2+1])));
        }
        r.submitImmediate([&](VkCommandBuffer cb) {
            for (jsize i = 0; i < count; ++i)
                r.recordTexture(cb, *pending[i], staging.buffer, offsets[i]);
        });
        // Publish only after every image is ready. Roll back partial map insertion on failure.
        std::vector<jlong> ids(count, 0);
        try {
            for (jsize i = 0; i < count; ++i) {
                const auto id = r.nextTexture++;
                r.textures.emplace(id, std::move(pending[i]));
                ids[i] = id;
            }
            env->SetLongArrayRegion(result, 0, count, ids.data());
            require(!env->ExceptionCheck(), "Texture result write failed");
        } catch (...) {
            for (auto id : ids) if (id) r.textures.erase(id);
            throw;
        }
        return result;
    } catch (const std::exception& e) { report(env, e); return nullptr; }
}
JNIEXPORT void JNICALL JNI_METHOD(releaseTexture)(JNIEnv*, jobject, jlong renderer, jlong texture) {
    from<Renderer*>(renderer)->textures.erase(texture);
}
JNIEXPORT void JNICALL JNI_METHOD(updateFrame)(JNIEnv* env, jobject, jlong renderer, jint slot, jfloatArray uniforms) {
    try {
        auto& r = *from<Renderer*>(renderer);
        const auto count = static_cast<jsize>(FRAME_FLOATS * r.viewCount);
        require(slot >= 0 && env->GetArrayLength(uniforms) == count, "Invalid frame uniforms");
        std::array<float, FRAME_FLOATS * 2> data{};
        env->GetFloatArrayRegion(uniforms, 0, count, data.data());
        require(!env->ExceptionCheck(), "Frame uniform read failed");
        r.writeFrame(static_cast<uint32_t>(slot), data.data());
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(updateInstances)(JNIEnv* env, jobject, jlong renderer, jint slot, jfloatArray instances) {
    try {
        auto count = env->GetArrayLength(instances);
        require(slot >= 0 && count % DRAW_FLOATS == 0, "Invalid instance data");
        std::vector<float> data(count);
        if (count) env->GetFloatArrayRegion(instances, 0, count, data.data());
        require(!env->ExceptionCheck(), "Instance data read failed");
        from<Renderer*>(renderer)->writeInstances(static_cast<uint32_t>(slot), data.data(), count / DRAW_FLOATS);
    } catch (const std::exception& e) { report(env, e); }
}
/** As updateInstances, for the first floatCount floats of a reused array. */
JNIEXPORT void JNICALL JNI_METHOD(updateInstancesRange)(JNIEnv* env, jobject, jlong renderer, jint slot,
    jfloatArray instances, jint floatCount) {
    try {
        require(slot >= 0 && floatCount >= 0 && floatCount % DRAW_FLOATS == 0 &&
            floatCount <= env->GetArrayLength(instances), "Invalid instance data");
        std::vector<float> data(static_cast<size_t>(floatCount));
        if (floatCount) env->GetFloatArrayRegion(instances, 0, floatCount, data.data());
        require(!env->ExceptionCheck(), "Instance data read failed");
        from<Renderer*>(renderer)->writeInstances(static_cast<uint32_t>(slot), data.data(), floatCount / DRAW_FLOATS);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(prewarm)(JNIEnv* env, jobject, jlong renderer, jint blend, jint cull, jboolean depthWrite) {
    try { from<Renderer*>(renderer)->pipeline(blend, cull, depthWrite == JNI_TRUE); }
    catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(viewport)(JNIEnv*, jobject, jlong command, jint x, jint y, jint width, jint height) {
    auto cb = from<VkCommandBuffer>(command);
    VkViewport vp{float(x), float(y), float(width), float(height), 0.f, 1.f};
    VkRect2D rect{{x, y}, {static_cast<uint32_t>(width), static_cast<uint32_t>(height)}};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &rect);
}
JNIEXPORT void JNICALL JNI_METHOD(beginShadow)(JNIEnv* env, jobject, jlong renderer, jlong command, jint frameSlot) {
    try {
        auto& r = *from<Renderer*>(renderer);
        require(frameSlot >= 0, "Invalid shadow frame slot");
        auto& slot = *r.frames.at(static_cast<size_t>(frameSlot));
        auto cb = from<VkCommandBuffer>(command);
        VkClearValue clear{};
        clear.depthStencil = {1.f, 0};
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = r.shadowPass; begin.framebuffer = slot.shadowFramebuffer;
        begin.renderArea = {{0,0}, {r.shadowSize,r.shadowSize}};
        begin.clearValueCount = 1; begin.pClearValues = &clear;
        vkCmdBeginRenderPass(cb, &begin, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0.f, 0.f, float(r.shadowSize), float(r.shadowSize), 0.f, 1.f};
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &begin.renderArea);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(endShadow)(JNIEnv*, jobject, jlong command) {
    vkCmdEndRenderPass(from<VkCommandBuffer>(command));
}
JNIEXPORT void JNICALL JNI_METHOD(drawSky)(JNIEnv* env, jobject, jlong renderer, jlong command, jint frameSlot) {
    try {
        auto& r = *from<Renderer*>(renderer);
        require(frameSlot >= 0, "Invalid sky frame slot");
        auto cb = from<VkCommandBuffer>(command);
        auto set = r.frames.at(static_cast<size_t>(frameSlot))->set;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, r.pipeline(0, 0, false, true));
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, r.layout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(cb, 3, 1, 0, 0);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(drawBatches)(JNIEnv* env, jobject, jlong renderer, jlong command, jlong mesh,
    jint frameSlot, jintArray commands, jlongArray textures, jboolean shadow) {
    try {
        recordBatches(env, renderer, command, mesh, frameSlot, commands, textures, 0,
            env->GetArrayLength(textures), shadow);
    } catch (const std::exception& e) { report(env, e); }
}
/** As drawBatches, for batches [firstBatch, firstBatch + batchCount) of reused arrays. */
JNIEXPORT void JNICALL JNI_METHOD(drawBatchRange)(JNIEnv* env, jobject, jlong renderer, jlong command, jlong mesh,
    jint frameSlot, jintArray commands, jlongArray textures, jint firstBatch, jint batchCount, jboolean shadow) {
    try {
        recordBatches(env, renderer, command, mesh, frameSlot, commands, textures, firstBatch, batchCount, shadow);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(destroy)(JNIEnv*, jobject, jlong renderer) { delete from<Renderer*>(renderer); }
}
