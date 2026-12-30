/* texel_corner_test.c - no pixel on a tile's edge reads the texel past the tile.
 *
 * Draws 2 by 2 tiles round a pixel centre, turned and mirrored at random, on
 * whole pixels (every edge meets pixel centres) and with every corner anywhere,
 * at view depths alike, slanted and steep, from 2 to 9000 pixels a tile. One pass
 * interpolates the coordinate in each form (texel_corner.vert) and marks the
 * forms whose texel, through psx_texel.glsl's op_texel, lies outside the tile.
 * The two shipped forms, the ground's step (psx_texel_inset.glsl) and the packed
 * faces' (nr_uv_corners.h), stay within a bound for each placement. So does a
 * packed coordinate that is constant over the tile, on a whole number or 1.5/256
 * under one, its texel taken through op_texel and without it, as a mod's
 * ivec2(op_uv()) takes it. Six faults exceed a bound on a software renderer: the
 * corners unmoved, moved half as far, moved outwards, a constant-axis bound of
 * 1/256, and the constant coordinate unmoved or moved off a whole number too.
 *
 * The presentation golden shows such a pixel only where a row's camera lines an
 * edge up with a pixel column, and names no cause.
 *
 * Usage: texel_corner_test VERT.spv FRAG.spv [CARD]. Exit 77 without a device. */
#include "nr_uv_corners.h"
#include "volk.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 256, H = 224, VERTS = 24, SKIP = 77 };
enum { SHIPPED, PACKED, CONSTANT, UNMOVED, HALF, OUTWARDS, WIDE, CONSTANT_UNMOVED, CONSTANT_ALWAYS, FORMS };
static const char *const k_form[FORMS] = { "shipped, ground", "shipped, packed faces", "shipped, constant axis",
                                           "corners unmoved", "half the step", "outwards", "bound 1/256",
                                           "constant axis unmoved", "constant always moved" };

/* One corner as texel_corner.vert reads it. */
typedef struct {
    float    pos[4], uv[2], packed[2], constant[3];   /* constant: moved by nr_uv_axis, as it was, always moved */
    uint32_t low[2];
} corner_t;

/* What the test draws with. */
typedef struct {
    VkPhysicalDevice phys;
    VkDevice         dev;
    VkQueue          queue;
    VkCommandBuffer  cmd;
    VkBuffer         vb, rb;
    corner_t        *corners;
    uint32_t        *bits;
    bool             software;
} rig_t;

/** @brief Return the next number of a fixed sequence. */
static uint32_t rnd(void)
{
    static uint32_t s = 12345u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

/** @brief End the test when a Vulkan call failed. */
static void ok(VkResult r, const char *what)
{
    if (r == VK_SUCCESS) return;
    fprintf(stderr, "texel_corner_test: %s: %d\n", what, (int)r);
    exit(1);
}

/** @brief Find a memory type among bits that has the wanted properties. */
static uint32_t memory_type(const rig_t *R, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties m;
    vkGetPhysicalDeviceMemoryProperties(R->phys, &m);
    for (uint32_t i = 0; i < m.memoryTypeCount; i++)
        if ((bits >> i & 1u) && (m.memoryTypes[i].propertyFlags & want) == want) return i;
    fprintf(stderr, "texel_corner_test: no memory type\n");
    exit(1);
}

/** @brief Create a mapped buffer. */
static VkBuffer buffer(const rig_t *R, VkDeviceSize size, VkBufferUsageFlags use, void **map)
{
    const VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = use };
    VkBuffer b;
    ok(vkCreateBuffer(R->dev, &ci, NULL, &b), "buffer");
    VkMemoryRequirements rq;
    vkGetBufferMemoryRequirements(R->dev, b, &rq);
    const VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size,
        .memoryTypeIndex = memory_type(R, rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory mem;
    ok(vkAllocateMemory(R->dev, &ai, NULL, &mem), "buffer memory");
    ok(vkBindBufferMemory(R->dev, b, mem, 0), "bind buffer");
    ok(vkMapMemory(R->dev, mem, 0, VK_WHOLE_SIZE, 0, map), "map");
    return b;
}

/** @brief Create the shader module of a SPIR-V file. */
static VkShaderModule module(const rig_t *R, const char *path)
{
    static uint32_t words[1 << 16];
    FILE *f = fopen(path, "rb");
    const size_t n = f ? fread(words, 1, sizeof words, f) : 0;
    if (f) fclose(f);
    if (n < 20) { fprintf(stderr, "texel_corner_test: cannot read %s\n", path); exit(1); }
    const VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                          .codeSize = n, .pCode = words };
    VkShaderModule m;
    ok(vkCreateShaderModule(R->dev, &ci, NULL, &m), path);
    return m;
}

