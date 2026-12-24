/*
 * svpflow GPU engine (Vulkan compute). Original work, LGPL-2.1-or-later.
 *
 * Frame slots in host-mapped storage buffers (upload/download with stride handling), a compute
 * copy, and the motion analysis: luma pyramid plus hierarchical block matching in both directions.
 * Vulkan is loaded with dlopen so that a missing or broken driver makes svp_gpu_create() return NULL.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "svpflow_gpu.h"
#include "svpflow_ref.h"
#include "svpflow_spv_copy.h"
#include "svpflow_spv_pyramid.h"
#include "svpflow_spv_match.h"
#include "svpflow_spv_match_coarse.h"
#include "svpflow_spv_clean.h"
#include "svpflow_spv_select.h"
#include "svpflow_spv_synth.h"
#include "svpflow_spv_expand.h"
#include "svpflow_spv_pack.h"

#define VK_FUNCS(X) \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceProperties) X(CreateDevice) X(GetDeviceProcAddr)
#define VK_DEV_FUNCS(X) \
    X(DestroyDevice) X(GetDeviceQueue) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) \
    X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
    X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
    X(CreateComputePipelines) X(DestroyPipeline) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
    X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateCommandPool) \
    X(DestroyCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) \
    X(ResetCommandBuffer) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
    X(CmdPipelineBarrier) X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit)

#define MAX_SETS 64
#define MAX_STAMPS 48

typedef struct {
    VkBuffer       buf;
    VkDeviceMemory mem;
    uint8_t       *map;
    int            coherent;
    size_t         size;
} Buf;

typedef struct {
    VkShaderModule        shader;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      layout;
    VkPipeline            pipe;
} Pipe;

struct SvpGpu {
    int kgsl;                                /* Adreno kernel device for boost_clock(), -1 if unavailable */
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

    int       width, height, nplanes, bps, shift;
    SvpPixFmt fmt;
    int       plane_wbytes[3], plane_rows[3];
    size_t    plane_pitch[3], plane_off[3], frame_bytes;

    Buf slots[SVP_GPU_SLOTS];

    /* analysis */
    Buf    pyr[SVP_GPU_SLOTS];
    int    pyr_levels[SVP_GPU_SLOTS];        /* levels currently valid in pyr[slot], 0 = stale */
    Buf    vec[2][SVP_MAX_LEVELS];           /* [direction][level], ivec2 per block */
    int    lw[SVP_MAX_LEVELS], lh[SVP_MAX_LEVELS];
    size_t pyr_off[SVP_MAX_LEVELS], pyr_pitch[SVP_MAX_LEVELS], pyr_bytes;

    Buf    vecc[2], conf[2];                 /* cleaned vectors (swapped into vec[dir][0]) and confidence, finest grid */
    int    last_prev, last_cur;
    Buf    params, sel;                      /* per-block parameters (packed on the GPU) and per-group chosen vectors */
    Buf    still, stats;                     /* still-block counters; textured / unmatched block counts of the last pair */
    int    params_valid, params_pending;
    double cut_fraction;                     /* share of textured blocks that match nothing, last pair; <0 = too flat to tell */

    Pipe pipe_copy, pipe_pyr, pipe_match, pipe_coarse, pipe_clean, pipe_select, pipe_synth, pipe_expand, pipe_pack;
    VkDescriptorPool dpool;
    VkCommandPool    cpool;
    VkCommandBuffer  cmd;
    VkFence          fence;

    VkQueryPool qpool;
    float       ts_period;           /* ns per tick, 0 = no timestamps */
    uint32_t    ts_valid_bits;
    const char *stamp_name[MAX_STAMPS];
    float       stamp_ms[MAX_STAMPS];
    int         nstamps;

    int pending;                             /* an asynchronous submission is in flight */
    int pend_nstamps;
    const char *pend_names[MAX_STAMPS];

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
int svp_gpu_has_qcom_block_match(const SvpGpu *g)         { (void)g; return 0; }

static void geometry(SvpGpu *g)
{
    int cw = (g->width + 1) / 2, ch = (g->height + 1) / 2;
    int semi = g->fmt == SVP_PIX_NV12 || g->fmt == SVP_PIX_P010;
    g->bps = (g->fmt == SVP_PIX_P010 || g->fmt == SVP_PIX_YUV420P10) ? 2 : 1;
    g->shift = g->fmt == SVP_PIX_P010 ? 8 : g->fmt == SVP_PIX_YUV420P10 ? 2 : 0;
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

    size_t poff = 0;                              /* pyramid: packed 8-bit levels, pitch a multiple of 16 */
    for (int l = 0; l < SVP_MAX_LEVELS; l++) {
        g->lw[l] = svp_level_dim(g->width, l);
        g->lh[l] = svp_level_dim(g->height, l);
        g->pyr_pitch[l] = align_up((size_t)g->lw[l], 16);
        g->pyr_off[l] = poff;
        poff += align_up(g->pyr_pitch[l] * g->lh[l], 256);
    }
    g->pyr_bytes = poff;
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

/* Memory type for a host-mapped buffer. SVPFLOW_XFER=coherent|cached|auto selects the preference. */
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

static int make_buffer(SvpGpu *g, Buf *b, size_t size)
{
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VkMemoryRequirements mr;
    int type;
    b->size = size;
    if (g->CreateBuffer(g->dev, &bi, NULL, &b->buf) != VK_SUCCESS)
        return -1;
    g->GetBufferMemoryRequirements(g->dev, b->buf, &mr);
    type = pick_memory_type(g, mr.memoryTypeBits, &b->coherent);
    if (type < 0)
        return -1;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = (uint32_t)type };
    if (g->AllocateMemory(g->dev, &ai, NULL, &b->mem) != VK_SUCCESS)
        return -1;
    if (g->BindBufferMemory(g->dev, b->buf, b->mem, 0) != VK_SUCCESS)
        return -1;
    if (g->MapMemory(g->dev, b->mem, 0, VK_WHOLE_SIZE, 0, (void **)&b->map) != VK_SUCCESS)
        return -1;
    memset(b->map, 0, size);
    return 0;
}

