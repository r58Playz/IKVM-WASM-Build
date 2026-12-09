// mcsim_vulkan.c - SDL3 + Vulkan, the way Minecraft 26.3+'s Vulkan backend reaches it through org.lwjgl.sdl and
// org.lwjgl.vulkan: an SDL_WINDOW_VULKAN window, SDL_Vulkan_GetVkGetInstanceProcAddr, SDL_Vulkan_CreateSurface, a
// FIFO swapchain, and per frame acquire -> record -> submit -> present with fences, never yielding.
#include "mcsim.h"

#include <SDL3/SDL.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <SDL3/SDL_vulkan.h>
#include <stdio.h>
#include <string.h>

extern Uint32 SDL_Emscripten_GetFrameCount(void);
extern Uint32 timer_event;
void mcsim_sdl_handle_event(SDL_Window *window, const SDL_Event *e);

#define VK_INSTANCE_FUNCS(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr) X(vkDestroySurfaceKHR)
#define VK_DEVICE_FUNCS(X) \
    X(vkGetDeviceQueue) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) \
    X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit) X(vkCreateCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) \
    X(vkCmdPipelineBarrier) X(vkCmdClearColorImage) X(vkCmdCopyImageToBuffer) X(vkCreateSemaphore) \
    X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle) X(vkCreateBuffer) \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) \
    X(vkInvalidateMappedMemoryRanges) X(vkCmdSetViewport) X(vkCmdSetScissor)

static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
static PFN_vkCreateInstance vkCreateInstance;
#define DECLARE(name) static PFN_##name name;
VK_INSTANCE_FUNCS(DECLARE)
VK_DEVICE_FUNCS(DECLARE)

#define FRAMES 2
#define MAX_IMAGES 8

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkDevice device;
static VkQueue queue;
static uint32_t queue_family;
static VkSurfaceKHR surface;
static VkSwapchainKHR swapchain;
static VkFormat format;
static VkExtent2D extent;
static VkImage images[MAX_IMAGES];
static uint32_t image_count;
static VkCommandPool pool;
static VkCommandBuffer cmd[FRAMES];
static VkSemaphore acquired[FRAMES], rendered[MAX_IMAGES];
static VkFence in_flight[FRAMES];
static VkBuffer probe_buffer;
static VkDeviceMemory probe_memory;
static uint8_t *probe_mapped;
static int probe_pending[FRAMES];
static int can_copy;
// Extra commands recorded per frame (argv[2]): a stand-in for a game's draw-call volume, to measure what each
// recorded command costs the game thread
static int extra_cmds;
// Busy CPU time per frame, in ms (argv[3]): a stand-in for game logic, to see presents overlap with it
static double busy_ms;
static double record_ms_total, frame_ms_total;
static int timed_frames;

#define CHECK(call)                                                          \
    do {                                                                     \
        VkResult r_ = (call);                                                \
        if (r_ != VK_SUCCESS) {                                              \
            mcsim_note("%s failed: VkResult %d", #call, (int)r_);            \
            return 0;                                                        \
        }                                                                    \
    } while (0)

static int create_swapchain(void)
{
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
    extent = caps.currentExtent;
    if (extent.width == 0xffffffffu) {
        extent.width = (uint32_t)g_stats.width;
        extent.height = (uint32_t)g_stats.height;
    }
    uint32_t count = 0;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, NULL));
    VkSurfaceFormatKHR formats[32];
    if (count > 32) {
        count = 32;
    }
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats));
    format = formats[0].format;
    for (uint32_t i = 0; i < count; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            format = formats[i].format;
            break;
        }
    }
    can_copy = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    uint32_t min_images = caps.minImageCount + 1;
    if (caps.maxImageCount && min_images > caps.maxImageCount) {
        min_images = caps.maxImageCount;
    }
    VkSwapchainKHR old = swapchain;
    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface,
        .minImageCount = min_images,
        .imageFormat = format,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (can_copy ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
        .oldSwapchain = old,
    };
    CHECK(vkCreateSwapchainKHR(device, &info, NULL, &swapchain));
    if (old) {
        vkDestroySwapchainKHR(device, old, NULL);
    }
    image_count = MAX_IMAGES;
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &image_count, images));
    printf("[mcsim] swapchain %ux%u, %u images, format %d, copy %d\n", extent.width, extent.height, image_count, (int)format, can_copy);
    return 1;
}

static int init_vulkan(SDL_Window *window)
{
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!vkGetInstanceProcAddr) {
        mcsim_note("SDL_Vulkan_GetVkGetInstanceProcAddr: %s", SDL_GetError());
        return 0;
    }
    vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance");

    Uint32 ext_count = 0;
    const char *const *exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
    const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "mcsim", .apiVersion = VK_API_VERSION_1_2 };
    const VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledExtensionCount = ext_count,
        .ppEnabledExtensionNames = exts,
    };
    CHECK(vkCreateInstance(&ici, NULL, &instance));
