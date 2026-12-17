#pragma once

#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/log.h>
#include <vector>
#include <mutex>
#include <chrono>

#define FRC_TAG "FrcVulkan"
#define FRC_LOGI(...) __android_log_print(ANDROID_LOG_INFO,  FRC_TAG, __VA_ARGS__)
#define FRC_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, FRC_TAG, __VA_ARGS__)
#define FRC_LOGW(...) __android_log_print(ANDROID_LOG_WARN,  FRC_TAG, __VA_ARGS__)

struct FrcStats {
    uint64_t postedFrames{0};
    uint64_t generatedFrames{0};
    double   lastGpuComputeMs{0.0};
    double   avgGpuComputeMs{0.0};
};

struct FrcFrameBuffer {
    AHardwareBuffer* ahb{nullptr};
    VkImage          image{VK_NULL_HANDLE};
    VkDeviceMemory   memory{VK_NULL_HANDLE};
    VkImageView      view{VK_NULL_HANDLE};
    int64_t          timestampNs{0};
};

class FrcPipeline {
public:
    FrcPipeline();
    ~FrcPipeline();

    bool init(int width, int height, int multiplier = 2);
    void destroy();

    void setOutputWindow(ANativeWindow* window);
    bool pushFrame(AHardwareBuffer* ahb, int64_t timestampNs);

    FrcStats getStats() const;
    void resetStats();

private:
    bool createInstance();
    bool selectPhysicalDevice();
    bool createDevice();
    bool createCommandPool();
    bool createIntermediateImages();
    bool createSamplers();
    bool createShadersAndPipelines();

    bool importHardwareBuffer(AHardwareBuffer* ahb, FrcFrameBuffer& outBuf);
    void freeFrameBuffer(FrcFrameBuffer& buf);

    bool createSwapchain();
    void destroySwapchain();

    void dispatchInterpolation(const FrcFrameBuffer& prev, const FrcFrameBuffer& curr, float t);
    void presentFrame(const FrcFrameBuffer& frame);

    mutable std::mutex mutex_;
    int width_{0};
    int height_{0};
    int gridW_{0};
    int gridH_{0};
    int multiplier_{2};

    ANativeWindow* window_{nullptr};

    VkInstance       instance_{VK_NULL_HANDLE};
    VkPhysicalDevice physicalDevice_{VK_NULL_HANDLE};
    VkDevice         device_{VK_NULL_HANDLE};
    VkQueue          computeQueue_{VK_NULL_HANDLE};
    uint32_t         queueFamilyIndex_{0};

    // Swapchain presentation
    VkSurfaceKHR         surface_{VK_NULL_HANDLE};
    VkSwapchainKHR       swapchain_{VK_NULL_HANDLE};
    VkExtent2D           swapchainExtent_{0, 0};
    VkFormat             swapchainFormat_{VK_FORMAT_R8G8B8A8_UNORM};
    std::vector<VkImage> swapchainImages_;
    VkSemaphore          semAcquire_{VK_NULL_HANDLE};
    VkSemaphore          semRender_{VK_NULL_HANDLE};
    VkCommandBuffer      cmdPresent_{VK_NULL_HANDLE};
    VkFence              fencePresent_{VK_NULL_HANDLE};

    VkCommandPool    cmdPool_{VK_NULL_HANDLE};
    VkCommandBuffer  cmdBuffer_{VK_NULL_HANDLE};
    VkFence          fence_{VK_NULL_HANDLE};

    VkSampler        linearSampler_{VK_NULL_HANDLE};
    VkSampler        nearestSampler_{VK_NULL_HANDLE};

    // Intermediate flow textures
    VkImage          flowImage_{VK_NULL_HANDLE};
    VkDeviceMemory   flowMemory_{VK_NULL_HANDLE};
    VkImageView      flowView_{VK_NULL_HANDLE};

    VkImage          filteredFlowImage_{VK_NULL_HANDLE};
    VkDeviceMemory   filteredFlowMemory_{VK_NULL_HANDLE};
    VkImageView      filteredFlowView_{VK_NULL_HANDLE};

    // Output synthesis target
    VkImage          outImage_{VK_NULL_HANDLE};
    VkDeviceMemory   outMemory_{VK_NULL_HANDLE};
    VkImageView      outView_{VK_NULL_HANDLE};

    // Shaders & pipelines
    VkShaderModule   flowModule_{VK_NULL_HANDLE};
    VkShaderModule   filterModule_{VK_NULL_HANDLE};
    VkShaderModule   warpModule_{VK_NULL_HANDLE};

    VkDescriptorSetLayout descSetLayoutFlow_{VK_NULL_HANDLE};
    VkDescriptorSetLayout descSetLayoutFilter_{VK_NULL_HANDLE};
    VkDescriptorSetLayout descSetLayoutWarp_{VK_NULL_HANDLE};

    VkPipelineLayout layoutFlow_{VK_NULL_HANDLE};
    VkPipelineLayout layoutFilter_{VK_NULL_HANDLE};
    VkPipelineLayout layoutWarp_{VK_NULL_HANDLE};

    VkPipeline       pipelineFlow_{VK_NULL_HANDLE};
    VkPipeline       pipelineFilter_{VK_NULL_HANDLE};
    VkPipeline       pipelineWarp_{VK_NULL_HANDLE};

    VkDescriptorPool descPool_{VK_NULL_HANDLE};
    VkDescriptorSet  descSetFlow_{VK_NULL_HANDLE};
    VkDescriptorSet  descSetFilter_{VK_NULL_HANDLE};
    VkDescriptorSet  descSetWarp_{VK_NULL_HANDLE};

    // Ring buffer of recent input frames
    std::vector<FrcFrameBuffer> frameQueue_;

    // Performance statistics
    FrcStats stats_;
    double   accumGpuMs_{0.0};
    uint64_t computeCount_{0};
    bool     initialized_{false};
};

