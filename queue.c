//              ---- queue.c ----
// this source code (making up part of libvirtio)
// is copyright 2008 ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// The queues that are shared with a virtio device ("split virtqueues", in chapter 2.7 of the
// specification)

#include "stdio.h"
#include "sys/os.h"
#include "extra/dma.h"
#include "virtio/virtio.h"

#include "internal.h"

struct virtq_desc {
	u64 address;
	u32 length;
	u16 flags;
	u16 next;
};
#define DESC_NEXT 1 // (there's another after this)
#define DESC_WRITE 2 // (for the device to write to)

// What we've added
struct virtq_avail {
	u16 flags;
	u16 index; // where the next goes (it goes past size: that's the remainder)
	u16 ring[];
};

// and what the device has finished with
struct virtq_used {
	u16 flags;
	u16 index;
	struct {
		u32 id;
		u32 length;
	} ring[];
};

// What's been written has to be there before the device is told about it. (x86 writes in order,
// and reads in order: it's just the compiler that wouldn't)
static void barrier(void){
	__atomic_signal_fence(__ATOMIC_SEQ_CST);
}

static void write_address(virtio *v, u32 reg, u32 physical){
	write32(v->common + reg, physical);
	write32(v->common + reg + 4, 0);
}

bool virtio_queue_make(virtio *v, virtio_queue *q, u16 number, u16 size){
	write16(v->common + QUEUE_SELECT, number);
	const u16 most = read16(v->common + QUEUE_SIZE);
	size = (most < size) ? most : size;
	if(size == 0){
		printf("VIRTIO: device %u doesn't have queue %u\n", (unsigned)v->id, number);
		return false;
	}
	const u32 avail = size * sizeof(struct virtq_desc);
	const u32 used = (avail + sizeof(struct virtq_avail) + size * sizeof(u16) + sizeof(u16) + 3) & ~3u;
	const u32 total = used + sizeof(struct virtq_used) + size * 8 + sizeof(u16);
	u32 physical;
	u8 *memory = dma_alloc((total + 4095) & ~4095u, &physical);
	if(memory == NULL){
		printf("VIRTIO: no memory for a queue\n");
		return false;
	}
	*q = (virtio_queue){
		.number = number,
		.size = size,
		.desc = (volatile struct virtq_desc *)memory,
		.avail = (volatile struct virtq_avail *)(memory + avail),
		.used = (volatile struct virtq_used *)(memory + used),
		.free_count = size,
	};
	for(u16 i = 0; i < size; i++){
		q->desc[i].next = i + 1; // (the free ones are a list)
	}
	barrier();
	write16(v->common + QUEUE_SIZE, size);
	write_address(v, QUEUE_DESC, physical);
	write_address(v, QUEUE_DRIVER, physical + avail);
	write_address(v, QUEUE_DEVICE, physical + used);
	const u32 doorbell = read16(v->common + QUEUE_NOTIFY_OFF) * v->notify_multiplier;
	if(doorbell + sizeof(u16) > v->parts[1].length){
		printf("VIRTIO: device %u's queue %u is somewhere strange\n", (unsigned)v->id, number);
		return false;
	}
	q->doorbell = (volatile u16 *)(v->notify + doorbell);
	if(v->irq >= MESSAGE_IRQ){ // (it has to be told which of its messages to use)
		write16(v->common + QUEUE_VECTOR, 0);
		if(read16(v->common + QUEUE_VECTOR) != 0){
			printf("VIRTIO: device %u can't use an interrupt for queue %u\n", (unsigned)v->id, number);
			return false;
		}
	}
	write16(v->common + QUEUE_ENABLE, 1);
	return true;
}

int virtio_queue_add(virtio_queue *q, const virtio_buffer *buffers, size_t count){
	if(count == 0 || count > q->free_count){
		return -1;
	}
	const u16 first = q->free_first;
	u16 last = first;
	for(size_t i = 0; i < count; i++){
		last = q->free_first;
		volatile struct virtq_desc *d = &q->desc[last];
		d->address = buffers[i].physical;
		d->length = buffers[i].length;
		d->flags = (buffers[i].device_writes ? DESC_WRITE : 0) | (i + 1 < count ? DESC_NEXT : 0);
		q->free_first = d->next;
	}
	q->free_count -= count;
	q->avail->ring[q->avail->index % q->size] = first;
	barrier();
	q->avail->index++;
	return first;
}

void virtio_queue_notify(const virtio_queue *q){
	barrier();
	*q->doorbell = q->number;
}

int virtio_queue_take(virtio_queue *q, u32 *length){
	if(q->used->index == q->used_next){
		return -1;
	}
	barrier();
	const u32 id = q->used->ring[q->used_next % q->size].id;
	if(length != NULL){
		*length = q->used->ring[q->used_next % q->size].length;
	}
	q->used_next++;
	if(id >= q->size){
		return -1; // (it's gone wrong)
	}
	// All of its descriptors are free
	u16 last = id;
	u16 count = 1;
	while((q->desc[last].flags & DESC_NEXT) && count < q->size){
		last = q->desc[last].next;
		count++;
	}
	q->desc[last].next = q->free_first;
	q->free_first = id;
	q->free_count += count;
	return id;
}
