//              ---- virtio.c ----
// this source code (making up part of libvirtio)
// is copyright 2008 ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// Finding a virtio device's registers, and starting it. (See chapters 3 and 4.1 of the virtio
// specification)

#include "stdio.h"
#include "sys/os.h"
#include "virtio/virtio.h"

#include "internal.h"

#define PCI_BARS 0x10
#define PCI_CAPS 0x34 // (where the first is)
#define CAP_VENDOR 0x09

// What we're waiting to hear about
enum { step_enable, step_first_cap, step_cap, step_bar, step_irq, step_done };

// (the types of the capabilities, less 1)
enum { part_common, part_notify, part_isr, part_config };

static virtio_state fail(const virtio *v, const char *why){
	printf("VIRTIO: device %u: %s\n", (unsigned)v->id, why);
	return virtio_failed;
}

static virtio_state ask(const virtio *v, devmgr_info_type what, u32 extra){
	return devmgr_dev_get_info(v->id, what, extra) ? virtio_waiting : fail(v, "couldn't ask devmgr about it");
}

bool virtio_find(virtio *v, u32 id){
	*v = (virtio){ .id = id, .step = step_enable };
	return ask(v, devmgr_mem, 0) == virtio_waiting; // (this lets it use memory)
}

static virtio_state next_bar(virtio *v){
	if(v->bar < 6){
		v->step = step_bar;
		return ask(v, devmgr_cust, PCI_BARS + v->bar * 4);
	}
	v->step = step_irq;
	return ask(v, devmgr_irq, DEVMGR_IRQ_MESSAGE);
}

static virtio_state next_cap(virtio *v, u32 where){
	where &= 0xFC;
	if(where == 0 || ++v->caps > VIRTIO_MAX_CAPS){
		for(size_t i = 0; i < 4; i++){
			if(!v->parts[i].found){
				return fail(v, "it doesn't have version 1's registers");
			}
		}
		return next_bar(v);
	}
	v->step = step_cap;
	v->cap = where;
	v->word = 0;
	return ask(v, devmgr_cust, where);
}

// A word of a capability. Ours have 4 (or 5 for part_notify)
static virtio_state got_cap(virtio *v, u32 word){
	v->words[v->word++] = word;
	const u32 type = v->words[0] >> 24;
	const bool ours = (v->words[0] & 0xFF) == CAP_VENDOR && type >= 1 && type <= 4;
	if(ours && v->word < (type - 1 == part_notify ? 5 : 4)){
		return ask(v, devmgr_cust, v->cap + v->word * 4);
	}
	// (the device's favourite is the first of each)
	if(ours && !v->parts[type - 1].found && (v->words[1] & 0xFF) < 6){
		v->parts[type - 1] = (virtio_part){ true, v->words[1] & 0xFF, v->words[2], v->words[3] };
		if(type - 1 == part_notify){
			v->notify_multiplier = v->words[4];
		}
	}
	return next_cap(v, v->words[0] >> 8);
}

#define MAX_MAPPED 0x100000

// Map as much of a BAR as the parts in it need. (They could share pages, which can't be mapped twice)
static bool map_bar(virtio *v, u32 bar){
	u32 end = 0;
	for(size_t i = 0; i < 4; i++){
		const virtio_part *p = &v->parts[i];
		if(p->bar == bar){
			if(p->offset > MAX_MAPPED || p->length > MAX_MAPPED - p->offset){
				return false;
			}
			end = (p->offset + p->length > end) ? p->offset + p->length : end;
		}
	}
	if(end == 0){
		return true; // (it's not needed)
	}
	const u32 value = v->bars[bar];
	const bool is_64 = (value & 7) == 4;
	if((value & 1) || (is_64 && (bar == 5 || v->bars[bar + 1] != 0)) || (value & ~0xFu) == 0){
		return false; // (it's I/O ports, or past 4 GB)
	}
	v->mapped[bar] = palloc(value & ~0xFu, (end + 4095) & ~4095u);
	return v->mapped[bar] != NULL;
}

static virtio_state got_irq(virtio *v, u64 irq){
	if(irq == 0){
		return fail(v, "it doesn't have an interrupt");
	}
	v->irq = irq;
	for(u32 i = 0; i < 6; i++){
		if(!map_bar(v, i)){
			return fail(v, "couldn't map its registers");
		}
	}
	volatile u8 *where[4];
	for(size_t i = 0; i < 4; i++){
		where[i] = v->mapped[v->parts[i].bar] + v->parts[i].offset;
	}
	if(v->parts[part_common].length < COMMON_LENGTH){
		return fail(v, "it's missing some registers");
	}
	v->common = where[part_common];
	v->notify = where[part_notify];
	v->isr = where[part_isr];
	v->config = where[part_config];
	v->config_length = v->parts[part_config].length;
	v->step = step_done;
	return virtio_ready;
}

virtio_state virtio_got_info(virtio *v, const devmgr_device_get_info *ddgi){
	static const devmgr_info_type types[] = { devmgr_mem, devmgr_cust, devmgr_cust, devmgr_cust, devmgr_irq };
	if(v->step >= step_done || ddgi->dit != types[v->step]){
		return fail(v, "devmgr said something that wasn't asked for");
	}
	const u64 value = ddgi->info.start;
	switch(v->step){
		case step_enable:
			v->step = step_first_cap;
			return ask(v, devmgr_cust, PCI_CAPS);
		case step_first_cap:
			return next_cap(v, value);
		case step_cap:
			return got_cap(v, value);
		case step_bar:
			v->bars[v->bar++] = value;
			return next_bar(v);
		default:
			return got_irq(v, value);
	}
}

// Its status: how far we've got
#define STATUS_FOUND 1
#define STATUS_DRIVER 2
#define STATUS_GOING 4
#define STATUS_FEATURES 8

static void add_status(const virtio *v, u8 status){
	write8(v->common + DEVICE_STATUS, read8(v->common + DEVICE_STATUS) | status);
}

u64 virtio_reset(virtio *v, u64 features){
	write8(v->common + DEVICE_STATUS, 0);
	for(int tries = 0; read8(v->common + DEVICE_STATUS) != 0; tries++){
		if(tries == 100){
			fail(v, "it can't be reset");
			return 0;
		}
		thread_sleep(10);
	}
	devmgr_dev_was_reset(v->id);
	add_status(v, STATUS_FOUND);
	add_status(v, STATUS_DRIVER);
	u64 has = 0;
	for(u32 i = 0; i < 2; i++){
		write32(v->common + DEVICE_FEATURE_SELECT, i);
		has |= (u64)read32(v->common + DEVICE_FEATURE) << (i * 32);
	}
	has &= features | VIRTIO_VERSION_1;
	for(u32 i = 0; i < 2; i++){
		write32(v->common + DRIVER_FEATURE_SELECT, i);
		write32(v->common + DRIVER_FEATURE, has >> (i * 32));
	}
	add_status(v, STATUS_FEATURES);
	if(!(has & VIRTIO_VERSION_1) || !(read8(v->common + DEVICE_STATUS) & STATUS_FEATURES)){
		fail(v, "it doesn't like the features we want");
		return 0;
	}
	return has;
}

void virtio_start(virtio *v){
	add_status(v, STATUS_GOING);
}

bool virtio_interrupted(const virtio *v){
	return read8(v->isr) != 0; // (this clears it)
}
