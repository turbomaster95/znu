ccflags-y += -I$(srctree)/lib/libc/fs -fno-sanitize=undefined -fno-sanitize-recover=all

obj-y += cpio.o
obj-$(CONFIG_KERNEL_DECOMPRESS_LZ4) += lz4.o
obj-$(CONFIG_KERNEL_DECOMPRESS_ZSTD) += zst.o
