obj-y += procfs.o

targets += configd

export KCONFIG_CONFIG
filechk_cat = cat $(KCONFIG_CONFIG)

$(obj)/procfs.o: $(obj)/configd

$(obj)/configd: $(KCONFIG_CONFIG) FORCE
	$(call filechk,cat)
