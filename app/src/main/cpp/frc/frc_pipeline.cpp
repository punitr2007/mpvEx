#include "frc_pipeline.h"
#include "shaders/frc_flow_spv.h"
#include "shaders/frc_filter_spv.h"
#include "shaders/frc_warp_blend_spv.h"

#include <cmath>
#include <cstring>
#include <algorithm>

static PFN_vkGetAndroidHardwareBufferPropertiesANDROID pfnGetAndroidHardwareBufferPropertiesANDROID = nullptr;

static uint32_t findMemoryType(VkPhysicalDevice physDev, uint32_t typeFilter, VkMemoryPropertyFlags properties) {
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(physDev, &memProperties);
    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return 0;
}

FrcPipeline::FrcPipeline() = default;

FrcPipeline::~FrcPipeline() {
    destroy();
}

bool FrcPipeline::init(int width, int height, int multiplier) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) return true;

    width_ = width;
    height_ = height;
    gridW_ = (width + 3) / 4;
    gridH_ = (height + 3) / 4;
    multiplier_ = multiplier;

    FRC_LOGI("Initializing FrcPipeline: %dx%d (grid: %dx%d), mult: %d", width_, height_, gridW_, gridH_, multiplier_);

    if (!createInstance()) return false;
    if (!selectPhysicalDevice()) return false;
    if (!createDevice()) return false;
    if (!createCommandPool()) return false;
    if (!createSamplers()) return false;
    if (!createIntermediateImages()) return false;
    if (!createShadersAndPipelines()) return false;

    initialized_ = true;
    FRC_LOGI("FrcPipeline initialized successfully on Vulkan GPU");
    return true;
}

void FrcPipeline::destroy() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return;

    vkDeviceWaitIdle(device_);

    for (auto& f : frameQueue_) {
        freeFrameBuffer(f);
    }
    frameQueue_.clear();

    if (fence_ != VK_NULL_HANDLE) vkDestroyFence(device_, fence_, nullptr);
    if (cmdPool_ != VK_NULL_HANDLE) vkDestroyCommandPool(device_, cmdPool_, nullptr);

    if (pipelineFlow_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, pipelineFlow_, nullptr);
    if (pipelineFilter_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, pipelineFilter_, nullptr);
    if (pipelineWarp_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, pipelineWarp_, nullptr);

    if (layoutFlow_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, layoutFlow_, nullptr);
    if (layoutFilter_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, layoutFilter_, nullptr);
    if (layoutWarp_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, layoutWarp_, nullptr);

    if (descSetLayoutFlow_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, descSetLayoutFlow_, nullptr);
    if (descSetLayoutFilter_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, descSetLayoutFilter_, nullptr);
    if (descSetLayoutWarp_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, descSetLayoutWarp_, nullptr);

    if (descPool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(device_, descPool_, nullptr);

    if (flowView_ != VK_NULL_HANDLE) vkDestroyImageView(device_, flowView_, nullptr);
    if (flowImage_ != VK_NULL_HANDLE) vkDestroyImage(device_, flowImage_, nullptr);
    if (flowMemory_ != VK_NULL_HANDLE) vkFreeMemory(device_, flowMemory_, nullptr);

    if (filteredFlowView_ != VK_NULL_HANDLE) vkDestroyImageView(device_, filteredFlowView_, nullptr);
    if (filteredFlowImage_ != VK_NULL_HANDLE) vkDestroyImage(device_, filteredFlowImage_, nullptr);
    if (filteredFlowMemory_ != VK_NULL_HANDLE) vkFreeMemory(device_, filteredFlowMemory_, nullptr);

    if (outView_ != VK_NULL_HANDLE) vkDestroyImageView(device_, outView_, nullptr);
    if (outImage_ != VK_NULL_HANDLE) vkDestroyImage(device_, outImage_, nullptr);
    if (outMemory_ != VK_NULL_HANDLE) vkFreeMemory(device_, outMemory_, nullptr);

    if (linearSampler_ != VK_NULL_HANDLE) vkDestroySampler(device_, linearSampler_, nullptr);
    if (nearestSampler_ != VK_NULL_HANDLE) vkDestroySampler(device_, nearestSampler_, nullptr);

    if (flowModule_ != VK_NULL_HANDLE) vkDestroyShaderModule(device_, flowModule_, nullptr);
    if (filterModule_ != VK_NULL_HANDLE) vkDestroyShaderModule(device_, filterModule_, nullptr);
    if (warpModule_ != VK_NULL_HANDLE) vkDestroyShaderModule(device_, warpModule_, nullptr);

    destroySwapchain();

    if (device_ != VK_NULL_HANDLE) vkDestroyDevice(device_, nullptr);
    if (instance_ != VK_NULL_HANDLE) vkDestroyInstance(instance_, nullptr);

    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }

    initialized_ = false;
    FRC_LOGI("FrcPipeline resources released");
}

