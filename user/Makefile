# copy the skeleton folder, edit it and rename the folder to your favorite name, then append it to this line.
PROGS := hello ipcdemo poweroff test_shell ls shz fuzz ttytest evtest argt spin stackdump stackdump2 dahmon elfd ps sysctl helpd fbtest mmaptest socktest
# disabled, Makefiles kept: insmod skeleton dash

USER_FRAGMENT := 1
srctree := $(abspath $(CURDIR)/..)
include $(srctree)/scripts/Makefile.user

PROG_BINS := $(addprefix $(SYSROOT_BIN)/,$(PROGS))
$(foreach p,$(PROGS),$(eval PROG_$(p)_DEPS := $(wildcard $(srctree)/user/$(p)/*.c $(srctree)/user/$(p)/*.h $(srctree)/user/$(p)/*.S)))

# elfd is shipped as a .jo server image, so its build inputs include the
# jell-o linker/encoder.
PROG_elfd_EXTRA_DEPS := $(srctree)/scripts/jo.ld $(srctree)/scripts/mkjo.py

PHONY := all clean
all: $(PROG_BINS)
	@:

# recurse into user/<prog> only when its binary is out of date
.SECONDEXPANSION:
$(PROG_BINS): $(SYSROOT_BIN)/%: $$(PROG_$$*_DEPS) \
		$(srctree)/user/$$*/Makefile $(srctree)/scripts/Makefile.user \
		$(ULIBC_LIB) $(USER_LINKER) $(USER_HEADERS) | $(SYSROOT_BIN)
	$(Q)echo "  BUILD   user/$*"
	$(Q)$(MAKE) -C $(srctree)/user/$* $(USER_MAKE_VARS) $@

# explicit `make <prog>`: always recurse
$(PROGS):
	$(Q)$(MAKE) -C $@ srctree=$(srctree) USER_CC=$(USER_CC) USER_LD=$(USER_LD) \
		USER_CFLAGS="$(USER_CFLAGS)" USER_LDFLAGS="$(USER_LDFLAGS)" \
		USER_LINKER=$(USER_LINKER) SYSROOT_BIN=$(SYSROOT_BIN) \
		ULIBC_LIB=$(ULIBC_LIB) ARCH=$(ARCH) V=$(V)

clean:
	$(Q)for p in $(PROGS) dahmon insmod skeleton; do \
		$(MAKE) -C $$p srctree=$(srctree) clean || exit 1; \
	done

.PHONY: $(PHONY) $(PROGS)
