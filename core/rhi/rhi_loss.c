/* rhi_loss.c - see rhi_loss.h. */
#include "rhi_loss.h"

#include "rhi_gpu_audit.h" /* must follow volk.h: redirects the vk* globals */
#include "rhi_loss_read.h"
#include "../include/openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOSS_LOG(...) fprintf(stderr, "[rhi/vk] loss: " __VA_ARGS__)

#define DEVICE_FAULT_EXT "VK_EXT_device_fault"
/* Buffers and images recorded, freed ones included. Once that many are held
 * each new one searches them all for the range freed longest ago, about 40 us
 * beside the allocation it follows: a run gets there after thousands of
 * allocations, and a longer list would only move the point. */
#define LOSS_RANGES      16384u

/* VK_EXT_device_fault, as the registry defines it. */
#define ST_FAULT_FEATURES ((VkStructureType)1000341000)
#define ST_FAULT_COUNTS   ((VkStructureType)1000341001)
#define ST_FAULT_INFO     ((VkStructureType)1000341002)
#define FAULT_LIST_MAX    16u
typedef struct {
    VkStructureType sType;
    void           *pNext;
    uint32_t        addresses, vendors;
    VkDeviceSize    binary;
} fault_counts;
typedef struct {
    int32_t         type;        /* VkDeviceFaultAddressTypeEXT */
    VkDeviceAddress address;
    VkDeviceSize    precision;   /* power of two: the address is exact to this many bytes */
} fault_address;
typedef struct {
    char     description[VK_MAX_DESCRIPTION_SIZE];
    uint64_t code, data;
} fault_vendor;
typedef struct {
    VkStructureType sType;
    void           *pNext;
    char            description[VK_MAX_DESCRIPTION_SIZE];
    fault_address  *addresses;
    fault_vendor   *vendors;
    void           *binary;
} fault_info;
typedef VkResult (VKAPI_PTR *fault_fn)(VkDevice, fault_counts *, fault_info *);

#define SLOT_WORDS (RHI_LOSS_ZONES * 2u)   /* the marks of one slot: a begin and an end per zone */

struct rhi_loss_kept {
    rhi_loss_slot rec;           /* its zone labels point into name */
    uint32_t      slot;
    char          name[RHI_LOSS_ZONES][RHI_LOSS_NAME];
    bool          landed[RHI_LOSS_ZONES * 2];
};

/* Held for list updates and searches only, never across a driver call, so a
 * report cannot wait on a thread the dead device holds. */
static const op_lock_cap_t s_book_lock;
struct rhi_loss_book {
    SDL_Mutex      *mx;
    rhi_loss_ranges r OP_GUARDED_BY_CAP(s_book_lock);
    bool            type_noted OP_GUARDED_BY_CAP(s_book_lock);   /* an image without an address was logged */
};

/** @brief Take the address ranges' lock.
 * @param b The ranges. */
static void book_lock(rhi_loss_book *b) OP_ACQUIRE_CAP(s_book_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    SDL_LockMutex(b->mx);
}

/** @brief Release the address ranges' lock.
 * @param b The ranges. */
static void book_unlock(rhi_loss_book *b) OP_RELEASE_CAP(s_book_lock) OP_NO_THREAD_SAFETY_ANALYSIS
{
    SDL_UnlockMutex(b->mx);
}

/** @brief Return whether an extension list holds a name.
 * @param avail The list, or NULL when it could not be read.
 * @param n Its length.
 * @param name Extension name.
 * @return true when listed. */
static bool listed(const VkExtensionProperties *avail, uint32_t n, const char *name)
{
    for (uint32_t i = 0; avail && i < n; i++)
        if (!strcmp(avail[i].extensionName, name)) return true;
    return false;
}

/** @brief Query the two features the fault records need.
 * @param phys Physical device that lists VK_EXT_device_fault.
 * @param version Its Vulkan version.
 * @param address Receives bufferDeviceAddress, false below Vulkan 1.2, where its entry point is an extension's.
 * @return deviceFault; false below Vulkan 1.1. */
