/*
 * aegis_shm.h - POSIX shared memory rings & dynamic QNX CPU core-masking helpers.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEGIS_SHM_H
#define AEGIS_SHM_H

#include "aegis_ipc.h"
#include "aegis_record.h"

#ifdef __cplusplus
#include <atomic>
typedef std::atomic<uint32_t> aegis_atomic_u32_t;
#else
#include <stdatomic.h>
typedef atomic_uint_least32_t aegis_atomic_u32_t;
#endif
#include <stdint.h>

#ifdef __QNXNTO__
#include <sys/neutrino.h>
#include <sys/syspage.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define AEGIS_FRAME_SHM_NAME    "/aegis_frame_ring"
#define AEGIS_REC_SHM_NAME      "/aegis_rec_ring"

#define AEGIS_FRAME_W           320U
#define AEGIS_FRAME_H           240U
#define AEGIS_FRAME_CHANNELS    3U
#define AEGIS_FRAME_BYTES       (AEGIS_FRAME_W * AEGIS_FRAME_H * AEGIS_FRAME_CHANNELS)
#define AEGIS_FRAME_SLOTS       3U

/* Power-of-two SPSC ring capacity (~2 MB RAM for 4096 x 512-byte records) */
#define AEGIS_REC_RING_SLOTS    4096U
#define AEGIS_REC_RING_MASK     (AEGIS_REC_RING_SLOTS - 1U)

typedef struct {
    aegis_atomic_u32_t    frame_seq;
    uint32_t              active_slot;
    uint64_t              capture_cycles;
    uint32_t              width;
    uint32_t              height;
    uint8_t               scenario_id; /* 0=normal, 1=spill, 2=intrusion, 3=prompt_inj */
    uint8_t               reserved[7];
    uint8_t               slots[AEGIS_FRAME_SLOTS][AEGIS_FRAME_BYTES];
} aegis_frame_ring_t;

typedef struct {
    aegis_atomic_u32_t    head; /* Written only by Tier 0 (aegis_gate) */
    aegis_atomic_u32_t    tail; /* Written only by Forensics (aegis_recorderd) */
    uint32_t              magic;
    uint32_t              reserved;
    aegis_record_t        slots[AEGIS_REC_RING_SLOTS];
} aegis_rec_ring_t;

#ifdef __QNXNTO__
/*
 * Pin current thread to a single RT core (clamped to _syspage_ptr->num_cpu)
 * so -smp 4 or -smp 6 QEMU boots never fail with EINVAL.
 */
static inline int aegis_pin_single_core(unsigned desired_cpu) {
    unsigned num_cpu = _syspage_ptr->num_cpu;
    if (num_cpu == 0U) {
        num_cpu = 1U;
    }
    unsigned cpu = (desired_cpu < num_cpu) ? desired_cpu : (num_cpu - 1U);
    unsigned runmask = (1U << cpu);
    return ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)runmask);
}

/*
 * Pin current thread to AI cores 2..(num_cpu-1), falling back to the highest
 * available core on <= 2 CPU systems.
 */
static inline int aegis_pin_ai_cores(void) {
    unsigned num_cpu = _syspage_ptr->num_cpu;
    unsigned runmask = 0U;
    if (num_cpu > 2U) {
        for (unsigned c = 2U; c < num_cpu && c < 31U; ++c) {
            runmask |= (1U << c);
        }
    } else if (num_cpu == 2U) {
        runmask = (1U << 1);
    } else {
        runmask = 1U;
    }
    return ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)runmask);
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* AEGIS_SHM_H */
