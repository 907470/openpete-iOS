/*
 * rhi_loss - what the GPU had begun, completed and read when the device was lost.
 *
 * Every submission slot (one per frame in flight, one per present step of the
 * stage ring) carries one begin and one end mark per GPU zone, which the GPU
 * writes through VK_AMD_buffer_marker into host memory that outlives the
 * device. The report lists, per slot, the zones whose begin landed and whose
 * end did not. Where the marks are off the zone timestamps stand in, when
 * they are on. With VK_EXT_device_fault the report adds the driver's fault
 * records, each address with the buffers and images it belongs to or lies
 * near.
 *
 * The report is written to the log and nowhere else. A loss always ends the
 * run; the report keeps that end from hanging: the marks are read from host
 * memory without a driver call, and the fault query, a driver call on a dead
 * device, runs on a thread of its own that is waited for RHI_LOSS_ASK_MS at
 * most and then left behind (rhi_loss.stuck).
 *
 * One thread at a time, the display owner, records marks and reports. The
 * address ranges are kept under a lock, since buffers and images are made
 * and freed on other threads too.
 */
#ifndef OPENPETE_RHI_LOSS_H
#define OPENPETE_RHI_LOSS_H

#include "volk.h"
#include <stdbool.h>
#include <stdint.h>

#define RHI_LOSS_SLOTS  8       /* submission slots a device may register */
#define RHI_LOSS_FRAMES 2       /* of them, the frame slots, which may carry timestamps; RHI_FRAMES_IN_FLIGHT */
#define RHI_LOSS_ZONES  128     /* zones per slot; RHI_GPU_ZONES_MAX */
#define RHI_LOSS_NAME   40      /* bytes kept of a zone name */
#define RHI_LOSS_ASK_MS 2000u   /* the longest a report waits for the driver */

/* One submission slot's CPU record of what its command buffer holds. */
typedef struct {
    uint32_t      serial;                /* nonzero; the value every mark of the recording writes */
    bool          submitted;
    int           zone_n;
    const char   *zone[RHI_LOSS_ZONES];  /* static labels, or valid until the slot is recorded again */
    bool          ended[RHI_LOSS_ZONES];
} rhi_loss_slot;

typedef struct rhi_loss_kept rhi_loss_kept;   /* a recording kept past its slot's reuse */
typedef struct rhi_loss_book rhi_loss_book;   /* the address ranges and their lock */

typedef struct {
    VkDevice       device;
    bool           has_marker, has_fault;
    bool           ranges;               /* buffer and image address ranges recorded */
    bool           stuck;                /* the driver did not answer the report: a thread is still inside it */
    PFN_vkVoidFunction fault_info;       /* vkGetDeviceFaultInfoEXT */
    VkBuffer       buf;
    VkDeviceMemory mem;
    const volatile uint32_t *map;        /* the marks; NULL while they are off */
    _Atomic uint32_t serial;             /* last serial handed out; read by every thread that makes a buffer */
    rhi_loss_slot  slot[RHI_LOSS_SLOTS];
    /* The values last harvested from each frame slot's timestamp queries, and
     * whether the harvest of the slot's latest recording failed. */
    uint64_t       stamp[RHI_LOSS_FRAMES][RHI_LOSS_ZONES * 2];
    uint32_t       stamp_n[RHI_LOSS_FRAMES];
    bool           unread[RHI_LOSS_FRAMES];
    /* A recording whose fence signalled while a zone of it was not complete:
     * a lost device signals every fence, so the faulting slot can be
     * recorded again before any call reports the loss. Dropped when a later
     * recording completes. NULL for none. */
    rhi_loss_kept *kept;
    rhi_loss_book *book;                 /* NULL unless ranges */
} rhi_loss;

/* The device-create feature struct of VK_EXT_device_fault, declared here
 * because the vendored headers predate the extension. */
typedef struct {
    VkStructureType sType;
    void           *pNext;
    VkBool32        deviceFault;
    VkBool32        deviceFaultVendorBinary;
    VkPhysicalDeviceBufferDeviceAddressFeatures address;   /* chained while ranges are recorded */
} rhi_loss_fault_features;

/** @brief Select the loss-report device extensions a physical device offers.
 *
 * VK_EXT_device_fault when listed with its deviceFault feature, and
 * bufferDeviceAddress beside it on a Vulkan 1.2 device, without which a
 * fault address names no buffer. VK_AMD_buffer_marker when listed, on a
 * device with the fault feature only: Mesa's Intel driver offers the marker
 * without it and carries each mark out as a full pipeline stall with a cache
 * flush, while a timestamp stalls nothing. Nothing else is enabled: not the
 * vendor's binary dump, not capture and replay of addresses. A @p mode
 * starting with '0' declines all three, and unset asks for them on every
 * device but a CPU implementation, which has no driver time limit to run
 * past.
 * @param l Record to initialise; has_marker, has_fault and ranges are written.
 * @param phys Physical device.
 * @param avail Its extension list, or NULL when it could not be read.
 * @param n The list's length.
 * @param mode OPENPETE_GPU_MARKS, or NULL.
 * @param out Receives the names to enable (room for two).
 * @return How many names were written. */
uint32_t rhi_loss_exts(rhi_loss *l, VkPhysicalDevice phys, const VkExtensionProperties *avail,
                       uint32_t n, const char *mode, const char **out);

/** @brief Chain the enabled feature structs in front of a device-create chain.
 * @param l Record rhi_loss_exts filled.
 * @param f Storage that must outlive vkCreateDevice.
 * @param next The rest of the chain, or NULL.
 * @return The chain's head. */
const void *rhi_loss_features(const rhi_loss *l, rhi_loss_fault_features *f, const void *next);

/** @brief Turn everything rhi_loss_exts chose off, for a device created without it.
 * @param l Record. */
