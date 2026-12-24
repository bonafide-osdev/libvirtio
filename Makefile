# libvirtio: what drivers for virtio devices need. (It's not a shared library: it's small, and
# few programs use it)
C_CODE = virtio.c queue.c
CLEAN = libvirtio.a

all: libvirtio.a

LIB_NAME = libvirtio

INSTALL_LIBS = libvirtio.a

# (virtio/virtio.h is in lib)
CFLAGS += $(LIBC_CFLAGS)

include $(BUILD_HELPERS)/Makefile.common