static void free_buffer(SvpGpu *g, Buf *b)
{
    if (b->map) g->UnmapMemory(g->dev, b->mem);
    if (b->buf) g->DestroyBuffer(g->dev, b->buf, NULL);
    if (b->mem) g->FreeMemory(g->dev, b->mem, NULL);
}

static void free_pipe(SvpGpu *g, Pipe *p)
{
    if (p->pipe)   g->DestroyPipeline(g->dev, p->pipe, NULL);
    if (p->layout) g->DestroyPipelineLayout(g->dev, p->layout, NULL);
    if (p->dsl)    g->DestroyDescriptorSetLayout(g->dev, p->dsl, NULL);
    if (p->shader) g->DestroyShaderModule(g->dev, p->shader, NULL);
}

void svp_gpu_destroy(SvpGpu *g)
{
    if (!g)
        return;
    if (g->dev) {
        if (g->qpool)  g->DestroyQueryPool(g->dev, g->qpool, NULL);
        if (g->fence)  g->DestroyFence(g->dev, g->fence, NULL);
        if (g->cpool)  g->DestroyCommandPool(g->dev, g->cpool, NULL);
        if (g->dpool)  g->DestroyDescriptorPool(g->dev, g->dpool, NULL);
        free_pipe(g, &g->pipe_copy); free_pipe(g, &g->pipe_pyr); free_pipe(g, &g->pipe_match); free_pipe(g, &g->pipe_coarse); free_pipe(g, &g->pipe_clean); free_pipe(g, &g->pipe_select); free_pipe(g, &g->pipe_synth); free_pipe(g, &g->pipe_expand); free_pipe(g, &g->pipe_pack);
        for (int i = 0; i < SVP_GPU_SLOTS; i++) { free_buffer(g, &g->slots[i]); free_buffer(g, &g->pyr[i]); }
        for (int d = 0; d < 2; d++) {
            for (int l = 0; l < SVP_MAX_LEVELS; l++) free_buffer(g, &g->vec[d][l]);
            free_buffer(g, &g->vecc[d]); free_buffer(g, &g->conf[d]);
        }
        if (g->pending && g->fence) g->WaitForFences(g->dev, 1, &g->fence, VK_TRUE, 5ull * 1000000000ull);
        free_buffer(g, &g->params); free_buffer(g, &g->sel); free_buffer(g, &g->still); free_buffer(g, &g->stats);
        g->DestroyDevice(g->dev, NULL);
    }
    if (g->instance && g->DestroyInstance)
        g->DestroyInstance(g->instance, NULL);
    /* The Vulkan loader is deliberately never dlclose()d: unloading a GPU driver while the process
     * lives is unsafe, and the loader keeps global state that a later svp_gpu_create() reuses. */
    if (g->kgsl >= 0)
        close(g->kgsl);
    free(g);
}

static int make_pipe(SvpGpu *g, Pipe *p, const uint32_t *spv, size_t spv_bytes, int nbind, uint32_t push)
{
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_bytes, .pCode = spv };
    if (g->CreateShaderModule(g->dev, &smi, NULL, &p->shader) != VK_SUCCESS) return -1;
    VkDescriptorSetLayoutBinding b[8];
    for (int i = 0; i < nbind; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ .binding = (uint32_t)i, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                               .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = (uint32_t)nbind, .pBindings = b };
    if (g->CreateDescriptorSetLayout(g->dev, &dli, NULL, &p->dsl) != VK_SUCCESS) return -1;
    VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = push };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &p->dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    if (g->CreatePipelineLayout(g->dev, &pli, NULL, &p->layout) != VK_SUCCESS) return -1;
    VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = p->layout,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = p->shader, .pName = "main" } };
    return g->CreateComputePipelines(g->dev, VK_NULL_HANDLE, 1, &ci, NULL, &p->pipe) == VK_SUCCESS ? 0 : -1;
}