void rhi_loss_decline(rhi_loss *l);

/** @brief Create the mark buffer and resolve the entry points on a created device.
 *
 * A part that fails is turned off and logged; the report does without it.
 * @param l Record rhi_loss_exts filled.
 * @param phys Physical device.
 * @param device Its logical device, with device-level entry points loaded. */
void rhi_loss_open(rhi_loss *l, VkPhysicalDevice phys, VkDevice device);

/** @brief Destroy the mark buffer and free the records.
 * @param l Record; its device must be idle or lost. */
void rhi_loss_close(rhi_loss *l);

/** @brief Return the usage flag a buffer needs for its address to be recorded.
 * @param l Record.
 * @return SHADER_DEVICE_ADDRESS while ranges are recorded, else 0. */
VkBufferUsageFlags rhi_loss_buf_usage(const rhi_loss *l);

/** @brief Chain the allocation flag a recorded buffer's or image's memory needs.
 * @param l Record.
 * @param f Storage that must outlive vkAllocateMemory.
 * @return @p f while ranges are recorded, else NULL. */
const void *rhi_loss_buf_alloc(const rhi_loss *l, VkMemoryAllocateFlagsInfo *f);

/** @brief Record a bound buffer's address range; does nothing while ranges are not recorded.
 * @param l Record.
 * @param buf The buffer, made with rhi_loss_buf_usage and bound.
 * @param size Its size.
 * @param what Static label. */
void rhi_loss_buf_made(rhi_loss *l, VkBuffer buf, VkDeviceSize size, const char *what);

/** @brief Mark a recorded buffer freed; does nothing for an unrecorded one.
 * @param l Record.
 * @param buf The buffer about to be destroyed. */
void rhi_loss_buf_gone(rhi_loss *l, VkBuffer buf);

/** @brief Record the address range of an image's memory; does nothing while ranges are not recorded.
 *
 * Vulkan gives no image an address, so a buffer bound to the same memory
 * for the length of the call gives the memory's. A memory type no buffer
 * accepts leaves the image unrecorded, logged once.
 * @param l Record.
 * @param mem The memory, allocated with rhi_loss_buf_alloc's flag.
 * @param mai Its allocation.
 * @param what Static label.
 * @param w Image width.
 * @param h Image height. */
void rhi_loss_image_made(rhi_loss *l, VkDeviceMemory mem, const VkMemoryAllocateInfo *mai,
                         const char *what, uint32_t w, uint32_t h);

/** @brief Mark a recorded image's memory freed; does nothing for unrecorded memory.
 * @param l Record.
 * @param mem The memory about to be freed. */
void rhi_loss_image_gone(rhi_loss *l, VkDeviceMemory mem);

/** @brief Take over a frame slot's timestamps once its fence has signalled.
 * @param l Record.
 * @param slot Frame slot.
 * @param ts Its values, two a zone; NULL when the driver did not give them.
 * @param n Their count. */
void rhi_loss_harvested(rhi_loss *l, uint32_t slot, const uint64_t *ts, uint32_t n);

/** @brief Start a slot's next recording: take a serial and forget the zones of the previous one.
 *
 * A submitted previous recording with a zone not complete is kept for the
 * report first (rhi_loss.kept).
 * @param l Record.
 * @param slot Submission slot whose previous submission has retired.
 * @param qp The slot's timestamp pool, read when its harvest failed, or VK_NULL_HANDLE. */
void rhi_loss_begin(rhi_loss *l, uint32_t slot, VkQueryPool qp);

/** @brief Record a zone's begin mark, written when the GPU's command processor reaches it.
 * @param l Record.
 * @param cb Command buffer being recorded; inside or outside a render pass.
 * @param slot Its submission slot.
 * @param zone Zone index, in begin order.
 * @param name Label, valid until the slot is recorded again. */
void rhi_loss_zone_begin(rhi_loss *l, VkCommandBuffer cb, uint32_t slot, int zone, const char *name);

/** @brief Record a zone's end mark, written when every earlier command has completed.
 * @param l Record.
 * @param cb Command buffer being recorded.
 * @param slot Its submission slot.
 * @param zone Zone index given to rhi_loss_zone_begin. */
void rhi_loss_zone_end(rhi_loss *l, VkCommandBuffer cb, uint32_t slot, int zone);

/** @brief Record the barrier that makes a recording's marks readable by the host, before the recording ends.
 *
 * A recording the GPU stops in never reaches it; the marks written before
 * the stop are read through the memory's host coherence.
 * @param l Record; nothing is recorded while the marks are off.
 * @param cb Command buffer being recorded, outside a render pass, every mark recorded. */
void rhi_loss_end(const rhi_loss *l, VkCommandBuffer cb);

/** @brief Note that a slot's recording reached the queue.
 * @param l Record.
 * @param slot Submission slot. */
void rhi_loss_submitted(rhi_loss *l, uint32_t slot);

/* What a report is given of the device. */
typedef struct {
    uint32_t    slots;                   /* registered slots; those past RHI_LOSS_FRAMES are present steps */
    VkQueryPool qp[RHI_LOSS_FRAMES];     /* the frame slots' zone timestamp pools, or VK_NULL_HANDLE */
    VkFence     fence[RHI_LOSS_SLOTS];
    bool        lost;                    /* the driver reported VK_ERROR_DEVICE_LOST; only then may it be asked for its fault */
} rhi_loss_view;

/** @brief Log every slot's begun and completed work and the driver's fault records.
 *
 * Returns within RHI_LOSS_ASK_MS plus the time its lines take.
 * @param l Record; stuck is set when the driver did not answer in time.
 * @param v The device's slots. */
void rhi_loss_report(rhi_loss *l, const rhi_loss_view *v);

#endif
