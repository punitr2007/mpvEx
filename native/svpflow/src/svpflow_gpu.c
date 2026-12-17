/*
 * svpflow GPU engine (Vulkan compute). Original work, LGPL-2.1-or-later.
 *
 * Task 5 scope: device, frame slots in host-visible buffers, upload/download with
 * stride handling, and a compute copy. Vulkan is loaded with dlopen so that a missing
 * or broken driver makes svp_gpu_create() return NULL.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "svpflow_gpu.h"
#include "svpflow_spv_copy.h"

#define VK_FUNCS(X) \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceMemoryProperties) X(CreateDevice) X(GetDeviceProcAddr)
#define VK_DEV_FUNCS(X) \
    X(DestroyDevice) X(GetDeviceQueue) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) \
    X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
    X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
    X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateCommandPool) X(DestroyCommandPool) \
    X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(ResetCommandBuffer) \
    X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
    X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit)

typedef struct {
    VkBuffer       buf;
    VkDeviceMemory mem;
    uint8_t       *map;
    int            coherent;
} Slot;

struct SvpGpu {
    void *lib;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkCreateInstance CreateInstance;     /* global command: fetched with a NULL instance */
#define X(n) PFN_vk##n n;
    VK_FUNCS(X)
    VK_DEV_FUNCS(X)
#undef X
    VkInstance       instance;
    VkPhysicalDevice phys;
    VkDevice         dev;
    VkQueue          queue;
    uint32_t         qfam;
    VkPhysicalDeviceMemoryProperties memprops;

    int       width, height, nplanes, bps;
    SvpPixFmt fmt;
    int       plane_wbytes[3], plane_rows[3];
    size_t    plane_pitch[3], plane_off[3], frame_bytes;

    Slot slots[SVP_GPU_SLOTS];

    VkShaderModule        shader;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            pipe;
    VkDescriptorPool      dpool;
    VkDescriptorSet       dset;
    VkCommandPool         cpool;
    VkCommandBuffer       cmd;
    VkFence               fence;

    int lost;
};

static char last_error[160];
const char *svp_gpu_last_error(void) { return last_error; }
#define ERR(...) snprintf(last_error, sizeof(last_error), __VA_ARGS__)

static size_t align_up(size_t v, size_t a) { return (v + a - 1) / a * a; }

int svp_gpu_plane_count(SvpPixFmt fmt)
{
    return (fmt == SVP_PIX_NV12 || fmt == SVP_PIX_P010) ? 2 : 3;
}

int svp_gpu_plane_width_bytes(const SvpGpu *g, int plane) { return g->plane_wbytes[plane]; }
int svp_gpu_plane_height(const SvpGpu *g, int plane)      { return g->plane_rows[plane]; }
int svp_gpu_lost(const SvpGpu *g)                         { return g->lost; }

static void geometry(SvpGpu *g)
{
    int cw = (g->width + 1) / 2, ch = (g->height + 1) / 2;
    int semi = g->fmt == SVP_PIX_NV12 || g->fmt == SVP_PIX_P010;
    g->bps = (g->fmt == SVP_PIX_P010 || g->fmt == SVP_PIX_YUV420P10) ? 2 : 1;
    g->nplanes = svp_gpu_plane_count(g->fmt);
    g->plane_wbytes[0] = g->width * g->bps;       g->plane_rows[0] = g->height;
    g->plane_wbytes[1] = (semi ? 2 * cw : cw) * g->bps; g->plane_rows[1] = ch;
    g->plane_wbytes[2] = semi ? 0 : cw * g->bps;  g->plane_rows[2] = semi ? 0 : ch;
    size_t off = 0;
    for (int p = 0; p < g->nplanes; p++) {
        g->plane_pitch[p] = align_up(g->plane_wbytes[p], 16);
        g->plane_off[p]   = off;
        off += align_up(g->plane_pitch[p] * g->plane_rows[p], 256);
    }
    g->frame_bytes = off;
}

static int load_instance_funcs(SvpGpu *g)
{
#define X(n) g->n = (PFN_vk##n)g->gipa(g->instance, "vk" #n); if (!g->n) return -1;
    VK_FUNCS(X)
#undef X
    return 0;
}

static int load_device_funcs(SvpGpu *g)
{
#define X(n) g->n = (PFN_vk##n)g->GetDeviceProcAddr(g->dev, "vk" #n); if (!g->n) return -1;
    VK_DEV_FUNCS(X)
#undef X
    return 0;
}

