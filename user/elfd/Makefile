# /bin/elfd: the userspace ELF loader daemon.
# It must be a jell-o (.jo) JO_F_SERVER image: the kernel cannot load ELF until
# this service is already running (DESIGNNOW.md bootstrap path).

BINNAME := elfd
SRCS ?= main.c elf_load.c

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/../..)
include $(srctree)/scripts/Makefile.user

JO_LINKER := $(srctree)/scripts/jo.ld
OBJS      := $(SRCS:.c=.o)

PHONY := all clean install
all: $(SYSROOT_BIN)/$(BINNAME)
	@:

elfd.elf: $(OBJS) $(ULIBC_LIB) $(JO_LINKER) $(USER_HEADERS) Makefile $(srctree)/scripts/Makefile.user
	$(Q)echo "  LD      $@"
	$(Q)$(USER_LD) $(USER_LDFLAGS) -T $(JO_LINKER) $(OBJS) \
		--start-group $(ULIBC_LIB) --end-group -o $@

elfd.jo: elfd.elf $(srctree)/scripts/mkjo.py
	$(Q)echo "  MKJO    $@"
	$(Q)python3 $(srctree)/scripts/mkjo.py $< $@ --server

$(SYSROOT_BIN)/$(BINNAME): elfd.jo | $(SYSROOT_BIN)
	$(Q)echo "  INSTALL $@"
	$(Q)cp $< $@

install: $(SYSROOT_BIN)/$(BINNAME)
	@:

clean:
	$(Q)echo "  CLEAN   user/$(BINNAME)"
	$(Q)rm -f $(OBJS) elfd.elf elfd.jo $(SYSROOT_BIN)/$(BINNAME) \
		$(patsubst %.o,.%.o.d,$(OBJS)) $(OBJS:.o=.d)

ifeq ($(filter clean,$(MAKECMDGOALS)),)
-include $(patsubst %.o,.%.o.d,$(OBJS))
endif

.PHONY: $(PHONY)