bool FrcPipeline::createInstance() {
    VkApplicationInfo appInfo = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "mpvEx FRC Engine",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName = "FrcVulkan",
        .engineVersion = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion = VK_API_VERSION_1_2,
    };

    const char* extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
        VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
    };

    VkInstanceCreateInfo createInfo = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &appInfo,
        .enabledExtensionCount = 3,
        .ppEnabledExtensionNames = extensions,
    };

    VkResult res = vkCreateInstance(&createInfo, nullptr, &instance_);
    if (res != VK_SUCCESS) {
        FRC_LOGE("vkCreateInstance failed: %d", res);
        return false;
    }
    return true;
}

bool FrcPipeline::selectPhysicalDevice() {
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr);
    if (deviceCount == 0) {
        FRC_LOGE("No Vulkan physical devices found");
        return false;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data());

    for (const auto& dev : devices) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(dev, &props);
        FRC_LOGI("Found Vulkan GPU: %s (Driver 0x%x, API %d.%d.%d)",
                 props.deviceName, props.driverVersion,
                 VK_VERSION_MAJOR(props.apiVersion),
                 VK_VERSION_MINOR(props.apiVersion),
                 VK_VERSION_PATCH(props.apiVersion));

        uint32_t qfCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qfCount, nullptr);
        std::vector<VkQueueFamilyProperties> qfProps(qfCount);
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qfCount, qfProps.data());

        for (uint32_t i = 0; i < qfCount; ++i) {
            if (qfProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                physicalDevice_ = dev;
                queueFamilyIndex_ = i;
                return true;
            }
        }
    }

    FRC_LOGE("Failed to find compute-capable Vulkan device");
    return false;
}

bool FrcPipeline::createDevice() {
    float queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = queueFamilyIndex_,
        .queueCount = 1,
        .pQueuePriorities = &queuePriority,
    };

    const char* deviceExtensions[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
    };

    VkPhysicalDeviceFeatures deviceFeatures = {};
    deviceFeatures.shaderFloat64 = VK_FALSE;

    VkDeviceCreateInfo createInfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queueCreateInfo,
        .enabledExtensionCount = 3,
        .ppEnabledExtensionNames = deviceExtensions,
        .pEnabledFeatures = &deviceFeatures,
    };

    VkResult res = vkCreateDevice(physicalDevice_, &createInfo, nullptr, &device_);
    if (res != VK_SUCCESS) {
        FRC_LOGE("vkCreateDevice failed: %d", res);
        return false;
    }

    vkGetDeviceQueue(device_, queueFamilyIndex_, 0, &computeQueue_);

    pfnGetAndroidHardwareBufferPropertiesANDROID =
        (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(
            device_, "vkGetAndroidHardwareBufferPropertiesANDROID");

    if (!pfnGetAndroidHardwareBufferPropertiesANDROID) {
        FRC_LOGE("vkGetAndroidHardwareBufferPropertiesANDROID not supported on device");
        return false;
    }

    return true;
}

bool FrcPipeline::createCommandPool() {
    VkCommandPoolCreateInfo poolInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = queueFamilyIndex_,
    };

    if (vkCreateCommandPool(device_, &poolInfo, nullptr, &cmdPool_) != VK_SUCCESS) {
        FRC_LOGE("Failed to create compute command pool");
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = cmdPool_,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };

    if (vkAllocateCommandBuffers(device_, &allocInfo, &cmdBuffer_) != VK_SUCCESS) {
        FRC_LOGE("Failed to allocate command buffer");
        return false;
    }

    VkFenceCreateInfo fenceInfo = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    if (vkCreateFence(device_, &fenceInfo, nullptr, &fence_) != VK_SUCCESS) {
        FRC_LOGE("Failed to create fence");
        return false;
    }

    return true;
}