#define LOAD_I(name) name = (PFN_##name)vkGetInstanceProcAddr(instance, #name);
    VK_INSTANCE_FUNCS(LOAD_I)

    if (!SDL_Vulkan_CreateSurface(window, instance, NULL, &surface)) {
        mcsim_note("SDL_Vulkan_CreateSurface: %s", SDL_GetError());
        return 0;
    }

    uint32_t gpu_count = 1;
    VkResult r = vkEnumeratePhysicalDevices(instance, &gpu_count, &gpu);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || gpu_count == 0) {
        mcsim_note("no Vulkan device (%d)", (int)r);
        return 0;
    }
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    snprintf(g_stats.gl_version, sizeof(g_stats.gl_version), "Vulkan %u.%u.%u %s", VK_VERSION_MAJOR(props.apiVersion),
             VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion), props.deviceName);
    printf("[mcsim] %s\n", g_stats.gl_version);

    uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, NULL);
    VkQueueFamilyProperties families[16];
    if (family_count > 16) {
        family_count = 16;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &family_count, families);
    queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < family_count; i++) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &present);
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
            queue_family = i;
            break;
        }
    }
    if (queue_family == UINT32_MAX) {
        mcsim_note("no queue family presents to the canvas");
        return 0;
    }

    // VK_KHR_portability_subset must be enabled where a device has it
    const char *dev_exts[2] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    uint32_t dev_ext_count = 1, avail_count = 0;
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &avail_count, NULL);
    VkExtensionProperties avail[256];
    if (avail_count > 256) {
        avail_count = 256;
    }
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &avail_count, avail);
    for (uint32_t i = 0; i < avail_count; i++) {
        if (strcmp(avail[i].extensionName, "VK_KHR_portability_subset") == 0) {
            dev_exts[dev_ext_count++] = "VK_KHR_portability_subset";
        }
    }
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = queue_family, .queueCount = 1, .pQueuePriorities = &priority };
    const VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .enabledExtensionCount = dev_ext_count,
        .ppEnabledExtensionNames = dev_exts,
    };
    CHECK(vkCreateDevice(gpu, &dci, NULL, &device));
#define LOAD_D(name) name = (PFN_##name)vkGetDeviceProcAddr(device, #name);
    VK_DEVICE_FUNCS(LOAD_D)
    vkGetDeviceQueue(device, queue_family, 0, &queue);

    if (!create_swapchain()) {
        return 0;
    }

    const VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = queue_family };
    CHECK(vkCreateCommandPool(device, &pci, NULL, &pool));
    const VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FRAMES };
    CHECK(vkAllocateCommandBuffers(device, &cai, cmd));
    const VkSemaphoreCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    const VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT };
    for (int i = 0; i < FRAMES; i++) {
        CHECK(vkCreateSemaphore(device, &sci, NULL, &acquired[i]));
        CHECK(vkCreateFence(device, &fci, NULL, &in_flight[i]));
    }
    for (int i = 0; i < MAX_IMAGES; i++) {
        CHECK(vkCreateSemaphore(device, &sci, NULL, &rendered[i]));
    }

    // A host-visible buffer for reading back one pixel per frame slot
    const VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4 * FRAMES, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    CHECK(vkCreateBuffer(device, &bci, NULL, &probe_buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, probe_buffer, &req);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mem.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
            type = i;
            break;
        }
    }
    const VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = type };
    CHECK(vkAllocateMemory(device, &mai, NULL, &probe_memory));
    CHECK(vkBindBufferMemory(device, probe_buffer, probe_memory, 0));
    CHECK(vkMapMemory(device, probe_memory, 0, VK_WHOLE_SIZE, 0, (void **)&probe_mapped));
    return 1;
}

