/* Vertex and index buffers that live on the GPU.
 *
 * What it does: a D3D9 vertex or index buffer that is not D3DUSAGE_DYNAMIC gets its own Vulkan buffer (host-visible,
 * coherent: the copy happens once, at its first draw and when the game changes it with Lock/Unlock), instead of being
 * copied into the per-frame upload ring at every draw. A buffer the game keeps changing (more than 4 times) is
 * treated as dynamic from then on and goes through the ring like before. A replaced Vulkan buffer is destroyed once
 * the frames that may still use it are done.
 * What it does not do: device-local memory with a staging copy (host-visible is what phones have anyway).
 */
#include <stdlib.h>
#include <string.h>

#include "vk_int.h"

typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *map; uint32_t size, version, changes; int dynamic; } GpuBuf;
typedef struct { VkBuffer buf; VkDeviceMemory mem; uint32_t frame; } Dead;
static Dead dead[256];
static int ndead;
static uint64_t uploaded_bytes;

static void bury(GpuBuf *g) {
    if (ndead == 256) {                                         /* full: wait for the GPU and free everything */
        vkDeviceWaitIdle(vk.dev);
        for (int i = 0; i < ndead; i++) { vkDestroyBuffer(vk.dev, dead[i].buf, NULL); vkFreeMemory(vk.dev, dead[i].mem, NULL); }
        ndead = 0;
    }
    dead[ndead++] = (Dead){g->buf, g->mem, vk.frame};
    g->buf = VK_NULL_HANDLE; g->mem = VK_NULL_HANDLE; g->map = NULL;
}

void vk_buf_frame(void);
void vk_buf_frame(void) {                                       /* at each frame start: free what is no longer in use */
    int k = 0;
    for (int i = 0; i < ndead; i++) {
        if (vk.frame >= dead[i].frame + FRAMES + 1) { vkDestroyBuffer(vk.dev, dead[i].buf, NULL); vkFreeMemory(vk.dev, dead[i].mem, NULL); }
        else dead[k++] = dead[i];
    }
    ndead = k;
}

/* The Vulkan buffer holding this D3D buffer's current contents, or VK_NULL_HANDLE if it should go through the ring. */
VkBuffer vk_buf_get(D3DObj *o);
VkBuffer vk_buf_get(D3DObj *o) {
    if (!o || (o->usage & 0x200u) || !o->width || getenv("USF_NO_GPU_VB")) return VK_NULL_HANDLE;   /* D3DUSAGE_DYNAMIC */
    GpuBuf *g = o->gpu;
    if (!g) g = o->gpu = calloc(1, sizeof *g);
    if (g->dynamic) return VK_NULL_HANDLE;
    if (g->buf && g->version == o->version) return g->buf;
    if (g->buf) {                                               /* changed since the upload */
        if (++g->changes > 4) { g->dynamic = 1; bury(g); return VK_NULL_HANDLE; }
        bury(g);
    }
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = (o->width + 15u) & ~15u;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    VKC(vkCreateBuffer(vk.dev, &bci, NULL, &g->buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(vk.dev, g->buf, &req);
    void *map;
    g->mem = vk_alloc(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &map);
    VKC(vkBindBufferMemory(vk.dev, g->buf, g->mem, 0));
    g->map = map;
    memcpy(g->map, HOST(o->mem[0][0]), o->width);
    g->size = o->width;
    g->version = o->version;
    uploaded_bytes += o->width;
    return g->buf;
}