bool FrcPipeline::createSamplers() {
    VkSamplerCreateInfo samplerInfo = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (vkCreateSampler(device_, &samplerInfo, nullptr, &linearSampler_) != VK_SUCCESS) return false;

    samplerInfo.magFilter = VK_FILTER_NEAREST;
    samplerInfo.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(device_, &samplerInfo, nullptr, &nearestSampler_) != VK_SUCCESS) return false;

    return true;
}

bool FrcPipeline::createIntermediateImages() {
    auto createImage = [this](int w, int h, VkFormat fmt, VkImageUsageFlags usage,
                              VkImage& img, VkDeviceMemory& mem, VkImageView& view) -> bool {
        VkImageCreateInfo imageInfo = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = fmt,
            .extent = { (uint32_t)w, (uint32_t)h, 1 },
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (vkCreateImage(device_, &imageInfo, nullptr, &img) != VK_SUCCESS) return false;

        VkMemoryRequirements memReqs;
        vkGetImageMemoryRequirements(device_, img, &memReqs);

        VkMemoryAllocateInfo allocInfo = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = memReqs.size,
            .memoryTypeIndex = findMemoryType(physicalDevice_, memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
        };
        if (vkAllocateMemory(device_, &allocInfo, nullptr, &mem) != VK_SUCCESS) return false;
        if (vkBindImageMemory(device_, img, mem, 0) != VK_SUCCESS) return false;

        VkImageViewCreateInfo viewInfo = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = img,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = fmt,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        return vkCreateImageView(device_, &viewInfo, nullptr, &view) == VK_SUCCESS;
    };

    VkImageUsageFlags flowUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!createImage(gridW_, gridH_, VK_FORMAT_R16G16_SFLOAT, flowUsage, flowImage_, flowMemory_, flowView_)) {
        FRC_LOGE("Failed creating flow intermediate image");
        return false;
    }
    if (!createImage(gridW_, gridH_, VK_FORMAT_R16G16_SFLOAT, flowUsage, filteredFlowImage_, filteredFlowMemory_, filteredFlowView_)) {
        FRC_LOGE("Failed creating filtered flow image");
        return false;
    }

    VkImageUsageFlags outUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!createImage(width_, height_, VK_FORMAT_R8G8B8A8_UNORM, outUsage, outImage_, outMemory_, outView_)) {
        FRC_LOGE("Failed creating out synthesized image");
        return false;
    }

    return true;
}

