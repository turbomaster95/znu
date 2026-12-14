extra-y += init.elf init.jo
obj-y := main.o

KBUILD_CPPFLAGS := -I$(srctree)/lib/ulibc/include -I$(srctree)/lib/ulibc/third-party/zline
LINUXINCLUDE    :=

ULIBC_LIB := $(srctree)/lib/ulibc/built-in.a
always-y += init.elf init.jo

quiet_cmd_znu_ld = LD      $@
      cmd_znu_ld = $(LD) $(USER_CFLAGS) $(ARCH_LDFLAGS) -static -nostdlib \
                     -z noexecstack \
                     -T $(srctree)/scripts/jo.ld $(obj-y) \
                     --start-group $(ULIBC_LIB) --end-group \
                     -o $@

quiet_cmd_mkjo = MKJO    $@
      cmd_mkjo = python3 $(srctree)/scripts/mkjo.py $(obj)/init.elf $@

# /bin/init ships as a jell-o (.jo) image: before elfd exists the kernel may
# only load .jo at boot. The filename stays "init" (loader sniffs magic).
$(obj)/init.jo: $(obj)/init.elf FORCE
	$(call if_changed,mkjo)
	@mkdir -p $(srctree)/configs/sysroot/bin/
	@cp $@ $(srctree)/configs/sysroot/bin/init

$(obj)/init.elf: $(addprefix $(obj)/,$(obj-y)) $(ULIBC_LIB) FORCE
	$(call if_changed,znu_ld)

$(obj)/%.o: $(src)/%.c FORCE
	$(CC) -c $(CFLAGS) $(KBUILD_CFLAGS) $< -o $@

$(ULIBC_LIB): ;