/* Memory type for a host-mapped frame slot. SVPFLOW_XFER=coherent|cached|auto selects the preference. */
static int pick_memory_type(const SvpGpu *g, uint32_t type_bits, int *coherent)
{
    const char *pref = getenv("SVPFLOW_XFER");
    static const VkMemoryPropertyFlags want_auto[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
    };
    static const VkMemoryPropertyFlags want_coherent[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
    };
    static const VkMemoryPropertyFlags want_cached[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
    };
    const VkMemoryPropertyFlags *want = want_auto;
    int n = 4;
    if (pref && !strcmp(pref, "coherent")) { want = want_coherent; n = 2; }
    if (pref && !strcmp(pref, "cached"))   { want = want_cached;   n = 2; }
    for (int w = 0; w < n; w++)
        for (uint32_t i = 0; i < g->memprops.memoryTypeCount; i++)
            if ((type_bits & (1u << i)) && (g->memprops.memoryTypes[i].propertyFlags & want[w]) == want[w]) {
                *coherent = !!(want[w] & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
                return (int)i;
            }
    return -1;
}

static int make_slot(SvpGpu *g, Slot *s)
{
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = g->frame_bytes,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VkMemoryRequirements mr;
    int type;
    if (g->CreateBuffer(g->dev, &bi, NULL, &s->buf) != VK_SUCCESS)
        return -1;
    g->GetBufferMemoryRequirements(g->dev, s->buf, &mr);
    type = pick_memory_type(g, mr.memoryTypeBits, &s->coherent);
    if (type < 0)
        return -1;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = (uint32_t)type };
    if (g->AllocateMemory(g->dev, &ai, NULL, &s->mem) != VK_SUCCESS)
        return -1;
    if (g->BindBufferMemory(g->dev, s->buf, s->mem, 0) != VK_SUCCESS)
        return -1;
    if (g->MapMemory(g->dev, s->mem, 0, VK_WHOLE_SIZE, 0, (void **)&s->map) != VK_SUCCESS)
        return -1;
    memset(s->map, 0, g->frame_bytes);
    return 0;
}

void svp_gpu_destroy(SvpGpu *g)
{
    if (!g)
        return;
    if (g->dev) {
        if (g->fence)  g->DestroyFence(g->dev, g->fence, NULL);
        if (g->cpool)  g->DestroyCommandPool(g->dev, g->cpool, NULL);
        if (g->dpool)  g->DestroyDescriptorPool(g->dev, g->dpool, NULL);
        if (g->pipe)   g->DestroyPipeline(g->dev, g->pipe, NULL);
        if (g->pl)     g->DestroyPipelineLayout(g->dev, g->pl, NULL);
        if (g->dsl)    g->DestroyDescriptorSetLayout(g->dev, g->dsl, NULL);
        if (g->shader) g->DestroyShaderModule(g->dev, g->shader, NULL);
        for (int i = 0; i < SVP_GPU_SLOTS; i++) {
            if (g->slots[i].map) g->UnmapMemory(g->dev, g->slots[i].mem);
            if (g->slots[i].buf) g->DestroyBuffer(g->dev, g->slots[i].buf, NULL);
            if (g->slots[i].mem) g->FreeMemory(g->dev, g->slots[i].mem, NULL);
        }
        g->DestroyDevice(g->dev, NULL);
    }
    if (g->instance && g->DestroyInstance)
        g->DestroyInstance(g->instance, NULL);
    /* The Vulkan loader is deliberately never dlclose()d: unloading a GPU driver while the process
     * lives is unsafe, and the loader keeps global state that a later svp_gpu_create() reuses. */
    free(g);
}