bool FrcPipeline::createShadersAndPipelines() {
    auto createModule = [this](const unsigned char* spv, unsigned int len, VkShaderModule& mod) -> bool {
        VkShaderModuleCreateInfo createInfo = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = len,
            .pCode = reinterpret_cast<const uint32_t*>(spv),
        };
        return vkCreateShaderModule(device_, &createInfo, nullptr, &mod) == VK_SUCCESS;
    };

    if (!createModule(frc_flow_spv, frc_flow_spv_len, flowModule_)) return false;
    if (!createModule(frc_filter_spv, frc_filter_spv_len, filterModule_)) return false;
    if (!createModule(frc_warp_blend_spv, frc_warp_blend_spv_len, warpModule_)) return false;

    // Descriptor pool
    VkDescriptorPoolSize poolSizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 },
    };
    VkDescriptorPoolCreateInfo poolInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 8,
        .poolSizeCount = 2,
        .pPoolSizes = poolSizes,
    };
    if (vkCreateDescriptorPool(device_, &poolInfo, nullptr, &descPool_) != VK_SUCCESS) return false;

    // Stage 1 Layout: 2 samplers (prev, curr), 1 storage image (flow)
    VkDescriptorSetLayoutBinding bindingsFlow[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo layoutInfoFlow = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3,
        .pBindings = bindingsFlow,
    };
    if (vkCreateDescriptorSetLayout(device_, &layoutInfoFlow, nullptr, &descSetLayoutFlow_) != VK_SUCCESS) return false;

    VkPushConstantRange pcRangeFlow = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 5 * sizeof(int32_t) };
    VkPipelineLayoutCreateInfo plInfoFlow = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descSetLayoutFlow_,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pcRangeFlow,
    };
    if (vkCreatePipelineLayout(device_, &plInfoFlow, nullptr, &layoutFlow_) != VK_SUCCESS) return false;

    // Stage 2 Layout: 1 sampler (rawFlow), 1 storage image (refinedFlow)
    VkDescriptorSetLayoutBinding bindingsFilter[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo layoutInfoFilter = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = bindingsFilter,
    };
    if (vkCreateDescriptorSetLayout(device_, &layoutInfoFilter, nullptr, &descSetLayoutFilter_) != VK_SUCCESS) return false;

    VkPushConstantRange pcRangeFilter = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 2 * sizeof(int32_t) };
    VkPipelineLayoutCreateInfo plInfoFilter = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descSetLayoutFilter_,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pcRangeFilter,
    };
    if (vkCreatePipelineLayout(device_, &plInfoFilter, nullptr, &layoutFilter_) != VK_SUCCESS) return false;

    // Stage 3 Layout: 3 samplers (prev, curr, refinedFlow), 1 storage image (out)
    VkDescriptorSetLayoutBinding bindingsWarp[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
        { 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    };
    VkDescriptorSetLayoutCreateInfo layoutInfoWarp = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 4,
        .pBindings = bindingsWarp,
    };
    if (vkCreateDescriptorSetLayout(device_, &layoutInfoWarp, nullptr, &descSetLayoutWarp_) != VK_SUCCESS) return false;

    VkPushConstantRange pcRangeWarp = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 5 * sizeof(float) };
    VkPipelineLayoutCreateInfo plInfoWarp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descSetLayoutWarp_,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pcRangeWarp,
    };
    if (vkCreatePipelineLayout(device_, &plInfoWarp, nullptr, &layoutWarp_) != VK_SUCCESS) return false;

    // Create Compute Pipelines
    auto createCompPipe = [this](VkShaderModule mod, VkPipelineLayout pl, VkPipeline& pipe) -> bool {
        VkComputePipelineCreateInfo compInfo = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = mod,
                .pName = "main",
            },
            .layout = pl,
        };
        return vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &compInfo, nullptr, &pipe) == VK_SUCCESS;
    };

    if (!createCompPipe(flowModule_, layoutFlow_, pipelineFlow_)) return false;
    if (!createCompPipe(filterModule_, layoutFilter_, pipelineFilter_)) return false;
    if (!createCompPipe(warpModule_, layoutWarp_, pipelineWarp_)) return false;

    // Allocate Descriptor Sets
    VkDescriptorSetAllocateInfo allocSets[] = {
        { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descPool_, 1, &descSetLayoutFlow_ },
        { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descPool_, 1, &descSetLayoutFilter_ },
        { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descPool_, 1, &descSetLayoutWarp_ },
    };
    if (vkAllocateDescriptorSets(device_, &allocSets[0], &descSetFlow_) != VK_SUCCESS) return false;
    if (vkAllocateDescriptorSets(device_, &allocSets[1], &descSetFilter_) != VK_SUCCESS) return false;
    if (vkAllocateDescriptorSets(device_, &allocSets[2], &descSetWarp_) != VK_SUCCESS) return false;

    return true;
}