static bool fault_features(VkPhysicalDevice phys, uint32_t version, bool *address)
{
    *address = false;
    if (version < VK_API_VERSION_1_1) return false;
    rhi_loss_fault_features f = { .sType = ST_FAULT_FEATURES };
    f.address.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
    if (version >= VK_API_VERSION_1_2) f.pNext = &f.address;
    VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f };
    vkGetPhysicalDeviceFeatures2(phys, &f2);
    *address = f.address.bufferDeviceAddress == VK_TRUE;
    return f.deviceFault == VK_TRUE;
}

uint32_t rhi_loss_exts(rhi_loss *l, VkPhysicalDevice phys, const VkExtensionProperties *avail,
                       uint32_t n, const char *mode, const char **out)
{
    memset(l, 0, sizeof *l);
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(phys, &p);
    const bool off = mode && *mode ? *mode == '0' : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    bool address = false;
    const bool marker = listed(avail, n, VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    l->has_fault = !off && listed(avail, n, DEVICE_FAULT_EXT) && fault_features(phys, p.apiVersion, &address);
    l->has_marker = marker && l->has_fault;
    l->ranges = l->has_fault && address;
    uint32_t k = 0;
    if (l->has_marker) out[k++] = VK_AMD_BUFFER_MARKER_EXTENSION_NAME;
    if (l->has_fault) out[k++] = DEVICE_FAULT_EXT;
    LOSS_LOG("buffer_marker=%s device_fault=%s ranges=%s\n",
             l->has_marker ? "enabled" : off ? "declined" : marker ? "unused without device_fault" : "absent",
             l->has_fault ? "enabled" : off ? "declined" : "absent", l->ranges ? "on" : "off");
    return k;
}

void rhi_loss_decline(rhi_loss *l)
{
    l->has_marker = l->has_fault = l->ranges = false;
}

const void *rhi_loss_features(const rhi_loss *l, rhi_loss_fault_features *f, const void *next)
{
    if (l->ranges) {
        f->address = (VkPhysicalDeviceBufferDeviceAddressFeatures){
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES, .pNext = (void *)next,
            .bufferDeviceAddress = VK_TRUE };
        next = &f->address;
    }
    if (!l->has_fault) return next;
    f->sType = ST_FAULT_FEATURES;
    f->pNext = (void *)next;
    f->deviceFault = VK_TRUE;
    f->deviceFaultVendorBinary = VK_FALSE;
    return f;
}

/** @brief Pick a host-visible coherent memory type, host-cached and outside device memory where one exists.
 *
 * The marks are read by the CPU after the device is gone, so system memory
 * is preferred, and a discrete device's own memory is refused: a card that
 * has left the bus no longer answers a read of it.
 * @param phys Physical device.
 * @param bits Types the buffer accepts.
 * @return The type index, or UINT32_MAX. */
static uint32_t mark_memtype(VkPhysicalDevice phys, uint32_t bits)
{
    const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(phys, &p);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    uint32_t best = UINT32_MAX;
    int best_score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1 : -1;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        const VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        if (!(bits & (1u << i)) || (f & need) != need) continue;
        const int score = ((f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? 0 : 2) +
                          ((f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? 1 : 0);
        if (score > best_score) { best_score = score; best = i; }
    }
    return best;
}

/** @brief Create, bind and map the zeroed mark buffer.
 * @param l Record; buf, mem and map are written.
 * @param phys Physical device.
 * @return true when the buffer is mapped. */
static bool marks_make(rhi_loss *l, VkPhysicalDevice phys)
{
    const VkDeviceSize bytes = sizeof(uint32_t) * SLOT_WORDS * RHI_LOSS_SLOTS;
    const VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(l->device, &bi, NULL, &l->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(l->device, l->buf, &mr);
    const VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = mark_memtype(phys, mr.memoryTypeBits) };
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(l->device, &mai, NULL, &l->mem) != VK_SUCCESS) return false;
    void *p = NULL;
    if (vkBindBufferMemory(l->device, l->buf, l->mem, 0) != VK_SUCCESS ||
        vkMapMemory(l->device, l->mem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) return false;
    memset(p, 0, (size_t)bytes);
    l->map = p;
    return true;
}

/** @brief Free the mark buffer and its memory.
 * @param l Record. */
static void marks_free(rhi_loss *l)
{
    if (l->buf) vkDestroyBuffer(l->device, l->buf, NULL);
    if (l->mem) vkFreeMemory(l->device, l->mem, NULL);
    l->buf = VK_NULL_HANDLE;
    l->mem = VK_NULL_HANDLE;
    l->map = NULL;
}

/** @brief Allocate the empty record of address ranges.
 * @return It, or NULL when out of memory. */
static rhi_loss_book *book_make(void)
{
    rhi_loss_book *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->mx = SDL_CreateMutex();
    book_lock(b);
    b->r.e = calloc(LOSS_RANGES, sizeof *b->r.e);
    b->r.cap = b->r.e ? LOSS_RANGES : 0;
    book_unlock(b);
    return b;
}

void rhi_loss_open(rhi_loss *l, VkPhysicalDevice phys, VkDevice device)
{
    l->device = device;
    if (l->has_fault) l->fault_info = vkGetDeviceProcAddr(device, "vkGetDeviceFaultInfoEXT");
    l->ranges = l->ranges && vkGetBufferDeviceAddress && (l->book = book_make()) != NULL;
    if (!l->has_marker || (vkCmdWriteBufferMarkerAMD && marks_make(l, phys))) return;
    LOSS_LOG("mark buffer creation failed; zone timestamps stand in\n");
    marks_free(l);
    l->has_marker = false;
}

/** @brief Free a kept recording.
 * @param l Record; does nothing when none is kept. */
static void kept_drop(rhi_loss *l)
{
    free(l->kept);
    l->kept = NULL;
}

void rhi_loss_close(rhi_loss *l)
{
    marks_free(l);
    kept_drop(l);
    l->ranges = false;
    rhi_loss_book *b = l->book;
    l->book = NULL;
    if (!b) return;
    book_lock(b);
    free(b->r.e);
    book_unlock(b);
    SDL_DestroyMutex(b->mx);
    free(b);
}

VkBufferUsageFlags rhi_loss_buf_usage(const rhi_loss *l)
{
    return l->ranges ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0;
}

const void *rhi_loss_buf_alloc(const rhi_loss *l, VkMemoryAllocateFlagsInfo *f)
{
    if (!l->ranges) return NULL;
    *f = (VkMemoryAllocateFlagsInfo){ .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                                      .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT };
    return f;
}

/** @brief Record a live range under the lock.
 * @param l Record that holds ranges.
 * @param buf A bound buffer over the range, made with rhi_loss_buf_usage.
 * @param e The range; its address is read here. */
static void range_made(rhi_loss *l, VkBuffer buf, rhi_loss_range e)
{
    const VkBufferDeviceAddressInfo ai = { .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buf };
    e.address = vkGetBufferDeviceAddress(l->device, &ai);
    book_lock(l->book);
    rhi_loss_range_add(&l->book->r, &e, atomic_load_explicit(&l->serial, memory_order_relaxed));
    book_unlock(l->book);
}

/** @brief Mark a range freed under the lock.
 * @param l Record.
 * @param handle The buffer or memory.
 * @param image true for an image's memory. */
static void range_gone(rhi_loss *l, uint64_t handle, bool image)
{
    if (!l->ranges) return;
    book_lock(l->book);
    rhi_loss_range_gone(&l->book->r, handle, image, atomic_load_explicit(&l->serial, memory_order_relaxed));
    book_unlock(l->book);
}

void rhi_loss_buf_made(rhi_loss *l, VkBuffer buf, VkDeviceSize size, const char *what)
{
    if (l->ranges) range_made(l, buf, (rhi_loss_range){ .handle = (uint64_t)buf, .size = size, .what = what });
}

void rhi_loss_buf_gone(rhi_loss *l, VkBuffer buf) { range_gone(l, (uint64_t)buf, false); }

void rhi_loss_image_made(rhi_loss *l, VkDeviceMemory mem, const VkMemoryAllocateInfo *mai,
                         const char *what, uint32_t w, uint32_t h)
{
    if (!l->ranges) return;
    const VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = mai->allocationSize,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VkBuffer b;
    if (vkCreateBuffer(l->device, &bi, NULL, &b) != VK_SUCCESS) return;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(l->device, b, &mr);
    if ((mr.memoryTypeBits & (1u << mai->memoryTypeIndex)) && mr.size <= mai->allocationSize &&
        vkBindBufferMemory(l->device, b, mem, 0) == VK_SUCCESS) {
        range_made(l, b, (rhi_loss_range){ .handle = (uint64_t)mem, .size = mai->allocationSize, .what = what,
                                           .w = w, .h = h });
    } else {
        book_lock(l->book);
        const bool noted = l->book->type_noted;
        l->book->type_noted = true;
        book_unlock(l->book);
        if (!noted) LOSS_LOG("image memory type %u takes no buffer: its images have no recorded address\n",
                             mai->memoryTypeIndex);
    }
    vkDestroyBuffer(l->device, b, NULL);
}

void rhi_loss_image_gone(rhi_loss *l, VkDeviceMemory mem) { range_gone(l, (uint64_t)mem, true); }

/** @brief Return a slot's words in the mapped mark buffer.
 * @param l Record with the marks on.
 * @param slot Submission slot.
 * @return Its SLOT_WORDS words. */
static const volatile uint32_t *slot_words(const rhi_loss *l, uint32_t slot)
{
    return l->map + (size_t)slot * SLOT_WORDS;
}

/** @brief Read which timestamps of a recording the GPU wrote.
 * @param l Record.
 * @param s The recording.
 * @param slot Its frame slot.
 * @param q Value and availability of each of its queries.
 * @param landed Receives begin and end of each zone, interleaved. */
static void stamps_landed(const rhi_loss *l, const rhi_loss_slot *s, uint32_t slot, const uint64_t (*q)[2],
                          bool *landed)
{
    rhi_loss_landed_stamps(q, (uint32_t)s->zone_n * 2u, l->stamp[slot], l->stamp_n[slot], landed);
}

/** @brief Read a slot's timestamps with their availability, without waiting for one.
 * @param device Device.
 * @param qp The slot's pool.
 * @param n Queries wanted, nonzero.
 * @param q Receives them.
 * @return VK_SUCCESS or VK_NOT_READY when @p q was filled. */
static VkResult stamps_get(VkDevice device, VkQueryPool qp, uint32_t n, uint64_t (*q)[2])
{
    memset(q, 0, sizeof *q * n);
    return vkGetQueryPoolResults(device, qp, 0, n, sizeof *q * n, q, sizeof *q,
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
}

void rhi_loss_harvested(rhi_loss *l, uint32_t slot, const uint64_t *ts, uint32_t n)
{
    if (slot >= RHI_LOSS_FRAMES || n > RHI_LOSS_ZONES * 2) return;
    l->unread[slot] = !ts;
    if (!ts) return;
    memcpy(l->stamp[slot], ts, sizeof *ts * n);
    l->stamp_n[slot] = n;
}

/** @brief Read a retired recording's landed marks, when anything says one is missing.
 * @param l Record.
 * @param slot Submission slot.
 * @param qp Its timestamp pool, or VK_NULL_HANDLE.
 * @param landed Receives begin and end of each zone, interleaved.
 * @return false when the recording completed, or nothing can tell. */
static bool retired_incomplete(const rhi_loss *l, uint32_t slot, VkQueryPool qp, bool *landed)
{
    const rhi_loss_slot *s = &l->slot[slot];
    const uint32_t n = (uint32_t)s->zone_n * 2u;
    if (l->map) {
        rhi_loss_landed_words(slot_words(l, slot), s->serial, n, landed);
    } else {
        if (!qp || !n || slot >= RHI_LOSS_FRAMES || !l->unread[slot]) return false;
        uint64_t q[RHI_LOSS_ZONES * 2][2];
        const VkResult r = stamps_get(l->device, qp, n, q);
        if (r != VK_SUCCESS && r != VK_NOT_READY) return false;
        stamps_landed(l, s, slot, (const uint64_t (*)[2])q, landed);
    }
    return rhi_loss_missing(landed, s->ended, s->zone_n);
}

/** @brief Keep an incomplete recording before its slot is recorded again.
 *
 * The labels are copied, since a mod's may go with it.
 * @param l Record with nothing kept.
 * @param slot Submission slot.
 * @param landed Its landed marks. */
static void keep(rhi_loss *l, uint32_t slot, const bool *landed)
{
    rhi_loss_kept *k = calloc(1, sizeof *k);
    if (!k) return;
    const rhi_loss_slot *s = &l->slot[slot];
    k->rec = *s;
    k->slot = slot;
    memcpy(k->landed, landed, sizeof k->landed);
    for (int z = 0; z < s->zone_n; z++) {
        snprintf(k->name[z], sizeof k->name[z], "%s", s->zone[z]);
        k->rec.zone[z] = k->name[z];
    }
    l->kept = k;
}

void rhi_loss_begin(rhi_loss *l, uint32_t slot, VkQueryPool qp)
{
    rhi_loss_slot *s = &l->slot[slot];
    bool landed[RHI_LOSS_ZONES * 2] = { false };
    if (s->submitted && retired_incomplete(l, slot, qp, landed)) {
        if (!l->kept) keep(l, slot, landed);
    } else if (s->submitted && l->kept && (int32_t)(s->serial - l->kept->rec.serial) > 0) {
        kept_drop(l);   /* the GPU ran past it */
    }
    s->serial = atomic_load_explicit(&l->serial, memory_order_relaxed) + 1u;
    if (s->serial == 0) s->serial = 1;
    atomic_store_explicit(&l->serial, s->serial, memory_order_relaxed);
    s->submitted = false;
    s->zone_n = 0;
}

/** @brief Record one mark: the GPU writes the recording's serial into a slot's word at a pipeline stage.
 * @param l Record; nothing is recorded while the marks are off.
 * @param cb Command buffer.
 * @param stage TOP_OF_PIPE for a begin, BOTTOM_OF_PIPE for a completion.
 * @param slot Submission slot.
 * @param word Word of the slot: twice the zone, plus one for its end. */
static void mark(const rhi_loss *l, VkCommandBuffer cb, VkPipelineStageFlagBits stage, uint32_t slot,
                 uint32_t word)
{
    if (l->map)
        vkCmdWriteBufferMarkerAMD(cb, stage, l->buf,
                                  sizeof(uint32_t) * ((VkDeviceSize)slot * SLOT_WORDS + word), l->slot[slot].serial);
}

void rhi_loss_zone_begin(rhi_loss *l, VkCommandBuffer cb, uint32_t slot, int zone, const char *name)
{
    rhi_loss_slot *s = &l->slot[slot];
    if (zone < 0 || zone >= RHI_LOSS_ZONES) return;
    s->zone[zone] = name;
    s->ended[zone] = false;
    s->zone_n = zone + 1;
    mark(l, cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot, (uint32_t)zone * 2u);
}

void rhi_loss_zone_end(rhi_loss *l, VkCommandBuffer cb, uint32_t slot, int zone)
{
    if (zone < 0 || zone >= RHI_LOSS_ZONES) return;
    l->slot[slot].ended[zone] = true;
    mark(l, cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot, (uint32_t)zone * 2u + 1u);
}

void rhi_loss_end(const rhi_loss *l, VkCommandBuffer cb)
{
    if (!l->map) return;
    const VkMemoryBarrier to_host = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                      .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                      .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host,
                         0, NULL, 0, NULL);
}

void rhi_loss_submitted(rhi_loss *l, uint32_t slot)
{
    l->slot[slot].submitted = true;
}

/** @brief Log one recording: how many of its zones the GPU began and completed, and the ones it left open.
 * @param s The recording.
 * @param slot Submission slot.
 * @param kept true for a recording kept past its slot's reuse.
 * @param landed Begin and end of each zone, interleaved, or NULL when nothing tells. */
static void slot_log(const rhi_loss_slot *s, uint32_t slot, bool kept, const bool *landed)
{
    if (!s->serial) return;
    const char *const kind = slot < RHI_LOSS_FRAMES ? "frame" : "present step";
    const char *const note = kept ? ", its fence signalled with zones not complete" : "";
    if (!s->submitted || !landed) {
        LOSS_LOG("slot %u (%s, serial %u%s): %s, zones recorded %d\n", slot, kind, s->serial, note,
                 s->submitted ? "submitted" : "not submitted", s->zone_n);
        return;
    }
    rhi_loss_progress p;
    rhi_loss_progress_read(landed, s->zone, s->zone_n, &p);
    LOSS_LOG("slot %u (%s, serial %u%s): submitted, zones recorded %d begun %d completed %d; "
             "begun and not completed:%s; next: %s\n", slot, kind, s->serial, note, s->zone_n, p.begun, p.completed,
             p.open[0] ? p.open : " none", p.next >= 0 ? s->zone[p.next] : "none");
}

/** @brief Log what the marks in host memory say of the kept recording and of every slot; makes no driver call.
 * @param l Record.
 * @param slots Registered slots. */
static void marks_log(const rhi_loss *l, uint32_t slots)
{
    if (l->kept) slot_log(&l->kept->rec, l->kept->slot, true, l->kept->landed);
    for (uint32_t k = 0; l->map && k < slots; k++) {
        const rhi_loss_slot *s = &l->slot[k];
        bool landed[RHI_LOSS_ZONES * 2];
        rhi_loss_landed_words(slot_words(l, k), s->serial, (uint32_t)s->zone_n * 2u, landed);
        slot_log(s, k, false, landed);
    }
}

/* What the driver is asked after a loss, and its answers. Left allocated
 * when it does not answer in time, since the asking thread still writes it. */
typedef struct {
    rhi_loss_view v;
    VkDevice      device;
    fault_fn      get;                      /* NULL: the fault records are not asked for */
    uint32_t      stamp_n[RHI_LOSS_FRAMES]; /* timestamps wanted, 0 for none */
    VkResult      fence_r[RHI_LOSS_SLOTS], stamp_r[RHI_LOSS_FRAMES], fault_r;
    uint64_t      stamp[RHI_LOSS_FRAMES][RHI_LOSS_ZONES * 2][2];
    fault_counts  counts;
    fault_info    info;
    fault_address address[FAULT_LIST_MAX];
    fault_vendor  vendor[FAULT_LIST_MAX];
    SDL_AtomicInt done;
} loss_ask;

/** @brief Ask the driver for the fences, the timestamps and the fault records.
 * @param a The questions; every answer is written. */
static void ask(loss_ask *a)
{
    for (uint32_t s = 0; s < a->v.slots; s++) a->fence_r[s] = vkGetFenceStatus(a->device, a->v.fence[s]);
    for (uint32_t s = 0; s < RHI_LOSS_FRAMES; s++)
        if (a->stamp_n[s]) a->stamp_r[s] = stamps_get(a->device, a->v.qp[s], a->stamp_n[s], a->stamp[s]);
    if (!a->get) return;
    a->counts.sType = ST_FAULT_COUNTS;
    a->fault_r = a->get(a->device, &a->counts, NULL);
    if (a->fault_r != VK_SUCCESS) return;
    if (a->counts.addresses > FAULT_LIST_MAX) a->counts.addresses = FAULT_LIST_MAX;
    if (a->counts.vendors > FAULT_LIST_MAX) a->counts.vendors = FAULT_LIST_MAX;
    a->counts.binary = 0;
    a->info = (fault_info){ .sType = ST_FAULT_INFO, .addresses = a->address, .vendors = a->vendor };
    a->fault_r = a->get(a->device, &a->counts, &a->info);
}

/** @brief Thread that asks the driver, so that a driver that never returns holds only this thread.
 * @param p The questions.
 * @return 0. */
static int SDLCALL ask_thread(void *p)
{
    OP_ROLE_BIND(gpuloss);
    loss_ask *a = p;
    ask(a);
    SDL_SetAtomicInt(&a->done, 1);
    return 0;
}

/** @brief Ask on a thread and wait RHI_LOSS_ASK_MS at most.
 *
 * Without a thread nothing is asked: an unbounded driver call on the
 * calling thread could keep the game from closing.
 * @param a The questions.
 * @param stuck Set when the driver did not answer in time.
 * @return true when they were answered; false leaves @p a to the thread, if one runs. */
static bool ask_bounded(loss_ask *a, bool *stuck)
{
    SDL_Thread *t = SDL_CreateThread(ask_thread, "openpete-gpu-loss", a);
    if (!t) {
        LOSS_LOG("the driver is not asked: no thread (%s)\n", SDL_GetError());
        return false;
    }
    const uint64_t end = SDL_GetTicksNS() + RHI_LOSS_ASK_MS * 1000000ull;   /* clock-guard: wall */
    while (!SDL_GetAtomicInt(&a->done)) {
        if (SDL_GetTicksNS() >= end) {   /* clock-guard: wall */
            SDL_DetachThread(t);
            LOSS_LOG("the driver did not answer in %u ms: closing without its fault records\n", RHI_LOSS_ASK_MS);
            *stuck = true;
            return false;
        }
        SDL_Delay(5);
    }
    SDL_WaitThread(t, NULL);
    return true;
}

/** @brief Log the recorded buffers and images a faulting address belongs to or lies near.
 * @param b The ranges.
 * @param at The address.
 * @param precision The bytes it is known to. */
static void ranges_log(rhi_loss_book *b, uint64_t at, uint64_t precision)
{
    static const char *const k_rel[RHI_LOSS_RELS] = {
        [RHI_LOSS_IN_LIVE] = "inside", [RHI_LOSS_IN_FREED] = "inside, but FREED",
        [RHI_LOSS_WRAPPED] = "just below its start modulo 2^32 (an index that went below zero)",
        [RHI_LOSS_ABOVE] = "nearest above", [RHI_LOSS_BELOW] = "nearest below" };
    rhi_loss_hit h[RHI_LOSS_HITS];
    rhi_loss_range e[RHI_LOSS_HITS];
    book_lock(b);
    const uint32_t n = rhi_loss_ranges_find(&b->r, at, precision, h);
    for (uint32_t k = 0; k < n; k++) e[k] = b->r.e[h[k].i];
    const uint32_t recorded = b->r.n, refused = b->r.refused;
    book_unlock(b);
    for (uint32_t k = 0; k < n; k++) {
        char size[48] = "", life[48] = "";
        if (e[k].w) snprintf(size, sizeof size, " %ux%u", e[k].w, e[k].h);
        if (e[k].freed) snprintf(life, sizeof life, ", freed at serial %u", e[k].freed);
        LOSS_LOG("address 0x%" PRIx64 ": %s: %s%s, %" PRIu64 " B at 0x%" PRIx64 ", offset %" PRId64
                 ", made at serial %u%s\n", at, k_rel[h[k].rel], e[k].what, size, e[k].size, e[k].address,
                 h[k].off, e[k].made, life);
    }
    LOSS_LOG("address 0x%" PRIx64 ": searched %u recorded buffers and images, %u not recorded\n", at, recorded,
             refused);
}

/** @brief Log the driver's fault description, addresses and vendor records.
 * @param l Record.
 * @param a The answers. */
static void fault_log(const rhi_loss *l, const loss_ask *a)
{
    static const char *const k_type[] = { "no access", "read of an invalid address", "write of an invalid address",
        "execution of an invalid address", "instruction pointer, unknown", "instruction pointer, invalid",
        "instruction pointer, fault" };
    if (a->fault_r != VK_SUCCESS && a->fault_r != VK_INCOMPLETE) {
        LOSS_LOG("the driver has no fault records (VkResult=%d)\n", (int)a->fault_r);
        return;
    }
    LOSS_LOG("the driver's fault records: \"%.*s\", %u address(es), %u vendor record(s)\n",
             VK_MAX_DESCRIPTION_SIZE, a->info.description, a->counts.addresses, a->counts.vendors);
    for (uint32_t k = 0; k < a->counts.addresses && k < FAULT_LIST_MAX; k++) {
        const fault_address *f = &a->address[k];
        LOSS_LOG("address 0x%" PRIx64 " (exact to 0x%" PRIx64 " B): %s\n", (uint64_t)f->address,
                 (uint64_t)f->precision, f->type >= 0 && f->type < 7 ? k_type[f->type] : "unknown type");
        if (l->book) ranges_log(l->book, f->address, f->precision);
    }
    for (uint32_t k = 0; k < a->counts.vendors && k < FAULT_LIST_MAX; k++)
        LOSS_LOG("vendor record \"%.*s\" code 0x%" PRIx64 " data 0x%" PRIx64 "\n", VK_MAX_DESCRIPTION_SIZE,
                 a->vendor[k].description, a->vendor[k].code, a->vendor[k].data);
}

/** @brief Log the driver's answers: the fences, the zones when the timestamps stand in for the marks, and the fault.
 * @param l Record.
 * @param a The answers. */
static void answers_log(const rhi_loss *l, const loss_ask *a)
{
    char line[160] = "";
    size_t at = 0;
    for (uint32_t s = 0; s < a->v.slots && at < sizeof line; s++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d", (int)a->fence_r[s]);
    LOSS_LOG("fence status by slot (VkResult):%s\n", line);
    for (uint32_t s = 0; !l->map && s < a->v.slots; s++) {
        bool landed[RHI_LOSS_ZONES * 2];
        const bool read = s < RHI_LOSS_FRAMES && a->stamp_n[s] &&
                          (a->stamp_r[s] == VK_SUCCESS || a->stamp_r[s] == VK_NOT_READY);
        if (read) stamps_landed(l, &l->slot[s], s, (const uint64_t (*)[2])a->stamp[s], landed);
        slot_log(&l->slot[s], s, false, read ? landed : NULL);
    }
    if (a->get) fault_log(l, a);
}

void rhi_loss_report(rhi_loss *l, const rhi_loss_view *v)
{
    LOSS_LOG("how far the GPU came, from %s; it can stop in a later zone than the one at fault\n",
             l->map ? "its marks" : "its zone timestamps");
    marks_log(l, v->slots);
    if (!l->fault_info) LOSS_LOG("fault records: extension off\n");
    else if (!v->lost) LOSS_LOG("fault records: not asked for, the driver reported no lost device\n");
    loss_ask *a = calloc(1, sizeof *a);
    if (!a) return;
    a->v = *v;
    a->device = l->device;
    a->get = v->lost ? (fault_fn)l->fault_info : NULL;
    for (uint32_t s = 0; !l->map && s < RHI_LOSS_FRAMES; s++)
        a->stamp_n[s] = v->qp[s] && l->slot[s].submitted ? (uint32_t)l->slot[s].zone_n * 2u : 0;
    if (!a->get) ask(a);   /* the fence and query polls every frame makes, which never wait */
    else if (!ask_bounded(a, &l->stuck)) {
        if (!l->stuck) free(a);
        return;
    }
    answers_log(l, a);
    free(a);
}