/** @brief Open card number want, with dynamic rendering.
 * @return false when there is none. */
static bool device_open(rig_t *R, uint32_t want)
{
    if (volkInitialize() != VK_SUCCESS) return false;
    const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 };
    const VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) return false;
    volkLoadInstance(inst);
    VkPhysicalDevice all[8];
    uint32_t n = 8;
    vkEnumeratePhysicalDevices(inst, &n, all);
    if (want >= n) return false;
    R->phys = all[want];
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(R->phys, &p);
    if (p.apiVersion < VK_API_VERSION_1_3) return false;
    R->software = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    printf("texel_corner_test: %s\n", p.deviceName);
    const float prio = 1.0f;
    const VkDeviceQueueCreateInfo q = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
                                        .pQueuePriorities = &prio };
    VkPhysicalDeviceVulkan13Features f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                           .dynamicRendering = VK_TRUE };
    const VkDeviceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f,
                                    .queueCreateInfoCount = 1, .pQueueCreateInfos = &q };
    if (vkCreateDevice(R->phys, &ci, NULL, &R->dev) != VK_SUCCESS) return false;
    volkLoadDevice(R->dev);
    vkGetDeviceQueue(R->dev, 0, 0, &R->queue);
    return true;
}

/** @brief Create the pipeline: the tiles into one unsigned target, no blend, no depth, no cull. */
static VkPipeline pipeline(const rig_t *R, const char *vert, const char *frag, VkFormat fmt)
{
    const VkPipelineLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout layout;
    ok(vkCreatePipelineLayout(R->dev, &lci, NULL, &layout), "layout");
    const VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
          .module = module(R, vert), .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = module(R, frag), .pName = "main" } };
    const VkVertexInputBindingDescription bind = { 0, sizeof(corner_t), VK_VERTEX_INPUT_RATE_VERTEX };
    const VkVertexInputAttributeDescription at[5] = {
        { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(corner_t, pos) },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(corner_t, uv) },
        { 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(corner_t, packed) },
        { 3, 0, VK_FORMAT_R32G32_UINT, offsetof(corner_t, low) },
        { 4, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(corner_t, constant) } };
    const VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &bind, .vertexAttributeDescriptionCount = 5, .pVertexAttributeDescriptions = at };
    const VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    /* Turned over, as the game's. */
    const VkViewport vp = { 0.0f, H, W, -(float)H, 0.0f, 1.0f };
    const VkRect2D sc = { { 0, 0 }, { W, H } };
    const VkPipelineViewportStateCreateInfo vs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    const VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.0f };
    const VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    const VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = VK_COLOR_COMPONENT_R_BIT };
    const VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
    const VkPipelineRenderingCreateInfo rc = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt };
    const VkGraphicsPipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rc,
        .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vs,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout };
    VkPipeline p;
    ok(vkCreateGraphicsPipelines(R->dev, VK_NULL_HANDLE, 1, &ci, NULL, &p), "pipeline");
    return p;
}