static int build_pipelines(SvpGpu *g)
{
    if (make_pipe(g, &g->pipe_copy,  svp_spv_copy,    sizeof(svp_spv_copy),    2, 4)  < 0) return -1;
    if (make_pipe(g, &g->pipe_pyr,   svp_spv_pyramid, sizeof(svp_spv_pyramid), 2, 44) < 0) return -1;
    if (make_pipe(g, &g->pipe_match, svp_spv_match,   sizeof(svp_spv_match),   4, 64) < 0) return -1;
    if (make_pipe(g, &g->pipe_coarse, svp_spv_match_coarse, sizeof(svp_spv_match_coarse), 4, 64) < 0) return -1;
    if (make_pipe(g, &g->pipe_clean, svp_spv_clean, sizeof(svp_spv_clean), 5, 36) < 0) return -1;
    if (make_pipe(g, &g->pipe_select, svp_spv_select, sizeof(svp_spv_select), 4, 48) < 0) return -1;
    if (make_pipe(g, &g->pipe_synth, svp_spv_synth, sizeof(svp_spv_synth), 4, 44) < 0) return -1;
    if (make_pipe(g, &g->pipe_expand, svp_spv_expand, sizeof(svp_spv_expand), 2, 20) < 0) return -1;
    if (make_pipe(g, &g->pipe_pack, svp_spv_pack, sizeof(svp_spv_pack), 7, 4) < 0) return -1;

    VkDescriptorPoolSize ps = { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = MAX_SETS * 8 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = MAX_SETS, .poolSizeCount = 1, .pPoolSizes = &ps };
    if (g->CreateDescriptorPool(g->dev, &dpi, NULL, &g->dpool) != VK_SUCCESS) return -1;

    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g->qfam };
    if (g->CreateCommandPool(g->dev, &cpi, NULL, &g->cpool) != VK_SUCCESS) return -1;
    VkCommandBufferAllocateInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g->cpool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (g->AllocateCommandBuffers(g->dev, &cbi, &g->cmd) != VK_SUCCESS) return -1;
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    return g->CreateFence(g->dev, &fi, NULL, &g->fence) == VK_SUCCESS ? 0 : -1;
}

/*
 * Adreno only: the kernel's clock governor sees our short bursts with idle gaps as a light load and may hold a clock too low
 * for the deadline. Switching its power control off jumps to the top clock; switching it back on at once lets the governor
 * lower the clock again gradually. Never leave it off: the setting is device-wide and outlives the process.
 */
static void boost_clock(SvpGpu *g)
{
    struct { unsigned int type; void *value; size_t size; } prop;       /* struct kgsl_device_getproperty */
    unsigned int on = 0;
    if (g->kgsl < 0)
        return;
    prop.type = 0xE; prop.value = &on; prop.size = sizeof(on);           /* KGSL_PROP_PWRCTRL */
    int r = ioctl(g->kgsl, _IOW(0x09, 0x32, prop), &prop);               /* IOCTL_KGSL_SETPROPERTY */
    on = 1;
    if ((ioctl(g->kgsl, _IOW(0x09, 0x32, prop), &prop) | r) < 0) { close(g->kgsl); g->kgsl = -1; }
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
    g->kgsl = open("/dev/kgsl-3d0", O_RDWR);             /* absent on anything but Adreno */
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
    if (g->EnumeratePhysicalDevices(g->instance, &nphys, NULL) != VK_SUCCESS || (uint32_t)device_index >= nphys) {
        ERR("no physical device %d (found %u)", device_index, nphys); goto fail;
    }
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
    if (best >= 0) g->ts_valid_bits = qp[best].timestampValidBits;
    free(qp);
    if (best < 0) { ERR("no compute queue family"); goto fail; }
    g->qfam = (uint32_t)best;
    g->GetPhysicalDeviceMemoryProperties(g->phys, &g->memprops);
    VkPhysicalDeviceProperties props;
    g->GetPhysicalDeviceProperties(g->phys, &props);

    float prio = 0.5f;   /* below the renderer's queue: the filter must not starve mpv */
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g->qfam,
                                    .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VkResult dr = g->CreateDevice(g->phys, &dci, NULL, &g->dev);
    if (dr != VK_SUCCESS) { g->dev = VK_NULL_HANDLE; ERR("vkCreateDevice failed (%d)", (int)dr); goto fail; }
    if (load_device_funcs(g) < 0) { ERR("device function missing"); goto fail; }
    g->GetDeviceQueue(g->dev, g->qfam, 0, &g->queue);

    for (int i = 0; i < SVP_GPU_SLOTS; i++) {
        if (make_buffer(g, &g->slots[i], g->frame_bytes) < 0) { ERR("cannot allocate frame slot %d (%zu bytes)", i, g->frame_bytes); goto fail; }
        if (make_buffer(g, &g->pyr[i], g->pyr_bytes) < 0) { ERR("cannot allocate pyramid %d", i); goto fail; }
    }
    for (int d = 0; d < 2; d++)
        for (int l = 0; l < SVP_MAX_LEVELS; l++) {
            size_t n = (size_t)svp_grid_dim(g->width, l) * svp_grid_dim(g->height, l);
            if (make_buffer(g, &g->vec[d][l], n * 8) < 0) { ERR("cannot allocate vector field"); goto fail; }
        }
    for (int d = 0; d < 2; d++) {
        size_t n = (size_t)svp_grid_dim(g->width, 0) * svp_grid_dim(g->height, 0);
        if (make_buffer(g, &g->vecc[d], n * 8) < 0 || make_buffer(g, &g->conf[d], n * 8) < 0) { ERR("cannot allocate confidence buffers"); goto fail; }
    }
    {
        size_t nb = (size_t)svp_grid_dim(g->width, 0) * svp_grid_dim(g->height, 0), ng = (size_t)((g->width + 1) / 2) * ((g->height + 1) / 2);
        if (make_buffer(g, &g->params, nb * 32) < 0 || make_buffer(g, &g->sel, ng * 16) < 0 ||
            make_buffer(g, &g->still, nb * 4) < 0 || make_buffer(g, &g->stats, 64) < 0) { ERR("cannot allocate synthesis buffers"); goto fail; }
    }
    if (build_pipelines(g) < 0) { ERR("cannot build the compute pipelines"); goto fail; }
    if (g->ts_valid_bits && props.limits.timestampPeriod > 0) {      /* optional: timing is a diagnostic only */
        VkQueryPoolCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = MAX_STAMPS };
        if (g->CreateQueryPool(g->dev, &qi, NULL, &g->qpool) == VK_SUCCESS)
            g->ts_period = props.limits.timestampPeriod;
        else
            g->qpool = VK_NULL_HANDLE;
    }
    return g;

