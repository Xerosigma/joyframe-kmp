// SPDX-License-Identifier: Apache-2.0
// Software Vulkan regression: execute the production JNI renderer, not a mock.
#include "../../main/cpp/renderer.cpp"
#include <atomic>
#include <fstream>
#include <iostream>

namespace {
constexpr uint32_t W = 64, H = 64;
std::atomic<int> validationErrors{0};
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ++validationErrors;
    std::cerr << "Validation: " << data->pMessage << "\n";
    return VK_FALSE;
}
void javaCheck(JNIEnv* env) {
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); throw std::runtime_error("JNI renderer exception"); }
}
jbyteArray bytes(JNIEnv* env, const std::string& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    require(bool(in), ("Missing shader: " + file).c_str());
    auto size = in.tellg();
    require(size > 0 && size < INT32_MAX, "Invalid shader size");
    std::vector<jbyte> data(static_cast<size_t>(size));
    in.seekg(0); in.read(reinterpret_cast<char*>(data.data()), size);
    require(bool(in), "Shader read failed");
    auto array = env->NewByteArray(static_cast<jsize>(data.size()));
    javaCheck(env); env->SetByteArrayRegion(array, 0, static_cast<jsize>(data.size()), data.data());
    javaCheck(env); return array;
}
jfloatArray floats(JNIEnv* env, const std::vector<float>& data) {
    auto array = env->NewFloatArray(static_cast<jsize>(data.size()));
    javaCheck(env); env->SetFloatArrayRegion(array, 0, static_cast<jsize>(data.size()), data.data());
    javaCheck(env); return array;
}
jintArray ints(JNIEnv* env, const std::vector<jint>& data) {
    auto array = env->NewIntArray(static_cast<jsize>(data.size()));
    javaCheck(env); env->SetIntArrayRegion(array, 0, static_cast<jsize>(data.size()), data.data());
    javaCheck(env); return array;
}
jlongArray longs(JNIEnv* env, const std::vector<jlong>& data) {
    auto array = env->NewLongArray(static_cast<jsize>(data.size()));
    javaCheck(env); env->SetLongArrayRegion(array, 0, static_cast<jsize>(data.size()), data.data());
    javaCheck(env); return array;
}
struct Host {
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    void init() {
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extensions[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
        VkValidationFeatureEnableEXT sync = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT features{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
        features.enabledValidationFeatureCount = 1; features.pEnabledValidationFeatures = &sync;
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug.pfnUserCallback = debugCallback;
        features.pNext = &debug;
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Joyframe offscreen runtime smoke";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pNext = &features; ci.pApplicationInfo = &app; ci.enabledLayerCount = 1;
        ci.ppEnabledLayerNames = &layer; ci.enabledExtensionCount = 2; ci.ppEnabledExtensionNames = extensions;
        check(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance");
        auto createDebug = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        require(createDebug != nullptr, "Debug utils missing");
        check(createDebug(instance, &debug, nullptr, &messenger), "vkCreateDebugUtilsMessengerEXT");
        uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
        require(count > 0, "No Vulkan physical device");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "vkEnumeratePhysicalDevices");
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(candidate, &props);
            if (props.apiVersion < VK_API_VERSION_1_1) continue;
            VkPhysicalDeviceMultiviewFeatures mv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
            VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f.pNext = &mv;
            vkGetPhysicalDeviceFeatures2(candidate, &f);
            if (!mv.multiview) continue;
            uint32_t n = 0; vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, nullptr);
            std::vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, families.data());
            for (uint32_t i = 0; i < n; ++i) if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                physical = candidate; family = i; break;
            }
            if (physical) { std::cout << "Vulkan device: " << props.deviceName << "\n"; break; }
        }
        require(physical != VK_NULL_HANDLE, "No graphics/multiview device");
        float priority = 1.f;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = family; q.queueCount = 1; q.pQueuePriorities = &priority;
        VkPhysicalDeviceMultiviewFeatures mv{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
        mv.multiview = VK_TRUE;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.pNext = &mv; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &q;
        check(vkCreateDevice(physical, &dc, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, family, 0, &queue);
    }
    ~Host() {
        if (device) { vkDeviceWaitIdle(device); vkDestroyDevice(device, nullptr); }
        if (messenger) {
            auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            destroy(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    uint32_t memoryType(uint32_t bits) const {
        VkPhysicalDeviceMemoryProperties p{}; vkGetPhysicalDeviceMemoryProperties(physical, &p);
        for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
            if ((bits & (1u<<i)) && (p.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return i;
        throw std::runtime_error("No device-local memory");
    }
};
struct Image {
    VkDevice device;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    explicit Image(VkDevice d) : device(d) {}
    ~Image() {
        if (view) vkDestroyImageView(device, view, nullptr);
        if (image) vkDestroyImage(device, image, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
    }
    void create(const Host& host, uint32_t layers, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = format; ci.extent = {W,H,1};
        ci.mipLevels = 1; ci.arrayLayers = layers; ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = usage;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device,&ci,nullptr,&image),"vkCreateImage(test)");
        VkMemoryRequirements req{}; vkGetImageMemoryRequirements(device,image,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size; ai.memoryTypeIndex = host.memoryType(req.memoryTypeBits);
        check(vkAllocateMemory(device,&ai,nullptr,&memory),"vkAllocateMemory(test)");
        check(vkBindImageMemory(device,image,memory,0),"vkBindImageMemory(test)");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image; vi.viewType = layers == 2 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format; vi.subresourceRange = {aspect,0,1,0,layers};
        check(vkCreateImageView(device,&vi,nullptr,&view),"vkCreateImageView(test)");
    }
};
struct Target {
    VkDevice device;
    Image color, depth;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    explicit Target(VkDevice d) : device(d),color(d),depth(d) {}
    ~Target() {
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (pass) vkDestroyRenderPass(device, pass, nullptr);
    }
    void create(const Host& host, uint32_t layers) {
        color.create(host,layers,VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        depth.create(host,layers,VK_FORMAT_D16_UNORM,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
        VkAttachmentDescription att[2]{};
        for (auto& a : att) {
            a.samples = VK_SAMPLE_COUNT_1_BIT; a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        att[0].format = VK_FORMAT_R8G8B8A8_UNORM; att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        att[1].format = VK_FORMAT_D16_UNORM; att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference colorRef{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depthRef{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{}; sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1; sub.pColorAttachments = &colorRef; sub.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT; deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        uint32_t mask = 3;
        VkRenderPassMultiviewCreateInfo mv{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
        mv.subpassCount = 1; mv.pViewMasks = &mask; mv.correlationMaskCount = 1; mv.pCorrelationMasks = &mask;
        VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ci.pNext = layers == 2 ? &mv : nullptr; ci.attachmentCount = 2; ci.pAttachments = att;
        ci.subpassCount = 1; ci.pSubpasses = &sub; ci.dependencyCount = 2; ci.pDependencies = deps;
        check(vkCreateRenderPass(device,&ci,nullptr,&pass),"vkCreateRenderPass(test)");
        VkImageView views[] = {color.view,depth.view};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = pass; fi.attachmentCount = 2; fi.pAttachments = views;
        fi.width = W; fi.height = H; fi.layers = 1;
        check(vkCreateFramebuffer(device,&fi,nullptr,&framebuffer),"vkCreateFramebuffer(test)");
    }
};
void setFrame(float* f, float shift, bool shadows) {
    f[0]=1; f[5]=-1; f[10]=1; f[15]=1; f[12]=shift;
    f[18]=3; f[20]=f[21]=f[22]=1; f[26]=-1; f[34]=1;
    f[44]=100; f[45]=200; f[46]=0.88f;
    f[48]=1; f[53]=-1; f[58]=1; f[63]=1;
    f[64]=1.f/128; f[65]=0.001f; f[66]=shadows?0.72f:0; f[67]=0.75f;
    f[70]=-1; f[72]=1; f[77]=1; f[80]=-1; f[81]=1; f[82]=-1; f[83]=1;
    // Default sky: zenith, horizon, cloud, no sun override at full strength, half cover at normal speed.
    f[156]=75/255.f; f[157]=184/255.f; f[158]=248/255.f;
    f[160]=234/255.f; f[161]=248/255.f; f[162]=1;
    f[164]=253/255.f; f[165]=254/255.f; f[166]=1;
    f[171]=1; f[176]=0.5f; f[177]=1;
}
void setInstance(float* d,float x,float z=0.5f,float opacity=1.f) {
    d[0]=d[5]=d[10]=d[15]=1; d[12]=x; d[14]=z;
    d[16]=d[17]=d[18]=1; d[19]=opacity;
    d[24]=0.8f; d[26]=1; d[27]=1;
}
void runMode(Host& host,JNIEnv* env,const std::string& dir,bool stereo) {
    const uint32_t layers = stereo ? 2 : 1;
    Target target(host.device); target.create(host,layers);
    auto shader = [&](const char* name) { return bytes(env,dir+"/joyframe_vulkan_"+name+".spv"); };
    require(env->PushLocalFrame(64)==0,"JNI local frame allocation");
    jlong handle = JNI_METHOD(create)(env,nullptr,to(host.physical),to(host.device),to(target.pass),0,1,
        to(host.queue),host.family,2,128,stereo?JNI_TRUE:JNI_FALSE,
        shader(stereo?"multiview.vert":"flat.vert"),shader(stereo?"multiview.frag":"flat.frag"),
        shader("sky.vert"),shader(stereo?"sky_multiview.frag":"sky.frag"),
        shader("shadow.vert"),shader("shadow.frag"));
    javaCheck(env); require(handle!=0,"Renderer creation failed");
    std::unique_ptr<Renderer> renderer(from<Renderer*>(handle));
    auto& r = *renderer;
    std::vector<float> vertices = {
        -.14f,-.14f,0, 0,0,1, 0,0, .14f,-.14f,0, 0,0,1, 1,0,
        .14f,.14f,0, 0,0,1, 1,1, -.14f,.14f,0, 0,0,1, 0,1};
    const auto mesh=JNI_METHOD(upload)(env,nullptr,handle,floats(env,vertices),ints(env,{0,1,2,2,3,0}));
    javaCheck(env); require(mesh!=0,"Mesh upload failed");
    jclass byteArrayClass=env->FindClass("[B"); javaCheck(env);
    auto pixels=env->NewObjectArray(2,byteArrayClass,nullptr); javaCheck(env);
    for(int i=0;i<2;++i) {
        std::array<jbyte,16> rgba{};
        for(int j=0;j<4;++j) { rgba[j*4+i]=-1; rgba[j*4+3]=-1; }
        auto a=env->NewByteArray(16); javaCheck(env);
        env->SetByteArrayRegion(a,0,16,rgba.data()); javaCheck(env);
        env->SetObjectArrayElement(pixels,i,a); javaCheck(env);
    }
    auto ids=JNI_METHOD(uploadTextures)(env,nullptr,handle,ints(env,{2,2,2,2}),pixels);
    javaCheck(env); require(ids!=nullptr,"Texture batch failed");
    std::array<jlong,2> texture{}; env->GetLongArrayRegion(ids,0,2,texture.data()); javaCheck(env);
    require(texture[0]!=0 && texture[1]!=0 && texture[0]!=texture[1],"Invalid texture handles");
    require(r.textures.at(texture[0])->mipLevels==2,"Expected RGBA8 mip generation");
    const VkDeviceSize layerBytes=W*H*4;
    Buffer readback(host.device);
    r.allocateBuffer(readback,layerBytes*layers,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    check(vkMapMemory(host.device,readback.memory,0,layerBytes*layers,0,&readback.mapped),"vkMapMemory(readback)");
    std::vector<float> frame(FRAME_FLOATS*layers), instances(DRAW_FLOATS*7,0);
    // Two red instances in one batch, a green one, a nearer translucent red overlay,
    // and three depth-only caster records.
    setInstance(instances.data(),-.5f); setInstance(instances.data()+DRAW_FLOATS,.5f);
    setInstance(instances.data()+2*DRAW_FLOATS,0.f);
    setInstance(instances.data()+3*DRAW_FLOATS,0.f,.25f,.5f);
    for(int i=0;i<3;++i)std::copy_n(instances.data()+i*DRAW_FLOATS,DRAW_FLOATS,instances.data()+(4+i)*DRAW_FLOATS);
    auto shadowCommands=ints(env,{0,6,0,4,3,0,3});
    auto shadowTextures=longs(env,{0});
    auto colorCommands=ints(env,{0,6,0,0,2,0,3, 0,6,0,2,1,0,3, 0,6,0,3,1,1,2});
    auto colorTextures=longs(env,{texture[0],texture[1],texture[0]});
    auto instanceArray=floats(env,instances);
    // Repeat in the same retired slot to catch layout reuse and stale descriptor hazards.
    for(int iteration=0;iteration<3;++iteration) {
        bool shadow=iteration!=1, sky=iteration!=1;
        std::fill(frame.begin(),frame.end(),0.f);
        for(uint32_t eye=0;eye<layers;++eye)setFrame(frame.data()+eye*FRAME_FLOATS,stereo?(eye==0?-.125f:.125f):0.f,shadow);
        auto uniformArray=floats(env,frame);
        JNI_METHOD(updateFrame)(env,nullptr,handle,0,uniformArray); javaCheck(env);
        JNI_METHOD(updateInstances)(env,nullptr,handle,0,instanceArray); javaCheck(env);
        r.submitImmediate([&](VkCommandBuffer cb) {
            auto command=to(cb);
            if(shadow) {
                JNI_METHOD(beginShadow)(env,nullptr,handle,command,0); javaCheck(env);
                JNI_METHOD(drawBatches)(env,nullptr,handle,command,mesh,0,shadowCommands,shadowTextures,JNI_TRUE); javaCheck(env);
                JNI_METHOD(endShadow)(env,nullptr,command);
            }
            VkClearValue clear[2]{}; clear[0].color.float32[3]=1.f; clear[1].depthStencil={1,0};
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass=target.pass; begin.framebuffer=target.framebuffer;
            begin.renderArea={{0,0},{W,H}};begin.clearValueCount=2;begin.pClearValues=clear;
            vkCmdBeginRenderPass(cb,&begin,VK_SUBPASS_CONTENTS_INLINE);
            JNI_METHOD(viewport)(env,nullptr,command,0,0,W,H);
            if(sky){JNI_METHOD(drawSky)(env,nullptr,handle,command,0);javaCheck(env);}
            JNI_METHOD(drawBatches)(env,nullptr,handle,command,mesh,0,colorCommands,colorTextures,JNI_FALSE);javaCheck(env);
            vkCmdEndRenderPass(cb);
            VkBufferImageCopy regions[2]{};
            for(uint32_t eye=0;eye<layers;++eye){
                regions[eye].bufferOffset=eye*layerBytes;
                regions[eye].imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,eye,1};
                regions[eye].imageExtent={W,H,1};
            }
            vkCmdCopyImageToBuffer(cb,target.color.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,layers,regions);
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer=readback.buffer;barrier.size=VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&barrier,0,nullptr);
        });
        auto* image=static_cast<const uint8_t*>(readback.mapped);
        for(uint32_t eye=0;eye<layers;++eye) {
            int shift=stereo?(eye==0?-4:4):0;
            auto pixel=[&](int x,int y){return image+eye*layerBytes+(y*W+x)*4;};
            for(int x:{16+shift,48+shift}){
                auto p=pixel(x,32);require(p[0]>70 && p[0]>p[1]+50 && p[0]>p[2]+50,"Instanced red draw missing or wrong winding/eye");
            }
            auto center=pixel(32+shift,32);
            require(center[0]>25 && center[1]>25 && center[2]<20,"Texture/alpha/depth composite missing");
            auto background=pixel(2,2);
            if(sky)require(background[2]>80,"Sky missing"); else require(background[0]==0 && background[1]==0 && background[2]==0,"Clear color wrong");
        }
        env->DeleteLocalRef(uniformArray);
        require(validationErrors.load()==0,"Vulkan validation errors");
    }
    // Free the production resources explicitly after all submissions and recorded refs retire.
    JNI_METHOD(releaseMesh)(env,nullptr,handle,mesh);
    for(auto id:texture)JNI_METHOD(releaseTexture)(env,nullptr,handle,id);
    env->PopLocalFrame(nullptr);
    std::cout << (stereo?"Stereo multiview":"Mono") << " runtime readback passed\n";
}
}
int main(int argc,char** argv) {
    try {
        require(argc==2,"Usage: vulkan-smoke <compiled-shader-dir>");
        JavaVM* vm=nullptr;JNIEnv* env=nullptr;
        JavaVMInitArgs args{};args.version=JNI_VERSION_1_8;args.ignoreUnrecognized=JNI_FALSE;
        require(JNI_CreateJavaVM(&vm,reinterpret_cast<void**>(&env),&args)==JNI_OK,"JVM initialization failed");
        {
            Host host;host.init();
            runMode(host,env,argv[1],false);
            runMode(host,env,argv[1],true);
        }
        vm->DestroyJavaVM();
        require(validationErrors.load()==0,"Vulkan validation errors at teardown");
        std::cout<<"PASS: mono/stereo native runtime, JNI uploads, instancing, depth/alpha, sky, shadow and resource reuse\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
}