static int build_pipeline(SvpGpu *g)
{
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(svp_spv_copy), .pCode = svp_spv_copy };
    if (g->CreateShaderModule(g->dev, &smi, NULL, &g->shader) != VK_SUCCESS) return -1;

    VkDescriptorSetLayoutBinding b[2] = {
        { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
    };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
    if (g->CreateDescriptorSetLayout(g->dev, &dli, NULL, &g->dsl) != VK_SUCCESS) return -1;

    VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = 4 };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &g->dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    if (g->CreatePipelineLayout(g->dev, &pli, NULL, &g->pl) != VK_SUCCESS) return -1;

    VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = g->pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = g->shader, .pName = "main" } };
    if (g->CreateComputePipelines(g->dev, VK_NULL_HANDLE, 1, &ci, NULL, &g->pipe) != VK_SUCCESS) return -1;

    VkDescriptorPoolSize ps = { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 2 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
    if (g->CreateDescriptorPool(g->dev, &dpi, NULL, &g->dpool) != VK_SUCCESS) return -1;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g->dpool,
        .descriptorSetCount = 1, .pSetLayouts = &g->dsl };
    if (g->AllocateDescriptorSets(g->dev, &dai, &g->dset) != VK_SUCCESS) return -1;

    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g->qfam };
    if (g->CreateCommandPool(g->dev, &cpi, NULL, &g->cpool) != VK_SUCCESS) return -1;
    VkCommandBufferAllocateInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g->cpool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (g->AllocateCommandBuffers(g->dev, &cbi, &g->cmd) != VK_SUCCESS) return -1;
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    return g->CreateFence(g->dev, &fi, NULL, &g->fence) == VK_SUCCESS ? 0 : -1;
}

SvpGpu *svp_gpu_create(int device_index, int width, int height, SvpPixFmt fmt)
{
    SvpGpu *g;
    if (width < 16 || height < 16 || width > 16384 || height > 16384 || device_index < 0 ||
        fmt < SVP_PIX_NV12 || fmt > SVP_PIX_YUV420P10)
        return NULL;
    g = calloc(1, sizeof(*g));
    if (!g)
        return NULL;
    g->width = width; g->height = height; g->fmt = fmt;
    geometry(g);

    last_error[0] = 0;
    g->lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g->lib) g->lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!g->lib) { ERR("cannot load libvulkan: %s", dlerror()); goto fail; }
    g->gipa = (PFN_vkGetInstanceProcAddr)dlsym(g->lib, "vkGetInstanceProcAddr");
    if (!g->gipa) { ERR("vkGetInstanceProcAddr missing"); goto fail; }
    g->CreateInstance = (PFN_vkCreateInstance)g->gipa(NULL, "vkCreateInstance");
    if (!g->CreateInstance) { ERR("vkCreateInstance missing"); goto fail; }

    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "svpflow",
                              .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkResult ir = g->CreateInstance(&ici, NULL, &g->instance);
    if (ir != VK_SUCCESS) {
        app.apiVersion = VK_API_VERSION_1_0;
        g->instance = VK_NULL_HANDLE;
        ir = g->CreateInstance(&ici, NULL, &g->instance);
        if (ir != VK_SUCCESS) { g->instance = VK_NULL_HANDLE; ERR("vkCreateInstance failed (%d)", (int)ir); goto fail; }
    }
    if (load_instance_funcs(g) < 0) { ERR("instance function missing"); goto fail; }

    uint32_t nphys = 0;
    if (g->EnumeratePhysicalDevices(g->instance, &nphys, NULL) != VK_SUCCESS || (uint32_t)device_index >= nphys) { ERR("no physical device %d (found %u)", device_index, nphys); goto fail; }
    VkPhysicalDevice *devs = calloc(nphys, sizeof(*devs));
    if (!devs) goto fail;
    uint32_t cnt = nphys;
    VkResult r = g->EnumeratePhysicalDevices(g->instance, &cnt, devs);
    g->phys = (r == VK_SUCCESS || r == VK_INCOMPLETE) ? devs[device_index] : VK_NULL_HANDLE;
    free(devs);
    if (!g->phys) goto fail;

    uint32_t nq = 0;
    g->GetPhysicalDeviceQueueFamilyProperties(g->phys, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq ? nq : 1, sizeof(*qp));
    if (!qp) goto fail;
    g->GetPhysicalDeviceQueueFamilyProperties(g->phys, &nq, qp);
    int best = -1;
    for (uint32_t i = 0; i < nq; i++)
        if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            if (best < 0 || !(qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) best = (int)i;
            if (!(qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) break;
        }
    free(qp);
    if (best < 0) { ERR("no compute queue family"); goto fail; }
    g->qfam = (uint32_t)best;
    g->GetPhysicalDeviceMemoryProperties(g->phys, &g->memprops);

    float prio = 0.5f;   /* below the renderer's queue: the filter must not starve mpv */
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g->qfam,
                                    .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VkResult dr = g->CreateDevice(g->phys, &dci, NULL, &g->dev);
    if (dr != VK_SUCCESS) { g->dev = VK_NULL_HANDLE; ERR("vkCreateDevice failed (%d)", (int)dr); goto fail; }
    if (load_device_funcs(g) < 0) { ERR("device function missing"); goto fail; }
    g->GetDeviceQueue(g->dev, g->qfam, 0, &g->queue);

    for (int i = 0; i < SVP_GPU_SLOTS; i++)
        if (make_slot(g, &g->slots[i]) < 0) { ERR("cannot allocate frame slot %d (%zu bytes)", i, g->frame_bytes); goto fail; }
    if (build_pipeline(g) < 0) { ERR("cannot build the compute pipeline"); goto fail; }
    return g;

fail:
    svp_gpu_destroy(g);
    return NULL;
}

