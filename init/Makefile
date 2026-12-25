# /bin/init: linked with jo.ld, shipped as .jo into sysroot/bin/init

BINNAME := init
SRCS ?= main.c csexp.c

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/..)
include $(srctree)/scripts/Makefile.user

JO_LINKER := $(srctree)/scripts/jo.ld
OBJS      := $(SRCS:.c=.o)

PHONY := all clean install
all: $(SYSROOT_BIN)/init
	@:

init.elf: $(OBJS) $(ULIBC_LIB) $(JO_LINKER) $(USER_HEADERS) Makefile $(srctree)/scripts/Makefile.user
	$(Q)echo "  LD      $@"
	$(Q)$(USER_LD) $(USER_LDFLAGS) -T $(JO_LINKER) $(OBJS) \
		--start-group $(ULIBC_LIB) --end-group -o $@

init.jo: init.elf $(srctree)/scripts/mkjo.py
	$(Q)echo "  MKJO    $@"
	$(Q)python3 $(srctree)/scripts/mkjo.py $< $@

$(SYSROOT_BIN)/init: init.jo | $(SYSROOT_BIN)
	$(Q)echo "  INSTALL $@"
	$(Q)cp $< $@

install: $(SYSROOT_BIN)/init
	@:

clean:
	$(Q)echo "  CLEAN   init"
	$(Q)rm -f $(OBJS) init.elf init.jo $(SYSROOT_BIN)/init $(patsubst %.o,.%.o.d,$(OBJS)) $(OBJS:.o=.d)

ifeq ($(filter clean,$(MAKECMDGOALS)),)
-include $(patsubst %.o,.%.o.d,$(OBJS))
endif

.PHONY: $(PHONY)
