// SPDX-License-Identifier: Apache-2.0
#include <jni.h>
#include <vulkan/vulkan.h>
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
    explicit Buffer(VkDevice d) : device(d) {}
    ~Buffer() {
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
constexpr uint32_t VERTEX_FLOATS = 8, DRAW_FLOATS = 32, FRAME_FLOATS = 156;
struct Texture {
    VkDevice device;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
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
    VkDescriptorSet set = VK_NULL_HANDLE;
    explicit FrameSlot(VkDevice d) : uniform(d) {}
};
struct Renderer {
    VkPhysicalDevice physical;
    VkDevice device;
    VkRenderPass pass;
    uint32_t subpass;
    VkSampleCountFlagBits samples;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkShaderModule skyVert = VK_NULL_HANDLE, skyFrag = VK_NULL_HANDLE;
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
             VkQueue q, uint32_t family, uint32_t slots)
      : physical(p), device(d), pass(rp), subpass(s), samples(ms), queue(q), queueFamily(family), slotCount(slots) {}
    ~Renderer() {
        meshes.clear();
        for (auto& kv : pipelines) vkDestroyPipeline(device, kv.second, nullptr);
        textures.clear();
        if (framePool) vkDestroyDescriptorPool(device, framePool, nullptr);
        frames.clear();
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (textureLayout) vkDestroyDescriptorSetLayout(device, textureLayout, nullptr);
        if (frameLayout) vkDestroyDescriptorSetLayout(device, frameLayout, nullptr);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        if (uploads) vkDestroyCommandPool(device, uploads, nullptr);
        if (vert) vkDestroyShaderModule(device, vert, nullptr);
        if (frag) vkDestroyShaderModule(device, frag, nullptr);
        if (skyVert) vkDestroyShaderModule(device, skyVert, nullptr);
        if (skyFrag) vkDestroyShaderModule(device, skyFrag, nullptr);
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
    void init(JNIEnv* env, jbyteArray vs, jbyteArray fs, jbyteArray sv, jbyteArray sf) {
        vert = shader(env, vs);
        frag = shader(env, fs);
        skyVert = shader(env, sv);
        skyFrag = shader(env, sf);
        VkPushConstantRange range{};
        range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        range.size = DRAW_FLOATS * sizeof(float);
        frameLayout = makeLayout(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        textureLayout = makeLayout(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT);
        VkDescriptorSetLayout sets[] = {frameLayout, textureLayout};
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = 2; ci.pSetLayouts = sets;
        ci.pushConstantRangeCount = 1;
        ci.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device, &ci, nullptr, &layout), "vkCreatePipelineLayout");
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT; cp.queueFamilyIndex = queueFamily;
        check(vkCreateCommandPool(device, &cp, nullptr, &uploads), "vkCreateCommandPool");
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.maxLod = 0.f;
        check(vkCreateSampler(device, &si, nullptr, &sampler), "vkCreateSampler");
        framePool = makePool(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, slotCount);
        std::array<float, FRAME_FLOATS> empty{};
        for (uint32_t i = 0; i < slotCount; ++i) {
            auto slot = std::make_unique<FrameSlot>(device);
            upload(slot->uniform, empty.data(), sizeof(empty), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            slot->set = allocateSet(framePool, frameLayout);
            VkDescriptorBufferInfo info{slot->uniform.buffer, 0, sizeof(empty)};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = slot->set; write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &info;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
            frames.push_back(std::move(slot));
        }
        pipeline(0, 0, false, true);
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
        void* mapped = nullptr;
        const auto bytes = FRAME_FLOATS * sizeof(float);
        check(vkMapMemory(device, buffer.memory, 0, bytes, 0, &mapped), "vkMapMemory(frame)");
        std::memcpy(mapped, data, bytes);
        vkUnmapMemory(device, buffer.memory);
    }
    std::unique_ptr<Texture> makeTexture(uint32_t width, uint32_t height, const void* rgba, VkDeviceSize bytes) {
        auto tex = std::make_unique<Texture>(device);
        Buffer staging(device);
        upload(staging, rgba, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ci.extent = {width, height, 1}; ci.mipLevels = 1; ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device, &vi, nullptr, &tex->view), "vkCreateImageView");
        tex->pool = makePool(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1);
        tex->set = allocateSet(tex->pool, textureLayout);
        VkDescriptorImageInfo info{sampler, tex->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = tex->set; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &info;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = uploads; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool submitted = false;
        try {
            check(vkAllocateCommandBuffers(device, &ca, &cb), "vkAllocateCommandBuffers(upload)");
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(vkCreateFence(device, &fi, nullptr, &fence), "vkCreateFence(upload)");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(cb, &begin), "vkBeginCommandBuffer(upload)");
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = tex->image; barrier.subresourceRange = vi.subresourceRange;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {width, height, 1};
            vkCmdCopyBufferToImage(cb, staging.buffer, tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &barrier);
            check(vkEndCommandBuffer(cb), "vkEndCommandBuffer(upload)");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1; submit.pCommandBuffers = &cb;
            check(vkQueueSubmit(queue, 1, &submit, fence), "vkQueueSubmit(upload)");
            submitted = true;
            check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences(upload)");
            submitted = false;
        } catch (...) {
            // On device loss the host must tear down the session. On other wait errors
            // attempt to retire submitted work before releasing upload resources.
            if (submitted) vkQueueWaitIdle(queue);
            if (fence) vkDestroyFence(device, fence, nullptr);
            if (cb) vkFreeCommandBuffers(device, uploads, 1, &cb);
            throw;
        }
        vkDestroyFence(device, fence, nullptr);
        vkFreeCommandBuffers(device, uploads, 1, &cb);
        return tex;
    }
    void upload(Buffer& dst, const void* bytes, VkDeviceSize size, VkBufferUsageFlags usage) {
        require(size > 0, "Empty Vulkan buffer");
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device, &bi, nullptr, &dst.buffer), "vkCreateBuffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, dst.buffer, &req);
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(physical, &props);
        uint32_t type = props.memoryTypeCount;
        const auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) {
                type = i; break;
            }
        }
        require(type < props.memoryTypeCount, "No coherent host-visible Vulkan buffer memory");
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        check(vkAllocateMemory(device, &ai, nullptr, &dst.memory), "vkAllocateMemory");
        check(vkBindBufferMemory(device, dst.buffer, dst.memory, 0), "vkBindBufferMemory");
        void* mapped = nullptr;
        check(vkMapMemory(device, dst.memory, 0, size, 0, &mapped), "vkMapMemory");
        std::memcpy(mapped, bytes, static_cast<size_t>(size));
        vkUnmapMemory(device, dst.memory);
    }
    VkPipeline pipeline(int blend, int cull, bool depthWrite, bool sky = false) {
        require(blend >= 0 && blend <= 2 && cull >= 0 && cull <= 2, "Invalid pipeline variant");
        const int key = (sky ? 18 : 0) + blend * 6 + cull * 2 + int(depthWrite);
        auto found = pipelines.find(key);
        if (found != pipelines.end()) return found->second;
        // Reserve map node before creating GPU resources, so allocation failures cannot leak them.
        auto slot = pipelines.emplace(key, VK_NULL_HANDLE).first;
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = sky ? skyVert : vert; stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = sky ? skyFrag : frag; stages[1].pName = "main";
        VkVertexInputBindingDescription binding{0, VERTEX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr[] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)}
        };
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = sky ? 0 : 1; vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = sky ? 0 : 3; vi.pVertexAttributeDescriptions = attr;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1; vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = cull == 1 ? VK_CULL_MODE_BACK_BIT : cull == 2 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = samples;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = sky ? VK_FALSE : VK_TRUE; ds.depthWriteEnable = sky ? VK_FALSE : depthWrite; ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState ba{};
        ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        ba.blendEnable = blend != 0;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        ba.dstColorBlendFactor = blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = blend == 2 ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        bs.attachmentCount = 1; bs.pAttachments = &ba;
        VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2; dyn.pDynamicStates = states;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vi; pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp; pi.pRasterizationState = &rs; pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds; pi.pColorBlendState = &bs; pi.pDynamicState = &dyn;
        pi.layout = layout; pi.renderPass = pass; pi.subpass = subpass;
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
#define JNI_METHOD(name) Java_io_github_rehaancubess_joyframe_vulkan_NativeVulkan_##name
extern "C" {
JNIEXPORT jlong JNICALL JNI_METHOD(create)(JNIEnv* env, jobject, jlong physical, jlong device,
    jlong pass, jint subpass, jint samples, jlong queue, jint family, jint slots, jbyteArray vs, jbyteArray fs, jbyteArray sv, jbyteArray sf) {
    try {
        auto r = std::make_unique<Renderer>(from<VkPhysicalDevice>(physical), from<VkDevice>(device),
            from<VkRenderPass>(pass), static_cast<uint32_t>(subpass), static_cast<VkSampleCountFlagBits>(samples),
            from<VkQueue>(queue), static_cast<uint32_t>(family), static_cast<uint32_t>(slots));
        r->init(env, vs, fs, sv, sf);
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
        r.upload(m->vertex, v.data(), v.size() * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        r.upload(m->index, i.data(), i.size() * sizeof(jint), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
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
JNIEXPORT jlong JNICALL JNI_METHOD(uploadTexture)(JNIEnv* env, jobject, jlong renderer,
    jint width, jint height, jbyteArray rgba) {
    try {
        auto& r = *from<Renderer*>(renderer);
        require(width > 0 && height > 0, "Invalid texture dimensions");
        const uint64_t bytes = uint64_t(width) * uint64_t(height) * 4;
        require(bytes == uint64_t(env->GetArrayLength(rgba)), "Invalid texture byte count");
        std::vector<jbyte> pixels(static_cast<size_t>(bytes));
        env->GetByteArrayRegion(rgba, 0, static_cast<jsize>(bytes), pixels.data());
        require(!env->ExceptionCheck(), "Texture read failed");
        auto tex = r.makeTexture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels.data(), bytes);
        auto id = r.nextTexture++;
        r.textures.emplace(id, std::move(tex));
        return id;
    } catch (const std::exception& e) { report(env, e); return 0; }
}
JNIEXPORT void JNICALL JNI_METHOD(releaseTexture)(JNIEnv*, jobject, jlong renderer, jlong texture) {
    from<Renderer*>(renderer)->textures.erase(texture);
}
JNIEXPORT void JNICALL JNI_METHOD(updateFrame)(JNIEnv* env, jobject, jlong renderer, jint slot, jfloatArray uniforms) {
    try {
        require(slot >= 0 && env->GetArrayLength(uniforms) == FRAME_FLOATS, "Invalid frame uniforms");
        std::array<float, FRAME_FLOATS> data{};
        env->GetFloatArrayRegion(uniforms, 0, FRAME_FLOATS, data.data());
        require(!env->ExceptionCheck(), "Frame uniform read failed");
        from<Renderer*>(renderer)->writeFrame(static_cast<uint32_t>(slot), data.data());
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
JNIEXPORT void JNICALL JNI_METHOD(draw)(JNIEnv* env, jobject, jlong renderer, jlong command, jlong mesh,
    jint first, jint count, jint baseVertex, jint frameSlot, jlong texture, jfloatArray push, jint blend, jint cull, jboolean depthWrite) {
    try {
        auto& r = *from<Renderer*>(renderer);
        auto& m = *r.meshes.at(mesh);
        require(first >= 0 && count > 0 && count % 3 == 0 &&
            uint64_t(first) + uint64_t(count) <= m.count && baseVertex >= 0 &&
            uint32_t(baseVertex) < m.vertexCount, "Invalid draw range");
        require(frameSlot >= 0 && env->GetArrayLength(push) == DRAW_FLOATS, "Invalid draw uniforms");
        std::array<float, DRAW_FLOATS> data{};
        env->GetFloatArrayRegion(push, 0, DRAW_FLOATS, data.data());
        require(!env->ExceptionCheck(), "Push constant read failed");
        auto pipe = r.pipeline(blend, cull, depthWrite == JNI_TRUE);
        auto cb = from<VkCommandBuffer>(command);
        const VkDeviceSize offset = 0;
        VkDescriptorSet sets[] = {r.frames.at(static_cast<size_t>(frameSlot))->set, r.textures.at(texture)->set};
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, r.layout, 0, 2, sets, 0, nullptr);
        vkCmdBindVertexBuffers(cb, 0, 1, &m.vertex.buffer, &offset);
        vkCmdBindIndexBuffer(cb, m.index.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdPushConstants(cb, r.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(data), data.data());
        vkCmdDrawIndexed(cb, static_cast<uint32_t>(count), 1, static_cast<uint32_t>(first), baseVertex, 0);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(destroy)(JNIEnv*, jobject, jlong renderer) { delete from<Renderer*>(renderer); }
}