bool FrcPipeline::importHardwareBuffer(AHardwareBuffer* ahb, FrcFrameBuffer& outBuf) {
    if (!pfnGetAndroidHardwareBufferPropertiesANDROID) return false;

    AHardwareBuffer_Desc ahbDesc;
    AHardwareBuffer_describe(ahb, &ahbDesc);

    VkAndroidHardwareBufferFormatPropertiesANDROID formatProps = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
        .pNext = nullptr,
    };

    VkAndroidHardwareBufferPropertiesANDROID ahbProps = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &formatProps,
    };
    if (pfnGetAndroidHardwareBufferPropertiesANDROID(device_, ahb, &ahbProps) != VK_SUCCESS) {
        FRC_LOGE("Failed getting AHardwareBuffer properties");
        return false;
    }

    bool isExternal = (formatProps.format == VK_FORMAT_UNDEFINED && formatProps.externalFormat != 0);

    VkExternalFormatANDROID extFormat = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
        .pNext = nullptr,
        .externalFormat = formatProps.externalFormat,
    };

    VkExternalMemoryImageCreateInfo extImageInfo = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = isExternal ? &extFormat : nullptr,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };

    VkImageCreateInfo imageInfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &extImageInfo,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = (formatProps.format != VK_FORMAT_UNDEFINED) ? formatProps.format : VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { ahbDesc.width, ahbDesc.height, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VkImage img = VK_NULL_HANDLE;
    if (vkCreateImage(device_, &imageInfo, nullptr, &img) != VK_SUCCESS) {
        FRC_LOGE("Failed creating imported VkImage from AHB");
        return false;
    }

    VkImportAndroidHardwareBufferInfoANDROID importInfo = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .buffer = ahb,
    };

    VkMemoryDedicatedAllocateInfo dedicatedAllocInfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .pNext = &importInfo,
        .image = img,
    };

    VkMemoryAllocateInfo memAlloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &dedicatedAllocInfo,
        .allocationSize = ahbProps.allocationSize,
        .memoryTypeIndex = findMemoryType(physicalDevice_, ahbProps.memoryTypeBits, 0),
    };

    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (vkAllocateMemory(device_, &memAlloc, nullptr, &mem) != VK_SUCCESS) {
        vkDestroyImage(device_, img, nullptr);
        FRC_LOGE("Failed importing AHB memory into Vulkan");
        return false;
    }

    if (vkBindImageMemory(device_, img, mem, 0) != VK_SUCCESS) {
        vkFreeMemory(device_, mem, nullptr);
        vkDestroyImage(device_, img, nullptr);
        return false;
    }

    VkImageViewCreateInfo viewInfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = isExternal ? &extFormat : nullptr,
        .image = img,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = imageInfo.format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(device_, &viewInfo, nullptr, &view) != VK_SUCCESS) {
        vkFreeMemory(device_, mem, nullptr);
        vkDestroyImage(device_, img, nullptr);
        return false;
    }

    AHardwareBuffer_acquire(ahb);
    outBuf.ahb = ahb;
    outBuf.image = img;
    outBuf.memory = mem;
    outBuf.view = view;
    return true;
}

void FrcPipeline::freeFrameBuffer(FrcFrameBuffer& buf) {
    if (buf.view != VK_NULL_HANDLE) { vkDestroyImageView(device_, buf.view, nullptr); buf.view = VK_NULL_HANDLE; }
    if (buf.image != VK_NULL_HANDLE) { vkDestroyImage(device_, buf.image, nullptr); buf.image = VK_NULL_HANDLE; }
    if (buf.memory != VK_NULL_HANDLE) { vkFreeMemory(device_, buf.memory, nullptr); buf.memory = VK_NULL_HANDLE; }
    if (buf.ahb) { AHardwareBuffer_release(buf.ahb); buf.ahb = nullptr; }
}

void FrcPipeline::destroySwapchain() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        if (semAcquire_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, semAcquire_, nullptr);
            semAcquire_ = VK_NULL_HANDLE;
        }
        if (semRender_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, semRender_, nullptr);
            semRender_ = VK_NULL_HANDLE;
        }
        if (fencePresent_ != VK_NULL_HANDLE) {
            vkDestroyFence(device_, fencePresent_, nullptr);
            fencePresent_ = VK_NULL_HANDLE;
        }
        if (swapchain_ != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(device_, swapchain_, nullptr);
            swapchain_ = VK_NULL_HANDLE;
        }
        swapchainImages_.clear();
    }
    if (instance_ != VK_NULL_HANDLE && surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
}

