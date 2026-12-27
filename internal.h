//              ---- internal.h ----
// this source code (making up part of libvirtio)
// is copyright 2008 ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

#ifndef virtio_internal_h
#define virtio_internal_h

#include "sys/types.h"

// Where the common registers are (virtio_pci_common_cfg)
#define DEVICE_FEATURE_SELECT 0x00
#define DEVICE_FEATURE 0x04
#define DRIVER_FEATURE_SELECT 0x08
#define DRIVER_FEATURE 0x0C
#define DEVICE_STATUS 0x14 // (8 bits)
#define QUEUE_SELECT 0x16 // (these are 16)
#define QUEUE_SIZE 0x18
#define QUEUE_VECTOR 0x1A
#define QUEUE_ENABLE 0x1C
#define QUEUE_NOTIFY_OFF 0x1E
#define QUEUE_DESC 0x20 // (and these are 64, which can be written in halves)
#define QUEUE_DRIVER 0x28
#define QUEUE_DEVICE 0x30
#define COMMON_LENGTH 0x38

static inline u8 read8(volatile u8 *r){ return *r; }
static inline u16 read16(volatile u8 *r){ return *(volatile u16 *)r; }
static inline u32 read32(volatile u8 *r){ return *(volatile u32 *)r; }
static inline void write8(volatile u8 *r, u8 value){ *r = value; }
static inline void write16(volatile u8 *r, u16 value){ *(volatile u16 *)r = value; }
static inline void write32(volatile u8 *r, u32 value){ *(volatile u32 *)r = value; }

#endif
