obj-y += procfs.o

targets += configd

export KCONFIG_CONFIG
filechk_cat = cat $(KCONFIG_CONFIG)

$(obj)/configd: $(KCONFIG_CONFIG) FORCE
	$(call filechk,cat)