/** @brief Create the target image and its view. */
static VkImage target(const rig_t *R, VkFormat fmt, VkImageView *view)
{
    const VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = fmt, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
    VkImage im;
    ok(vkCreateImage(R->dev, &ci, NULL, &im), "image");
    VkMemoryRequirements rq;
    vkGetImageMemoryRequirements(R->dev, im, &rq);
    const VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size,
        .memoryTypeIndex = memory_type(R, rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory mem;
    ok(vkAllocateMemory(R->dev, &ai, NULL, &mem), "image memory");
    ok(vkBindImageMemory(R->dev, im, mem, 0), "bind image");
    const VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    ok(vkCreateImageView(R->dev, &vci, NULL, view), "view");
    return im;
}

/** @brief Record the one command buffer every case submits: clear, draw, copy the bits out. */
static void record(rig_t *R, VkPipeline pipe, VkImage im, VkImageView view)
{
    const VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandPool pool;
    ok(vkCreateCommandPool(R->dev, &pci, NULL, &pool), "pool");
    const VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .commandBufferCount = 1 };
    ok(vkAllocateCommandBuffers(R->dev, &ai, &R->cmd), "command buffer");
    const VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    ok(vkBeginCommandBuffer(R->cmd, &bi), "begin");
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = im,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(R->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                         0, NULL, 0, NULL, 1, &b);
    const VkRenderingAttachmentInfo at = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
    const VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } },
        .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &at };
    vkCmdBeginRendering(R->cmd, &ri);
    vkCmdBindPipeline(R->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(R->cmd, 0, 1, &R->vb, &zero);
    vkCmdDraw(R->cmd, VERTS, 1, 0, 0);
    vkCmdEndRendering(R->cmd);
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(R->cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &b);
    const VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                   .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(R->cmd, im, VK_IMAGE_LAYOUT_GENERAL, R->rb, 1, &cp);
    const VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(R->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    ok(vkEndCommandBuffer(R->cmd), "end");
}

/** @brief Write one tile's two triangles, turned and mirrored at random.
 * @param v Receives six corners.
 * @param node The 3 by 3 grid nodes, each x and y in pixels and the view depth.
 * @param first The tile's lowest node. */
static void tile(corner_t *v, double node[9][3], int first)
{
    static const int I[6] = { 0, 1, 1, 0, 1, 0 }, J[6] = { 0, 0, 1, 0, 1, 1 };
    const uint32_t lu = rnd() % 8u * 32u, lv = rnd() % 8u * 32u, turn = rnd() % 8u;
    for (int t = 0; t < 6; t++) {
        const double *n = node[first + J[t] * 3 + I[t]];
        int u = I[t] ^ (int)(turn & 1u), w = J[t] ^ (int)(turn >> 1 & 1u);
        if (turn & 4u) { const int s = u; u = w; w = s; }
        v[t] = (corner_t){ .pos = { (float)(n[0] / W * 2.0 - 1.0), (float)(1.0 - n[1] / H * 2.0), 0.0f, (float)n[2] },
                           .uv = { (float)(lu + 31u * (uint32_t)u), (float)(lv + 31u * (uint32_t)w) },
                           .low = { lu, lv } };
    }
    for (int t = 0; t < 6; t += 3)
        nr_uv_face(v[t].uv, v[t + 1].uv, v[t + 2].uv, v[t].packed, v[t + 1].packed, v[t + 2].packed);
    /* Any texel of the page's 256; under half of the turns 1.5/256 short of the next. */
    const float c = (float)(lu + lv / 8u) + (turn & 1u ? 254.5f / 256.0f : 0.0f);
    float o[3];
    nr_uv_axis(c, c, c, o);
    for (int t = 0; t < 6; t++) { v[t].constant[0] = o[0]; v[t].constant[1] = c; v[t].constant[2] = c + NR_UV_SNAP; }
}

/** @brief Place the nine nodes of a case's 2 by 2 tiles.
 * @param node Receives them.
 * @param dir The edges' direction in whole pixels; the other edge stands upright on it.
 * @param size Tile size in steps of dir.
 * @param depth 0 one depth, 1 steep (200 to 20200), 2 slanted (3000 to 6000).
 * @param anywhere Every node off the pixel grid by up to half a pixel. */
static void place(double node[9][3], const int dir[2], int size, int depth, bool anywhere)
{
    const double cx = W / 2 + (int)(rnd() % 40u) - 20 + 0.5, cy = H / 2 + (int)(rnd() % 40u) - 20 + 0.5;
    for (int k = 0; k < 9; k++) {
        const int i = k % 3 - 1, j = k / 3 - 1;
        const double jx = (rnd() % 65536u) / 65536.0 - 0.5, jy = (rnd() % 65536u) / 65536.0 - 0.5;
        const uint32_t d = rnd();
        node[k][0] = cx + i * size * dir[0] - j * size * dir[1] + (anywhere ? jx : 0.0);
        node[k][1] = cy + i * size * dir[1] + j * size * dir[0] + (anywhere ? jy : 0.0);
        node[k][2] = depth == 0 ? 4000.0 : depth == 1 ? 200.0 + d % 20000u : 3000.0 + d % 3000u;
    }
}

/** @brief Draw one case and add its marked pixels to the counts.
 * @return The pixels the tiles cover. */
static long draw(rig_t *R, long bad[FORMS])
{
    const VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &R->cmd };
    ok(vkQueueSubmit(R->queue, 1, &si, VK_NULL_HANDLE), "submit");
    ok(vkQueueWaitIdle(R->queue), "wait");
    long n = 0;
    for (int p = 0; p < W * H; p++) {
        const uint32_t b = R->bits[p];
        n += b != 0u;
        for (int f = 0; f < FORMS; f++) bad[f] += b >> f & 1u;
    }
    return n;
}

/** @brief Draw every case of one placement.
 * @return The pixels covered. */
