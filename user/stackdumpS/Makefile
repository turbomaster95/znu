BINNAME := stackdumpS
SRCS := main.S

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/../..)
include $(srctree)/scripts/Makefile.user

ELFNAME := $(BINNAME)
OBJS := main.o

PHONY := all clean install
all: $(SYSROOT_BIN)/$(BINNAME)
	@:

main.o: main.S
	$(Q)$(USER_CC) $(USER_CFLAGS) -c $< -o $@

$(ELFNAME).elf: $(OBJS) $(USER_LINKER) Makefile $(srctree)/scripts/Makefile.user
	$(Q)echo "  LD      $@"
	$(Q)$(USER_LD) $(USER_LDFLAGS) -T $(USER_LINKER) $(OBJS) -o $@

$(SYSROOT_BIN)/$(BINNAME): $(ELFNAME).elf | $(SYSROOT_BIN)
	$(Q)echo "  INSTALL $@"
	$(Q)cp $< $@

install: $(SYSROOT_BIN)/$(BINNAME)
	@:

clean:
	$(Q)echo "  CLEAN   user/$(BINNAME)"
	$(Q)rm -f main.o .main.o.d main.o.d $(ELFNAME).elf $(SYSROOT_BIN)/$(BINNAME)

.PHONY: $(PHONY)