static void sync_range(SvpGpu *g, Slot *s, int invalidate)
{
    if (s->coherent)
        return;
    VkMappedMemoryRange r = { .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = s->mem, .offset = 0, .size = VK_WHOLE_SIZE };
    if (invalidate) g->InvalidateMappedMemoryRanges(g->dev, 1, &r);
    else            g->FlushMappedMemoryRanges(g->dev, 1, &r);
}

static int check_slot(const SvpGpu *g, int slot)
{
    return g && !g->lost && slot >= 0 && slot < SVP_GPU_SLOTS ? 0 : -1;
}

int svp_gpu_upload(SvpGpu *g, int slot, const uint8_t *const planes[3], const int strides[3])
{
    if (check_slot(g, slot) < 0)
        return -1;
    Slot *s = &g->slots[slot];
    for (int p = 0; p < g->nplanes; p++)
        for (int r = 0; r < g->plane_rows[p]; r++)
            memcpy(s->map + g->plane_off[p] + (size_t)r * g->plane_pitch[p],
                   planes[p] + (size_t)r * strides[p], g->plane_wbytes[p]);
    sync_range(g, s, 0);
    return 0;
}

int svp_gpu_download(SvpGpu *g, int slot, uint8_t *const planes[3], const int strides[3])
{
    if (check_slot(g, slot) < 0)
        return -1;
    Slot *s = &g->slots[slot];
    sync_range(g, s, 1);
    for (int p = 0; p < g->nplanes; p++)
        for (int r = 0; r < g->plane_rows[p]; r++)
            memcpy(planes[p] + (size_t)r * strides[p],
                   s->map + g->plane_off[p] + (size_t)r * g->plane_pitch[p], g->plane_wbytes[p]);
    return 0;
}

static int fail_result(SvpGpu *g, VkResult r)
{
    if (r == VK_ERROR_DEVICE_LOST)
        g->lost = 1;
    return -1;
}

int svp_gpu_passthrough(SvpGpu *g, int in_slot, int out_slot)
{
    if (check_slot(g, in_slot) < 0 || check_slot(g, out_slot) < 0)
        return -1;
    VkDescriptorBufferInfo bi[2] = {
        { .buffer = g->slots[in_slot].buf,  .offset = 0, .range = g->frame_bytes },
        { .buffer = g->slots[out_slot].buf, .offset = 0, .range = g->frame_bytes },
    };
    VkWriteDescriptorSet w[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->dset, .dstBinding = 0, .descriptorCount = 1,
          .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[0] },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g->dset, .dstBinding = 1, .descriptorCount = 1,
          .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[1] },
    };
    g->UpdateDescriptorSets(g->dev, 2, w, 0, NULL);

    uint32_t words = (uint32_t)(g->frame_bytes / 4);
    VkResult r;
    VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if ((r = g->ResetCommandBuffer(g->cmd, 0)) != VK_SUCCESS) return fail_result(g, r);
    if ((r = g->BeginCommandBuffer(g->cmd, &bgi)) != VK_SUCCESS) return fail_result(g, r);
    g->CmdBindPipeline(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pipe);
    g->CmdBindDescriptorSets(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pl, 0, 1, &g->dset, 0, NULL);
    g->CmdPushConstants(g->cmd, g->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &words);
    g->CmdDispatch(g->cmd, (words + 255) / 256, 1, 1);
    if ((r = g->EndCommandBuffer(g->cmd)) != VK_SUCCESS) return fail_result(g, r);

    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &g->cmd };
    if ((r = g->ResetFences(g->dev, 1, &g->fence)) != VK_SUCCESS) return fail_result(g, r);
    if ((r = g->QueueSubmit(g->queue, 1, &si, g->fence)) != VK_SUCCESS) return fail_result(g, r);
    if ((r = g->WaitForFences(g->dev, 1, &g->fence, VK_TRUE, 5ull * 1000000000ull)) != VK_SUCCESS) return fail_result(g, r);
    return 0;
}