fail:
    svp_gpu_destroy(g);
    return NULL;
}

static void sync_range(SvpGpu *g, Buf *s, int invalidate)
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
    Buf *s = &g->slots[slot];
    for (int p = 0; p < g->nplanes; p++)
        for (int r = 0; r < g->plane_rows[p]; r++)
            memcpy(s->map + g->plane_off[p] + (size_t)r * g->plane_pitch[p],
                   planes[p] + (size_t)r * strides[p], g->plane_wbytes[p]);
    sync_range(g, s, 0);
    g->pyr_levels[slot] = 0;                 /* the pyramid of this slot is stale */
    return 0;
}

int svp_gpu_download(SvpGpu *g, int slot, uint8_t *const planes[3], const int strides[3])
{
    if (check_slot(g, slot) < 0)
        return -1;
    Buf *s = &g->slots[slot];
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

/* One recorded submission: descriptor sets are allocated per recording and the pool is reset before the next. */
typedef struct { SvpGpu *g; int nsets; int nstamps; const char *names[MAX_STAMPS]; } Rec;

static int rec_begin(SvpGpu *g, Rec *rc)
{
    VkResult r;
    rc->g = g; rc->nsets = 0; rc->nstamps = 0;
    if (g->pending && svp_gpu_wait(g) < 0)
        return -1;
    if ((r = g->ResetDescriptorPool(g->dev, g->dpool, 0)) != VK_SUCCESS) return fail_result(g, r);
    VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if ((r = g->ResetCommandBuffer(g->cmd, 0)) != VK_SUCCESS) return fail_result(g, r);
    if ((r = g->BeginCommandBuffer(g->cmd, &bgi)) != VK_SUCCESS) return fail_result(g, r);
    if (g->qpool) g->CmdResetQueryPool(g->cmd, g->qpool, 0, MAX_STAMPS);
    return 0;
}

/* Bind `nbuf` buffers (<= 8), push constants, dispatch. */
static int rec_dispatch(Rec *rc, Pipe *p, const VkBuffer *bufs, int nbuf, const void *push, uint32_t push_size,
                        uint32_t gx, uint32_t gy)
{
    SvpGpu *g = rc->g;
    if (rc->nsets >= MAX_SETS)
        return -1;
    VkDescriptorSet set;
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g->dpool,
        .descriptorSetCount = 1, .pSetLayouts = &p->dsl };
    VkResult r = g->AllocateDescriptorSets(g->dev, &dai, &set);
    if (r != VK_SUCCESS) return fail_result(g, r);
    rc->nsets++;
    VkDescriptorBufferInfo bi[8];
    VkWriteDescriptorSet w[8];
    for (int i = 0; i < nbuf; i++) {
        bi[i] = (VkDescriptorBufferInfo){ .buffer = bufs[i], .offset = 0, .range = VK_WHOLE_SIZE };
        w[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = (uint32_t)i,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[i] };
    }
    g->UpdateDescriptorSets(g->dev, (uint32_t)nbuf, w, 0, NULL);
    g->CmdBindPipeline(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipe);
    g->CmdBindDescriptorSets(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p->layout, 0, 1, &set, 0, NULL);
    g->CmdPushConstants(g->cmd, p->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push);
    g->CmdDispatch(g->cmd, gx, gy, 1);
    return 0;
}

/* GPU timestamp after everything recorded so far; the stage is named after what ended there. */
static void rec_stamp(Rec *rc, const char *name)
{
    if (!rc->g->qpool || rc->nstamps >= MAX_STAMPS)
        return;
    rc->g->CmdWriteTimestamp(rc->g->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, rc->g->qpool, (uint32_t)rc->nstamps);
    rc->names[rc->nstamps++] = name;
}

static void rec_barrier(Rec *rc)
{
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    rc->g->CmdPipelineBarrier(rc->g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              0, 1, &mb, 0, NULL, 0, NULL);
}

