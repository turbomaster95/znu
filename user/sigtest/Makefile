# sigtest: signal and errno self-check
# copy this dir, set BINNAME, add to PROGS in ../Makefile

BINNAME := sigtest
SRCS ?= main.c
USER_EXTRA_CFLAGS :=
EXTRA_USER_LDFLAGS :=

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/../..)
include $(srctree)/scripts/Makefile.user

ELFNAME ?= $(BINNAME)
OBJS    := $(SRCS:.c=.o)

PHONY := all clean install
all: $(SYSROOT_BIN)/$(BINNAME)
	@:

$(ELFNAME).elf: $(OBJS) $(ULIBC_LIB) $(USER_LINKER) $(USER_HEADERS) Makefile $(srctree)/scripts/Makefile.user
	$(Q)echo "  LD      $@"
	$(Q)$(USER_LD) $(USER_LDFLAGS) $(EXTRA_USER_LDFLAGS) -T $(USER_LINKER) $(OBJS) $(ULIBC_LIB) -o $@

$(SYSROOT_BIN)/$(BINNAME): $(ELFNAME).elf | $(SYSROOT_BIN)
	$(Q)echo "  INSTALL $@"
	$(Q)cp $< $@

install: $(SYSROOT_BIN)/$(BINNAME)
	@:

clean:
	$(Q)echo "  CLEAN   user/$(BINNAME)"
	$(Q)rm -f $(OBJS) $(ELFNAME).elf $(SYSROOT_BIN)/$(BINNAME) $(patsubst %.o,.%.o.d,$(OBJS)) $(OBJS:.o=.d)

ifeq ($(filter clean,$(MAKECMDGOALS)),)
-include $(patsubst %.o,.%.o.d,$(OBJS))
endif

.PHONY: $(PHONY)