bool FrcPipeline::createSwapchain() {
    if (!window_ || instance_ == VK_NULL_HANDLE || device_ == VK_NULL_HANDLE) return false;

    destroySwapchain();

    VkAndroidSurfaceCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
        .pNext = nullptr,
        .flags = 0,
        .window = window_,
    };
    if (vkCreateAndroidSurfaceKHR(instance_, &sci, nullptr, &surface_) != VK_SUCCESS) {
        FRC_LOGE("Failed creating VkAndroidSurfaceKHR");
        return false;
    }

    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps) != VK_SUCCESS) {
        FRC_LOGE("Failed querying surface capabilities");
        return false;
    }

    uint32_t imageCount = 3;
    if (imageCount < caps.minImageCount) imageCount = caps.minImageCount;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;

    swapchainExtent_ = caps.currentExtent;
    if (swapchainExtent_.width == 0xFFFFFFFF || swapchainExtent_.width == 0) {
        swapchainExtent_.width = (uint32_t)width_;
        swapchainExtent_.height = (uint32_t)height_;
    }

    FRC_LOGI("Surface caps: currentExtent=%ux%u, minExtent=%ux%u, maxExtent=%ux%u, supportedUsage=0x%x, transform=0x%x",
             caps.currentExtent.width, caps.currentExtent.height,
             caps.minImageExtent.width, caps.minImageExtent.height,
             caps.maxImageExtent.width, caps.maxImageExtent.height,
             caps.supportedUsageFlags, caps.currentTransform);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, nullptr);
    swapchainFormat_ = VK_FORMAT_R8G8B8A8_UNORM;
    VkColorSpaceKHR swapColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    if (formatCount > 0) {
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, formats.data());
        bool foundUnorm = false;
        for (const auto& f : formats) {
            FRC_LOGI("Supported surface format: format=%d, colorSpace=%d", f.format, f.colorSpace);
            if (!foundUnorm && (f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM)) {
                swapchainFormat_ = f.format;
                swapColorSpace = f.colorSpace;
                foundUnorm = true;
            }
        }
        if (!foundUnorm) {
            swapchainFormat_ = formats[0].format;
            swapColorSpace = formats[0].colorSpace;
        }
    }

    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }

    VkSwapchainCreateInfoKHR swapInfo = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface_,
        .minImageCount = imageCount,
        .imageFormat = swapchainFormat_,
        .imageColorSpace = swapColorSpace,
        .imageExtent = swapchainExtent_,
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ?
                        VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform,
        .compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ?
                          VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
    };

    VkResult res = vkCreateSwapchainKHR(device_, &swapInfo, nullptr, &swapchain_);
    if (res != VK_SUCCESS) {
        FRC_LOGE("Failed creating VkSwapchainKHR: res=%d", res);
        return false;
    }

    uint32_t scCount = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &scCount, nullptr);
    swapchainImages_.resize(scCount);
    vkGetSwapchainImagesKHR(device_, swapchain_, &scCount, swapchainImages_.data());

    VkSemaphoreCreateInfo semInfo = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    vkCreateSemaphore(device_, &semInfo, nullptr, &semAcquire_);
    vkCreateSemaphore(device_, &semInfo, nullptr, &semRender_);

    VkFenceCreateInfo fenceInfo = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    vkCreateFence(device_, &fenceInfo, nullptr, &fencePresent_);

    VkCommandBufferAllocateInfo allocInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = cmdPool_,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    vkAllocateCommandBuffers(device_, &allocInfo, &cmdPresent_);

    FRC_LOGI("Vulkan Swapchain created: %ux%u (format=%d, images=%u)",
             swapchainExtent_.width, swapchainExtent_.height, swapchainFormat_, scCount);
    return true;
}

void FrcPipeline::setOutputWindow(ANativeWindow* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (window_ == window) return;

    destroySwapchain();

    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
    window_ = window;
    if (window_) {
        ANativeWindow_acquire(window_);
        ANativeWindow_setBuffersGeometry(window_, width_, height_, WINDOW_FORMAT_RGBA_8888);
        createSwapchain();
        FRC_LOGI("Output native window bound and swapchain configured: %dx%d", width_, height_);
    }
}

bool FrcPipeline::pushFrame(AHardwareBuffer* ahb, int64_t timestampNs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return false;

    FrcFrameBuffer newBuf;
    newBuf.timestampNs = timestampNs;
    if (!importHardwareBuffer(ahb, newBuf)) {
        return false;
    }

    stats_.postedFrames++;
    frameQueue_.push_back(newBuf);

    // Keep at most 2 frames in queue (prev and curr)
    if (frameQueue_.size() > 2) {
        freeFrameBuffer(frameQueue_.front());
        frameQueue_.erase(frameQueue_.begin());
    }

    // When we have both previous and current frames, dispatch frame interpolation!
    if (frameQueue_.size() == 2) {
        const auto& prev = frameQueue_[0];
        const auto& curr = frameQueue_[1];

        // Measure GPU compute latency
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);

        // Interpolate middle frame at t = 0.5 (for 2x frame doubling)
        dispatchInterpolation(prev, curr, 0.5f);

        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1000000.0;
        stats_.lastGpuComputeMs = ms;
        accumGpuMs_ += ms;
        computeCount_++;
        stats_.avgGpuComputeMs = accumGpuMs_ / computeCount_;

        // Present synthesized interpolated frame to output window
        FrcFrameBuffer synBuf;
        synBuf.image = outImage_;
        synBuf.view = outView_;
        presentFrame(synBuf);
        stats_.generatedFrames++;

        // Present original frame
        presentFrame(curr);
    } else {
        // First frame: direct presentation
        presentFrame(newBuf);
    }

    return true;
}