static void read_stamps(SvpGpu *g, int n, const char *const *names)
{
    g->nstamps = 0;
    if (!g->qpool || n < 2)
        return;
    uint64_t t[MAX_STAMPS];
    if (g->GetQueryPoolResults(g->dev, g->qpool, 0, (uint32_t)n, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    uint64_t mask = g->ts_valid_bits >= 64 ? ~0ull : ((1ull << g->ts_valid_bits) - 1);
    for (int i = 1; i < n; i++) {
        g->stamp_name[g->nstamps] = names[i];
        g->stamp_ms[g->nstamps++] = (float)(((t[i] - t[i - 1]) & mask) * (double)g->ts_period / 1e6);
    }
}

/* Ends the recording and submits it without waiting. */
static int rec_submit_nowait(Rec *rc)
{
    SvpGpu *g = rc->g;
    VkResult r;
    if ((r = g->EndCommandBuffer(g->cmd)) != VK_SUCCESS) return fail_result(g, r);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &g->cmd };
    if ((r = g->ResetFences(g->dev, 1, &g->fence)) != VK_SUCCESS) return fail_result(g, r);
    if ((r = g->QueueSubmit(g->queue, 1, &si, g->fence)) != VK_SUCCESS) return fail_result(g, r);
    g->pending = 1;
    g->pend_nstamps = rc->nstamps;
    memcpy(g->pend_names, rc->names, sizeof(rc->names));
    return 0;
}

static int read_stats(SvpGpu *g);

int svp_gpu_wait(SvpGpu *g)
{
    if (!g)
        return -1;
    if (!g->pending)
        return g->lost ? -1 : 0;
    g->pending = 0;
    VkResult r = g->WaitForFences(g->dev, 1, &g->fence, VK_TRUE, 5ull * 1000000000ull);
    if (r != VK_SUCCESS) return fail_result(g, r);
    read_stamps(g, g->pend_nstamps, g->pend_names);
    return read_stats(g);
}

static int rec_submit(Rec *rc)
{
    if (rec_submit_nowait(rc) < 0)
        return -1;
    SvpGpu *g = rc->g;
    g->pending = 0;
    VkResult r = g->WaitForFences(g->dev, 1, &g->fence, VK_TRUE, 5ull * 1000000000ull);
    if (r != VK_SUCCESS) return fail_result(g, r);
    read_stamps(g, rc->nstamps, rc->names);
    return 0;
}

int svp_gpu_timings(const SvpGpu *g, const char **names, float *ms, int max)
{
    int n = g->nstamps < max ? g->nstamps : max;
    for (int i = 0; i < n; i++) { names[i] = g->stamp_name[i]; ms[i] = g->stamp_ms[i]; }
    return n;
}

int svp_gpu_passthrough(SvpGpu *g, int in_slot, int out_slot)
{
    if (check_slot(g, in_slot) < 0 || check_slot(g, out_slot) < 0)
        return -1;
    Rec rc;
    VkBuffer bufs[2] = { g->slots[in_slot].buf, g->slots[out_slot].buf };
    uint32_t words = (uint32_t)(g->frame_bytes / 4);
    if (rec_begin(g, &rc) < 0) return -1;
    if (rec_dispatch(&rc, &g->pipe_copy, bufs, 2, &words, 4, (words + 255) / 256, 1) < 0) return -1;
    return rec_submit(&rc);
}

/* ---- motion analysis ---- */

typedef struct { int mode, srcW, srcH, srcOff, srcPitch, bps, shift, dstW, dstH, dstOff, dstPitch; } PyrPush;
typedef struct { int w, h, bw, bh, B, pbw, pbh, pB, srcOff, srcPitch, refOff, refPitch, coarsest, finest, R, light; } MatchPush;

static int record_pyramid(SvpGpu *g, Rec *rc, int slot, int nl)
{
    Buf *p = &g->pyr[slot];
    PyrPush pp = { .mode = 0, .srcW = g->width, .srcH = g->height, .srcOff = (int)g->plane_off[0], .srcPitch = (int)g->plane_pitch[0],
                   .bps = g->bps, .shift = g->shift, .dstW = g->lw[0], .dstH = g->lh[0], .dstOff = (int)g->pyr_off[0], .dstPitch = (int)g->pyr_pitch[0] };
    VkBuffer b0[2] = { g->slots[slot].buf, p->buf };
    if (rec_dispatch(rc, &g->pipe_pyr, b0, 2, &pp, sizeof(pp), ((uint32_t)pp.dstPitch / 4 + 7) / 8, ((uint32_t)pp.dstH + 7) / 8) < 0) return -1;
    for (int l = 1; l < nl; l++) {
        rec_barrier(rc);
        PyrPush d = { .mode = 1, .srcW = g->lw[l - 1], .srcH = g->lh[l - 1], .srcOff = (int)g->pyr_off[l - 1], .srcPitch = (int)g->pyr_pitch[l - 1],
                      .bps = 1, .shift = 0, .dstW = g->lw[l], .dstH = g->lh[l], .dstOff = (int)g->pyr_off[l], .dstPitch = (int)g->pyr_pitch[l] };
        VkBuffer b[2] = { p->buf, p->buf };
        if (rec_dispatch(rc, &g->pipe_pyr, b, 2, &d, sizeof(d), ((uint32_t)d.dstPitch / 4 + 7) / 8, ((uint32_t)d.dstH + 7) / 8) < 0) return -1;
    }
    return 0;
}

/* Records pyramids (where stale) and both motion fields; returns the pyramid depth or -1. */
static int record_analyse(SvpGpu *g, Rec *rcp, int prev_slot, int cur_slot, int quality)
{
    Rec rc = *rcp;
    int nl = svp_pyr_levels(g->width, g->height, quality), fl = svp_finest_level(quality), last = svp_last_level(quality);
    if (fl > nl - 1) fl = nl - 1;
    if (last > fl) last = fl;

    int slots[2] = { prev_slot, cur_slot }, built = 0;
    for (int i = 0; i < 2; i++)
        if (g->pyr_levels[slots[i]] != nl) {
            if (record_pyramid(g, &rc, slots[i], nl) < 0) return -1;
            built = 1;
        }
    if (built) rec_barrier(&rc);
    rec_stamp(&rc, "pyramid");

    for (int dir = 0; dir < 2; dir++) {
        int src = dir == 0 ? prev_slot : cur_slot, ref = dir == 0 ? cur_slot : prev_slot;
        for (int l = nl - 1; l >= last; l--) {
            int B = svp_block_size_at(l, fl), bw = svp_grid_dim_b(g->width, l, B), bh = svp_grid_dim_b(g->height, l, B);
            int pB = svp_block_size_at(l + 1, fl);
            MatchPush mp = { .w = g->lw[l], .h = g->lh[l], .bw = bw, .bh = bh, .B = B,
                .pbw = l < nl - 1 ? svp_grid_dim_b(g->width, l + 1, pB) : 1, .pbh = l < nl - 1 ? svp_grid_dim_b(g->height, l + 1, pB) : 1,
                .pB = pB, .srcOff = (int)g->pyr_off[l], .srcPitch = (int)g->pyr_pitch[l],
                .refOff = (int)g->pyr_off[l], .refPitch = (int)g->pyr_pitch[l],
                .coarsest = l == nl - 1, .finest = l == fl, .R = SVP_SEARCH_R, .light = l < fl };
            VkBuffer bufs[4] = { g->pyr[src].buf, g->pyr[ref].buf, g->vec[dir][l < nl - 1 ? l + 1 : l].buf, g->vec[dir][l].buf };
            int coarsest = l == nl - 1;     /* coarsest level: one 64-thread workgroup per block */
            if (rec_dispatch(&rc, coarsest ? &g->pipe_coarse : &g->pipe_match, bufs, 4, &mp, sizeof(mp),
                             coarsest ? (uint32_t)(bw * bh) : ((uint32_t)(bw * bh) + 63) / 64, 1) < 0) return -1;
            rec_barrier(&rc);
            static const char *const fwd[SVP_MAX_LEVELS] = { "fwd L0", "fwd L1", "fwd L2", "fwd L3" };
            static const char *const bwd[SVP_MAX_LEVELS] = { "bwd L0", "bwd L1", "bwd L2", "bwd L3" };
            rec_stamp(&rc, dir == 0 ? fwd[l] : bwd[l]);
        }
        if (last > 0) {                 /* expand the matched field to the full-resolution 8x8 grid */
            int ow = svp_grid_dim(g->width, 0), oh = svp_grid_dim(g->height, 0);
            int ep[5] = { ow, oh, svp_grid_dim_b(g->width, last, 8), svp_grid_dim_b(g->height, last, 8), last };
            VkBuffer eb[2] = { g->vec[dir][last].buf, g->vec[dir][0].buf };
            if (rec_dispatch(&rc, &g->pipe_expand, eb, 2, ep, sizeof(ep), ((uint32_t)(ow * oh) + 63) / 64, 1) < 0) return -1;
            rec_barrier(&rc);
        }
    }
    *rcp = rc;
    return nl;
}

int svp_gpu_analyse(SvpGpu *g, int prev_slot, int cur_slot, int quality)
{
    if (check_slot(g, prev_slot) < 0 || check_slot(g, cur_slot) < 0 || prev_slot == cur_slot)
        return -1;
    Rec rc;
    if (rec_begin(g, &rc) < 0) return -1;
    rec_stamp(&rc, "start");
    int nl = record_analyse(g, &rc, prev_slot, cur_slot, quality);
    if (nl < 0 || rec_submit(&rc) < 0) return -1;
    g->pyr_levels[prev_slot] = g->pyr_levels[cur_slot] = nl;
    g->last_prev = prev_slot; g->last_cur = cur_slot;
    return 0;
}

int svp_gpu_read_vectors(SvpGpu *g, int dir, int16_t *vx, int16_t *vy, int *blocks_w, int *blocks_h)
{
    if (!g || g->lost || dir < 0 || dir > 1)
        return -1;
    int bw = svp_grid_dim(g->width, 0), bh = svp_grid_dim(g->height, 0);
    Buf *b = &g->vec[dir][0];
    sync_range(g, b, 1);
    const int32_t *v = (const int32_t *)b->map;
    for (int i = 0; i < bw * bh; i++) { vx[i] = (int16_t)v[2 * i]; vy[i] = (int16_t)v[2 * i + 1]; }
    if (blocks_w) *blocks_w = bw;
    if (blocks_h) *blocks_h = bh;
    return 0;
}

/* ---- cleanup and confidence ---- */

typedef struct { int w, h, bw, bh, srcOff, srcPitch, refOff, refPitch, mode; } CleanPush;

/* After the fence: scene-cut statistics written by the pack pass. */
static int read_stats(SvpGpu *g)
{
    if (!g->params_pending)
        return 0;
    g->params_pending = 0;
    sync_range(g, &g->stats, 1);
    const uint32_t *st = (const uint32_t *)g->stats.map;
    int nb = svp_grid_dim(g->width, 0) * svp_grid_dim(g->height, 0);
    g->cut_fraction = (int)st[0] * 20 >= nb ? (double)st[1] / st[0] : -1.0;    /* need 5% textured blocks to judge */
    g->params_valid = 1;
    return 0;
}

/* Records median, confidence and pack for the pair (g->last_prev, g->last_cur); swaps the cleaned fields in. */
static int record_clean(SvpGpu *g, Rec *rc)
{
    int bw = svp_grid_dim(g->width, 0), bh = svp_grid_dim(g->height, 0);
    uint32_t groups = ((uint32_t)(bw * bh) + 63) / 64;
    memset(g->stats.map, 0, 8);                         /* the GPU is idle: rec_begin waited */
    sync_range(g, &g->stats, 0);
    CleanPush cp = { .w = g->lw[0], .h = g->lh[0], .bw = bw, .bh = bh, .srcOff = (int)g->pyr_off[0], .srcPitch = (int)g->pyr_pitch[0],
                     .refOff = (int)g->pyr_off[0], .refPitch = (int)g->pyr_pitch[0], .mode = 0 };
    for (int dir = 0; dir < 2; dir++) {                 /* pass 1: median, raw -> cleaned */
        VkBuffer b[5] = { g->pyr[g->last_prev].buf, g->pyr[g->last_cur].buf, g->vec[dir][0].buf, g->vecc[dir].buf, g->vec[1 - dir][0].buf };
        if (rec_dispatch(rc, &g->pipe_clean, b, 5, &cp, sizeof(cp), groups, 1) < 0) return -1;
    }
    rec_barrier(rc);
    rec_stamp(rc, "median");
    cp.mode = 1;
    for (int dir = 0; dir < 2; dir++) {                 /* pass 2: confidence from the cleaned fields */
        int src = dir == 0 ? g->last_prev : g->last_cur, ref = dir == 0 ? g->last_cur : g->last_prev;
        VkBuffer b[5] = { g->pyr[src].buf, g->pyr[ref].buf, g->vecc[dir].buf, g->conf[dir].buf, g->vecc[1 - dir].buf };
        if (rec_dispatch(rc, &g->pipe_clean, b, 5, &cp, sizeof(cp), groups, 1) < 0) return -1;
    }
    rec_barrier(rc);
    rec_stamp(rc, "confidence");
    int nb = bw * bh;                                   /* pass 3: pack for synthesis, still counters, cut statistics */
    VkBuffer pb[7] = { g->vecc[0].buf, g->vecc[1].buf, g->conf[0].buf, g->conf[1].buf, g->params.buf, g->still.buf, g->stats.buf };
    if (rec_dispatch(rc, &g->pipe_pack, pb, 7, &nb, 4, ((uint32_t)nb + 63) / 64, 1) < 0) return -1;
    rec_barrier(rc);
    rec_stamp(rc, "pack");
    for (int dir = 0; dir < 2; dir++) {                 /* the cleaned field becomes the field */
        Buf t = g->vec[dir][0]; g->vec[dir][0] = g->vecc[dir]; g->vecc[dir] = t;
    }
    g->params_valid = 0;
    g->params_pending = 1;
    return 0;
}

int svp_gpu_scene_cut(const SvpGpu *g, double threshold)
{
    return g && g->params_valid && g->cut_fraction >= 0 && g->cut_fraction > threshold;
}

void svp_gpu_reset_state(SvpGpu *g)
{
    if (!g) return;
    if (g->pending) svp_gpu_wait(g);
    memset(g->still.map, 0, (size_t)svp_grid_dim(g->width, 0) * svp_grid_dim(g->height, 0) * 4);
    sync_range(g, &g->still, 0);
    g->params_valid = 0;
}

int svp_gpu_clean(SvpGpu *g)
{
    if (!g || g->lost || g->pyr_levels[g->last_prev] == 0 || g->pyr_levels[g->last_cur] == 0)
        return -1;
    Rec rc;
    if (rec_begin(g, &rc) < 0) return -1;
    rec_stamp(&rc, "start");
    if (record_clean(g, &rc) < 0 || rec_submit(&rc) < 0) return -1;
    return read_stats(g);
}

int svp_gpu_read_confidence(SvpGpu *g, int dir, float *conf, int *blocks_w, int *blocks_h)
{
    if (!g || g->lost || dir < 0 || dir > 1)
        return -1;
    int bw = svp_grid_dim(g->width, 0), bh = svp_grid_dim(g->height, 0);
    Buf *b = &g->conf[dir];
    sync_range(g, b, 1);
    const int32_t *v = (const int32_t *)b->map;
    for (int i = 0; i < bw * bh; i++) memcpy(&conf[i], &v[2 * i], sizeof(float));
    if (blocks_w) *blocks_w = bw;
    if (blocks_h) *blocks_h = bh;
    return 0;
}

/* ---- synthesis ---- */

typedef struct { int w, h, gw, gh, bw, bh; float t; int maskStatic; int poff, ppitch, bps, shift; } SelPush;
typedef struct { int plane, chan, bps, pw, ph, poff, ppitch, gw, gh, maxv; float t; } SynthPush;

static int record_synth(SvpGpu *g, Rec *rc, int prev_slot, int cur_slot, int out_slot, double t, int mask_static)
{
    int gw = (g->width + 3) / 4, gh = (g->height + 3) / 4;       /* 4x4 luma groups */
    SelPush sp = { .w = g->width, .h = g->height, .gw = gw, .gh = gh, .bw = svp_grid_dim(g->width, 0), .bh = svp_grid_dim(g->height, 0),
                   .t = (float)t, .maskStatic = mask_static != 0, .poff = (int)g->plane_off[0], .ppitch = (int)g->plane_pitch[0],
                   .bps = g->bps, .shift = g->shift };
    VkBuffer sb[4] = { g->slots[prev_slot].buf, g->slots[cur_slot].buf, g->params.buf, g->sel.buf };
    if (rec_dispatch(rc, &g->pipe_select, sb, 4, &sp, sizeof(sp), ((uint32_t)gw + 7) / 8, ((uint32_t)gh + 7) / 8) < 0) return -1;
    rec_barrier(rc);
    rec_stamp(rc, "select");
    int semi = g->fmt == SVP_PIX_NV12 || g->fmt == SVP_PIX_P010;
    int maxv = g->bps == 1 ? 255 : g->shift == 8 ? 65535 : 1023;
    for (int p = 0; p < g->nplanes; p++) {
        int chan = (p == 1 && semi) ? 2 : 1;
        SynthPush yp = { .plane = p, .chan = chan, .bps = g->bps, .pw = p == 0 ? g->width : (g->width + 1) / 2, .ph = g->plane_rows[p],
                         .poff = (int)g->plane_off[p], .ppitch = (int)g->plane_pitch[p], .gw = gw, .gh = gh, .maxv = maxv, .t = (float)t };
        VkBuffer yb[4] = { g->slots[prev_slot].buf, g->slots[cur_slot].buf, g->slots[out_slot].buf, g->sel.buf };
        if (rec_dispatch(rc, &g->pipe_synth, yb, 4, &yp, sizeof(yp), ((uint32_t)yp.ppitch / 4 + 7) / 8, ((uint32_t)yp.ph + 7) / 8) < 0) return -1;
    }
    rec_barrier(rc);                                    /* the next frame's selection overwrites the shared group buffer */
    rec_stamp(rc, "warp");
    return 0;
}

int svp_gpu_synthesize(SvpGpu *g, int prev_slot, int cur_slot, int out_slot, double t, int mask_static)
{
    if (check_slot(g, prev_slot) < 0 || check_slot(g, cur_slot) < 0 || check_slot(g, out_slot) < 0 ||
        !g->params_valid || prev_slot != g->last_prev || cur_slot != g->last_cur ||
        out_slot == prev_slot || out_slot == cur_slot || !(t > 0.0 && t < 1.0))
        return -1;
    Rec rc;
    if (rec_begin(g, &rc) < 0) return -1;
    rec_stamp(&rc, "start");
    if (record_synth(g, &rc, prev_slot, cur_slot, out_slot, t, mask_static) < 0) return -1;
    return rec_submit(&rc);
}

int svp_gpu_submit_interval(SvpGpu *g, int prev_slot, int cur_slot, int quality, int mask_static,
                            const double *t, const int *out_slots, int n)
{
    if (check_slot(g, prev_slot) < 0 || check_slot(g, cur_slot) < 0 || prev_slot == cur_slot ||
        n < 0 || n > SVP_MAX_INTERVAL_FRAMES)
        return -1;
    for (int i = 0; i < n; i++)
        if (check_slot(g, out_slots[i]) < 0 || out_slots[i] == prev_slot || out_slots[i] == cur_slot || !(t[i] > 0.0 && t[i] < 1.0))
            return -1;
    Rec rc;
    if (rec_begin(g, &rc) < 0) return -1;
    rec_stamp(&rc, "start");
    int nl = record_analyse(g, &rc, prev_slot, cur_slot, quality);
    if (nl < 0) return -1;
    g->pyr_levels[prev_slot] = g->pyr_levels[cur_slot] = nl;
    g->last_prev = prev_slot; g->last_cur = cur_slot;
    if (record_clean(g, &rc) < 0) return -1;
    for (int i = 0; i < n; i++)
        if (record_synth(g, &rc, prev_slot, cur_slot, out_slots[i], t[i], mask_static) < 0) return -1;
    boost_clock(g);
    return rec_submit_nowait(&rc);
}
