# disabled (not in PROGS): links musl instead of ulibc, see below

BINNAME := insmod
SRCS ?= main.c

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/../..)
include $(srctree)/scripts/Makefile.user

MUSL_ROOT := $(srctree)/lib/build-musl/sysr/usr
# musl instead of ulibc here:
USER_CFLAGS := -Wall -Wno-undef -Wa,--noexecstack -fno-pic -fno-stack-protector \
	-I$(MUSL_ROOT)/include $(USER_ARCH_CFLAGS)
OBJS := $(SRCS:.c=.o)

PHONY := all clean install
all: $(SYSROOT_BIN)/$(BINNAME)
	@:

$(BINNAME).elf: $(OBJS) $(MUSL_ROOT)/lib/libc.a Makefile $(srctree)/scripts/Makefile.user
	$(Q)echo "  LD      $@"
	$(Q)$(USER_LD) $(USER_LDFLAGS) -T $(USER_LINKER) \
		$(MUSL_ROOT)/lib/crt1.o $(MUSL_ROOT)/lib/crti.o $(OBJS) \
		-L$(dir $(shell $(USER_LD) -print-libgcc-file-name)) -lgcc \
		--start-group $(MUSL_ROOT)/lib/libc.a --end-group \
		$(MUSL_ROOT)/lib/crtn.o -o $@

$(SYSROOT_BIN)/$(BINNAME): $(BINNAME).elf | $(SYSROOT_BIN)
	$(Q)echo "  INSTALL $@"
	$(Q)cp $< $@

install: $(SYSROOT_BIN)/$(BINNAME)
	@:

clean:
	$(Q)echo "  CLEAN   user/$(BINNAME)"
	$(Q)rm -f $(OBJS) $(BINNAME).elf $(SYSROOT_BIN)/$(BINNAME) $(patsubst %.o,.%.o.d,$(OBJS)) $(OBJS:.o=.d)

ifeq ($(filter clean,$(MAKECMDGOALS)),)
-include $(patsubst %.o,.%.o.d,$(OBJS))
endif

.PHONY: $(PHONY)