void FrcPipeline::dispatchInterpolation(const FrcFrameBuffer& prev, const FrcFrameBuffer& curr, float t) {
    vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(device_, 1, &fence_);

    VkCommandBufferBeginInfo beginInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmdBuffer_, &beginInfo);

    // ── Update Descriptor Sets ───────────────────────────────────────────────
    // 1. Flow Stage
    VkDescriptorImageInfo flowImgPrev = { linearSampler_, prev.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo flowImgCurr = { linearSampler_, curr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo flowImgOut  = { VK_NULL_HANDLE, flowView_,  VK_IMAGE_LAYOUT_GENERAL };

    VkWriteDescriptorSet writesFlow[] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetFlow_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &flowImgPrev },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetFlow_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &flowImgCurr },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetFlow_, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          &flowImgOut },
    };
    vkUpdateDescriptorSets(device_, 3, writesFlow, 0, nullptr);

    // 2. Filter Stage
    VkDescriptorImageInfo filtImgIn  = { nearestSampler_, flowView_,         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo filtImgOut = { VK_NULL_HANDLE,  filteredFlowView_, VK_IMAGE_LAYOUT_GENERAL };

    VkWriteDescriptorSet writesFilter[] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetFilter_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &filtImgIn },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetFilter_, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          &filtImgOut },
    };
    vkUpdateDescriptorSets(device_, 2, writesFilter, 0, nullptr);

    // 3. Warp Stage
    VkDescriptorImageInfo warpImgPrev = { linearSampler_, prev.view,          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo warpImgCurr = { linearSampler_, curr.view,          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo warpImgFlow = { linearSampler_, filteredFlowView_,  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo warpImgOut  = { VK_NULL_HANDLE, outView_,           VK_IMAGE_LAYOUT_GENERAL };

    VkWriteDescriptorSet writesWarp[] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetWarp_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &warpImgPrev },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetWarp_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &warpImgCurr },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetWarp_, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &warpImgFlow },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descSetWarp_, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          &warpImgOut },
    };
    vkUpdateDescriptorSets(device_, 4, writesWarp, 0, nullptr);

    // ── Pipeline Barrier for Initial Image Layouts ───────────────────────────
    auto imageBarrier = [this](VkImage img, VkImageLayout oldL, VkImageLayout newL,
                               VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
        VkImageMemoryBarrier b = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = srcAccess,
            .dstAccessMask = dstAccess,
            .oldLayout = oldL,
            .newLayout = newL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = img,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        vkCmdPipelineBarrier(cmdBuffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    imageBarrier(prev.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT);
    imageBarrier(curr.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT);
    imageBarrier(flowImage_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);

    // ── Stage 1: Coarse Motion Search Dispatch ───────────────────────────────
    vkCmdBindPipeline(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineFlow_);
    vkCmdBindDescriptorSets(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, layoutFlow_, 0, 1, &descSetFlow_, 0, nullptr);

    int32_t pcFlow[5] = { width_, height_, gridW_, gridH_, 4 };
    vkCmdPushConstants(cmdBuffer_, layoutFlow_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pcFlow), pcFlow);
    vkCmdDispatch(cmdBuffer_, (gridW_ + 15) / 16, (gridH_ + 15) / 16, 1);

    // Barrier between Flow Search and Filter Refinement
    imageBarrier(flowImage_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    imageBarrier(filteredFlowImage_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);

    // ── Stage 2: Filter Refinement Dispatch ──────────────────────────────────
    vkCmdBindPipeline(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineFilter_);
    vkCmdBindDescriptorSets(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, layoutFilter_, 0, 1, &descSetFilter_, 0, nullptr);

    int32_t pcFilter[2] = { gridW_, gridH_ };
    vkCmdPushConstants(cmdBuffer_, layoutFilter_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pcFilter), pcFilter);
    vkCmdDispatch(cmdBuffer_, (gridW_ + 15) / 16, (gridH_ + 15) / 16, 1);

    // Barrier between Filter and Warp Synthesis
    imageBarrier(filteredFlowImage_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    imageBarrier(outImage_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT);

    // ── Stage 3: Warp & Blend Synthesis Dispatch ─────────────────────────────
    vkCmdBindPipeline(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineWarp_);
    vkCmdBindDescriptorSets(cmdBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, layoutWarp_, 0, 1, &descSetWarp_, 0, nullptr);

    struct {
        int32_t w, h;
        float   t;
        float   sceneCutThreshold;
        float   occlusionSensitivity;
    } pcWarp = { width_, height_, t, 48.0f, 3.5f };

    vkCmdPushConstants(cmdBuffer_, layoutWarp_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pcWarp), &pcWarp);
    vkCmdDispatch(cmdBuffer_, (width_ + 15) / 16, (height_ + 15) / 16, 1);

    // Prepare outImage for transfer/read
    imageBarrier(outImage_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);

    vkEndCommandBuffer(cmdBuffer_);

    VkSubmitInfo submitInfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmdBuffer_,
    };
    vkQueueSubmit(computeQueue_, 1, &submitInfo, fence_);
    vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX);
}