static void barrier(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                    VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
{
    const VkImageMemoryBarrier b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src,
        .dstAccessMask = dst,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

// Returns 0 to stop, 1 for a frame drawn, 2 when the swapchain had to be recreated
static int frame(SDL_Window *window, uint32_t slot, float t)
{
    vkWaitForFences(device, 1, &in_flight[slot], VK_TRUE, UINT64_MAX);
    if (probe_pending[slot]) {
        const VkMappedMemoryRange range = { .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = probe_memory, .offset = 0, .size = VK_WHOLE_SIZE };
        vkInvalidateMappedMemoryRanges(device, 1, &range);
        const uint8_t *p = probe_mapped + 4 * slot;
        // stored as the swapchain format; report RGBA
        g_stats.probe = format == VK_FORMAT_B8G8R8A8_UNORM ? ((uint32_t)p[2] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 8 | p[3])
                                                           : ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]);
        probe_pending[slot] = 0;
    }

    uint32_t index = 0;
    VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired[slot], VK_NULL_HANDLE, &index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        vkDeviceWaitIdle(device);
        return create_swapchain() ? 2 : 0;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        mcsim_note("vkAcquireNextImageKHR: %d", (int)r);
        return 0;
    }
    vkResetFences(device, 1, &in_flight[slot]);

    VkCommandBuffer cb = cmd[slot];
    vkResetCommandBuffer(cb, 0);
    const VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &begin);
    barrier(cb, images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    // The colour follows the mouse and the typing, so input visibly reaches the frame
    const float tint = g_stats.texts ? 0.15f * (float)(g_stats.texts % 4) : 0.0f;
    const VkClearColorValue color = { .float32 = { 0.5f + 0.5f * g_stats.mouse_x, 0.5f + 0.5f * g_stats.mouse_y, 0.25f + tint + 0.1f * (t - (int)t), 1.0f } };
    const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    const double record_start = mcsim_now();
    for (int i = 0; i < extra_cmds; i++) {
        const VkViewport vp = { 0.f, 0.f, (float)extent.width, (float)extent.height, 0.f, 1.f };
        const VkRect2D sc = { { 0, 0 }, extent };
        if (i & 1) {
            vkCmdSetScissor(cb, 0, 1, &sc);
        } else {
            vkCmdSetViewport(cb, 0, 1, &vp);
        }
    }
    record_ms_total += (mcsim_now() - record_start) * 1000.0;
    if (can_copy && (g_stats.frames % 30) == 0) {
        barrier(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        const VkBufferImageCopy copy = {
            .bufferOffset = 4 * slot,
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
            .imageOffset = { (int32_t)extent.width / 2, (int32_t)extent.height / 2, 0 },
            .imageExtent = { 1, 1, 1 },
        };
        vkCmdCopyImageToBuffer(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, probe_buffer, 1, &copy);
        probe_pending[slot] = 1;
        barrier(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_READ_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    } else {
        barrier(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    }
    vkEndCommandBuffer(cb);

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &acquired[slot],
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cb,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &rendered[index],
    };
    if (vkQueueSubmit(queue, 1, &submit, in_flight[slot]) != VK_SUCCESS) {
        mcsim_note("vkQueueSubmit failed");
        return 0;
    }
    const VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &rendered[index],
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &index,
    };
    r = vkQueuePresentKHR(queue, &present);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
        vkDeviceWaitIdle(device);
        return create_swapchain() ? 2 : 0;
    }
    return 1;
}

void *mcsim_game_vulkan(void *arg)
{
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#document");
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_CANVAS_SELECTOR, "#canvas");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        mcsim_note("SDL_Init: %s", SDL_GetError());
        return NULL;
    }
    timer_event = SDL_RegisterEvents(1);
    SDL_Window *window = SDL_CreateWindow("mcsim (SDL3 + Vulkan)", 854, 480, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        mcsim_note("SDL_CreateWindow: %s", SDL_GetError());
        return NULL;
    }
    SDL_GetWindowSizeInPixels(window, &g_stats.width, &g_stats.height);
    SDL_GetWindowSize(window, &g_stats.win_width, &g_stats.win_height);
    if (!init_vulkan(window)) {
        return NULL;
    }
    SDL_StartTextInput(window);

    const double start = mcsim_now();
    double last_second = start;
    uint32_t frames_at_second = 0;
    uint32_t slot = 0;
    extra_cmds = arg ? ((const int *)arg)[0] : 0;
    busy_ms = arg ? ((const int *)arg)[1] : 0;
    printf("[mcsim] recording %d extra commands a frame\n", extra_cmds);
    for (;;) {
        const double frame_begin = mcsim_now();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            mcsim_sdl_handle_event(window, &e);
        }
        g_stats.relative = SDL_GetWindowRelativeMouseMode(window);
        const double busy_until = mcsim_now() + busy_ms / 1000.0;
        while (mcsim_now() < busy_until) {
        }
        const int r = frame(window, slot, (float)(mcsim_now() - start));
        if (!r) {
            return NULL;
        }
        if (r == 2) {
            ++g_stats.resizes;
            continue;
        }
        slot = (slot + 1) % FRAMES;
        ++g_stats.frames;
        frame_ms_total += (mcsim_now() - frame_begin) * 1000.0;
        ++timed_frames;

        const double now = mcsim_now();
        if (now - last_second >= 1.0) {
            g_stats.fps = (int)(g_stats.frames - frames_at_second);
            frames_at_second = g_stats.frames;
            last_second = now;
            printf("[mcsim] fps %d frames %u (presented %u) probe %08x, swapchain %ux%u, %d extra cmds: record %.3f ms, frame %.3f ms\n",
                   g_stats.fps, g_stats.frames, SDL_Emscripten_GetFrameCount(), g_stats.probe, extent.width, extent.height, extra_cmds,
                   timed_frames ? record_ms_total / timed_frames : 0.0, timed_frames ? frame_ms_total / timed_frames : 0.0);
            snprintf(g_stats.perf, sizeof(g_stats.perf), "vk: %d extra cmds, %.0f ms busy, record %.3f ms/frame, frame %.3f ms", extra_cmds, busy_ms,
                     timed_frames ? record_ms_total / timed_frames : 0.0, timed_frames ? frame_ms_total / timed_frames : 0.0);
            record_ms_total = frame_ms_total = 0.0;
            timed_frames = 0;
        }
    }
    return NULL;
}
