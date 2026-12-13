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
struct Renderer {
    VkPhysicalDevice physical;
    VkDevice device;
    VkRenderPass pass;
    uint32_t subpass;
    VkSampleCountFlagBits samples;
    VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::map<int, VkPipeline> pipelines;
    std::map<jlong, std::unique_ptr<Mesh>> meshes;
    jlong nextMesh = 1;

    Renderer(VkPhysicalDevice p, VkDevice d, VkRenderPass rp, uint32_t s, VkSampleCountFlagBits ms)
      : physical(p), device(d), pass(rp), subpass(s), samples(ms) {}
    ~Renderer() {
        meshes.clear();
        for (auto& kv : pipelines) vkDestroyPipeline(device, kv.second, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (vert) vkDestroyShaderModule(device, vert, nullptr);
        if (frag) vkDestroyShaderModule(device, frag, nullptr);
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
    void init(JNIEnv* env, jbyteArray vs, jbyteArray fs) {
        vert = shader(env, vs);
        frag = shader(env, fs);
        VkPushConstantRange range{};
        range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        range.size = 20 * sizeof(float);
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.pushConstantRangeCount = 1;
        ci.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device, &ci, nullptr, &layout), "vkCreatePipelineLayout");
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
    VkPipeline pipeline(int blend, int cull, bool depthWrite) {
        require(blend >= 0 && blend <= 2 && cull >= 0 && cull <= 2, "Invalid pipeline variant");
        const int key = blend * 6 + cull * 2 + int(depthWrite);
        auto found = pipelines.find(key);
        if (found != pipelines.end()) return found->second;
        // Reserve map node before creating GPU resources, so allocation failures cannot leak them.
        auto slot = pipelines.emplace(key, VK_NULL_HANDLE).first;
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vert; stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = frag; stages[1].pName = "main";
        VkVertexInputBindingDescription binding{0, 3 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &binding;
        vi.vertexAttributeDescriptionCount = 1; vi.pVertexAttributeDescriptions = &attr;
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
        ds.depthTestEnable = VK_TRUE; ds.depthWriteEnable = depthWrite; ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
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
    jlong pass, jint subpass, jint samples, jbyteArray vs, jbyteArray fs) {
    try {
        auto r = std::make_unique<Renderer>(from<VkPhysicalDevice>(physical), from<VkDevice>(device),
            from<VkRenderPass>(pass), static_cast<uint32_t>(subpass), static_cast<VkSampleCountFlagBits>(samples));
        r->init(env, vs, fs);
        return to(r.release());
    } catch (const std::exception& e) { report(env, e); return 0; }
}
JNIEXPORT jlong JNICALL JNI_METHOD(upload)(JNIEnv* env, jobject, jlong renderer, jfloatArray vertices, jintArray indices) {
    try {
        auto& r = *from<Renderer*>(renderer);
        auto vcount = env->GetArrayLength(vertices), icount = env->GetArrayLength(indices);
        require(vcount > 0 && vcount % 3 == 0 && icount > 0, "Invalid mesh");
        std::vector<float> v(vcount);
        std::vector<jint> i(icount);
        env->GetFloatArrayRegion(vertices, 0, vcount, v.data());
        require(!env->ExceptionCheck(), "Vertex read failed");
        env->GetIntArrayRegion(indices, 0, icount, i.data());
        require(!env->ExceptionCheck(), "Index read failed");
        for (auto idx : i) require(idx >= 0 && idx < vcount / 3, "Index outside vertex buffer");
        static_assert(sizeof(jint) == sizeof(uint32_t));
        auto m = std::make_unique<Mesh>(r.device);
        r.upload(m->vertex, v.data(), v.size() * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        r.upload(m->index, i.data(), i.size() * sizeof(jint), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m->count = static_cast<uint32_t>(icount);
        m->vertexCount = static_cast<uint32_t>(vcount / 3);
        auto id = r.nextMesh++;
        r.meshes.emplace(id, std::move(m));
        return id;
    } catch (const std::exception& e) { report(env, e); return 0; }
}
JNIEXPORT void JNICALL JNI_METHOD(releaseMesh)(JNIEnv*, jobject, jlong renderer, jlong mesh) {
    from<Renderer*>(renderer)->meshes.erase(mesh);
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
JNIEXPORT void JNICALL JNI_METHOD(draw)(JNIEnv* env, jobject, jlong renderer, jlong command, jlong mesh,
    jint first, jint count, jint baseVertex, jfloatArray push, jint blend, jint cull, jboolean depthWrite) {
    try {
        auto& r = *from<Renderer*>(renderer);
        auto& m = *r.meshes.at(mesh);
        require(first >= 0 && count > 0 && count % 3 == 0 &&
            uint64_t(first) + uint64_t(count) <= m.count && baseVertex >= 0 &&
            uint32_t(baseVertex) < m.vertexCount, "Invalid draw range");
        require(env->GetArrayLength(push) == 20, "Expected 80-byte push constants");
        std::array<float, 20> data{};
        env->GetFloatArrayRegion(push, 0, 20, data.data());
        require(!env->ExceptionCheck(), "Push constant read failed");
        auto pipe = r.pipeline(blend, cull, depthWrite == JNI_TRUE);
        auto cb = from<VkCommandBuffer>(command);
        const VkDeviceSize offset = 0;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindVertexBuffers(cb, 0, 1, &m.vertex.buffer, &offset);
        vkCmdBindIndexBuffer(cb, m.index.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdPushConstants(cb, r.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(data), data.data());
        vkCmdDrawIndexed(cb, static_cast<uint32_t>(count), 1, static_cast<uint32_t>(first), baseVertex, 0);
    } catch (const std::exception& e) { report(env, e); }
}
JNIEXPORT void JNICALL JNI_METHOD(destroy)(JNIEnv*, jobject, jlong renderer) { delete from<Renderer*>(renderer); }
}