void FrcPipeline::presentFrame(const FrcFrameBuffer& frame) {
    if (!window_ || swapchain_ == VK_NULL_HANDLE || frame.image == VK_NULL_HANDLE) return;

    vkWaitForFences(device_, 1, &fencePresent_, VK_TRUE, UINT64_MAX);
    vkResetFences(device_, 1, &fencePresent_);

    uint32_t imgIndex = 0;
    VkResult res = vkAcquireNextImageKHR(device_, swapchain_, 1000000000ULL, semAcquire_, VK_NULL_HANDLE, &imgIndex);
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            createSwapchain();
        }
        return;
    }

    vkResetCommandBuffer(cmdPresent_, 0);
    VkCommandBufferBeginInfo beginInfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmdPresent_, &beginInfo);

    // Transition frame.image to TRANSFER_SRC_OPTIMAL
    VkImageMemoryBarrier srcBarrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame.image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };

    // Transition swapchain image to TRANSFER_DST_OPTIMAL
    VkImageMemoryBarrier dstBarrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swapchainImages_[imgIndex],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };

    VkImageMemoryBarrier barriersPre[2] = { srcBarrier, dstBarrier };
    vkCmdPipelineBarrier(cmdPresent_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriersPre);

    // Blit from frame.image to swapchain image
    VkImageBlit blitRegion = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffsets = { { 0, 0, 0 }, { width_, height_, 1 } },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffsets = { { 0, 0, 0 }, { (int32_t)swapchainExtent_.width, (int32_t)swapchainExtent_.height, 1 } },
    };
    vkCmdBlitImage(cmdPresent_, frame.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   swapchainImages_[imgIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blitRegion, VK_FILTER_LINEAR);

    // Transition swapchain image to PRESENT_SRC_KHR
    VkImageMemoryBarrier presentBarrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = 0,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swapchainImages_[imgIndex],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };

    // Transition frame.image back to GENERAL
    VkImageMemoryBarrier restoreSrcBarrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame.image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };

    VkImageMemoryBarrier barriersPost[2] = { presentBarrier, restoreSrcBarrier };
    vkCmdPipelineBarrier(cmdPresent_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, barriersPost);

    vkEndCommandBuffer(cmdPresent_);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submitInfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &semAcquire_,
        .pWaitDstStageMask = &waitStage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmdPresent_,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &semRender_,
    };
    vkQueueSubmit(computeQueue_, 1, &submitInfo, fencePresent_);

    VkPresentInfoKHR presentInfo = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &semRender_,
        .swapchainCount = 1,
        .pSwapchains = &swapchain_,
        .pImageIndices = &imgIndex,
    };
    vkQueuePresentKHR(computeQueue_, &presentInfo);
}

FrcStats FrcPipeline::getStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

void FrcPipeline::resetStats() {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_ = FrcStats();
    accumGpuMs_ = 0.0;
    computeCount_ = 0;
}