static long sweep(rig_t *R, bool anywhere, long bad[FORMS])
{
    static const int dirs[][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 }, { 1, 1 }, { -1, 1 },
                                   { 2, 1 }, { 1, 2 }, { -1, 2 }, { 3, 1 }, { -1, 3 } };
    static const int sizes[] = { 2, 4, 7, 13, 26, 50, 99, 190, 400, 900, 1800, 3600, 6000, 9000 };
    enum { DIRS = sizeof dirs / sizeof dirs[0], SIZES = sizeof sizes / sizeof sizes[0] };
    long covered = 0;
    for (int k = 0; k < DIRS * SIZES * 3; k++) {
        double node[9][3];
        place(node, dirs[k % DIRS], sizes[k / DIRS % SIZES], k / (DIRS * SIZES), anywhere);
        for (int t = 0; t < 4; t++) tile(R->corners + 6 * t, node, (t >> 1) * 3 + (t & 1));
        covered += draw(R, bad);
    }
    return covered;
}

/** @brief Return the bits of a float. */
static uint32_t float_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

/** @brief Return the coordinates of ten million triangles that nr_uv_face moves to other bits than nr_uv_axis. */
static long face_unlike_axis(void)
{
    long n = 0;
    for (int i = 0; i < 10000000; i++) {
        float p[3][2], o[3][2], ax[2][3];
        const uint32_t kind = rnd();
        for (int k = 0; k < 6; k++) {
            /* A whole number, one of a small span, one between texels, or the first corner's. */
            const uint32_t r = rnd(), how = kind >> (3 * k) & 7u;
            p[k / 2][k % 2] = how < 4u ? (float)(r % 256u) : how < 6u ? (float)(r % 3u + 30u)
                              : how == 6u || k < 2 ? (float)(r % 1048576u) / 4096.0f : p[0][k % 2];
        }
        nr_uv_face(p[0], p[1], p[2], o[0], o[1], o[2]);
        for (int a = 0; a < 2; a++) nr_uv_axis(p[0][a], p[1][a], p[2][a], ax[a]);
        for (int k = 0; k < 6; k++) n += float_bits(o[k / 2][k % 2]) != float_bits(ax[k % 2][k / 2]);
    }
    return n;
}

/* Pixels outside the tile a shipped form may leave, on whole pixels and anywhere.
 * llvmpipe leaves 150 and 13, on steep tiles, whose coordinate it interpolates
 * with a larger error. An RTX 4090 leaves 1 and 0, AMD's RDNA 2 and Intel's Xe2
 * none. Both bounds are needed: half the step leaves 320 and 23, so the second
 * alone lets it pass and the first catches it, and a step that harms only tiles
 * off whole pixels shows in the second alone. */
static const long k_bound[2] = { 225, 26 };

/** @brief Judge the forms: the shipped ones within both bounds, and on a software renderer each fault over one.
 * @return The failures. */
static int judge(long bad[2][FORMS], bool software)
{
    int fails = 0;
    for (int f = 0; f < FORMS; f++) {
        const bool within = bad[0][f] <= k_bound[0] && bad[1][f] <= k_bound[1], shipped = f <= CONSTANT;
        const bool fail = shipped ? !within : software && within;
        printf("  %-22s whole pixels %6ld, anywhere %6ld%s\n", k_form[f], bad[0][f], bad[1][f],
               !fail ? "" : shipped ? "  FAIL: over the bound" : "  FAIL: a fault this test must see");
        fails += fail;
    }
    return fails;
}

/** @brief Run both placements and judge them. */
int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: texel_corner_test VERT.spv FRAG.spv [CARD]\n"); return 64; }
    rig_t R = { 0 };
    if (!device_open(&R, argc > 3 ? (uint32_t)atoi(argv[3]) : 0u)) { puts("texel_corner_test: SKIP: no Vulkan 1.3 device"); return SKIP; }
    const VkFormat fmt = VK_FORMAT_R32_UINT;
    void *map;
    R.vb = buffer(&R, sizeof(corner_t) * VERTS, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &map);
    R.corners = map;
    R.rb = buffer(&R, sizeof(uint32_t) * W * H, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &map);
    R.bits = map;
    VkImageView view;
    const VkImage im = target(&R, fmt, &view);
    record(&R, pipeline(&R, argv[1], argv[2], fmt), im, view);
    long bad[2][FORMS] = { { 0 } };
    const long whole = sweep(&R, false, bad[0]), any = sweep(&R, true, bad[1]);
    if (whole < 1000000 || any < 1000000) { puts("texel_corner_test: VACUOUS: too few pixels"); return 1; }
    printf("  %ld and %ld pixels, bounds %ld and %ld\n", whole, any, k_bound[0], k_bound[1]);
    const long unlike = face_unlike_axis();
    printf("  %ld of 60000000 coordinates unlike nr_uv_axis'%s\n", unlike, unlike ? "  FAIL" : "");
    const int fails = judge(bad, R.software) + (unlike != 0);
    printf("texel_corner_test: %s\n", fails ? "FAIL" : "PASS");
    return fails != 0;
}
