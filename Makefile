# Include the config to access vars
-include .config

# *DOCUMENTATION*
# To see a list of typical targets execute "make help"
# More info can be located in ./README
# Comments in this file are targeted only to the developer, do not
# expect to learn how to build the kernel reading this file.

# Do not:
# o  use make's built-in rules and variables
#    (this increases performance and avoids hard-to-debug behaviour);
# o  print "Entering directory ...";
MAKEFLAGS += -rR --no-print-directory

VERSION = 0
PATCHLEVEL = 2
SUBLEVEL = 1
EXTRAVERSION =

# To put more focus on warnings, be less verbose as default
# Use 'make V=1' to see the full commands

ifeq ("$(origin V)", "command line")
  KBUILD_VERBOSE = $(V)
endif
ifndef KBUILD_VERBOSE
  KBUILD_VERBOSE = 0
endif

# kbuild supports saving output files in a separate directory.
# To locate output files in a separate directory two syntaxes are supported.
# In both cases the working directory must be the root of the kernel src.
# 1) O=
# Use "make O=dir/to/store/output/files/"
#
# 2) Set KBUILD_OUTPUT
# Set the environment variable KBUILD_OUTPUT to point to the directory
# where the output files shall be placed.
# export KBUILD_OUTPUT=dir/to/store/output/files/
# make
#
# The O= assignment takes precedence over the KBUILD_OUTPUT environment
# variable.

# Our default target
PHONY := _all
_all:

# KBUILD_SRC is set on invocation of make in OBJ directory
# KBUILD_SRC is not intended to be used by the regular user (for now)
ifeq ($(KBUILD_SRC),)

# OK, Make called in directory where kernel src resides
# Do we want to locate output files in a separate directory?
ifeq ("$(origin O)", "command line")
  KBUILD_OUTPUT := $(O)
endif

ifeq ("$(origin W)", "command line")
  export KBUILD_ENABLE_EXTRA_GCC_CHECKS := $(W)
endif

# Cancel implicit rules on top Makefile
$(CURDIR)/Makefile Makefile: ;

ifneq ($(KBUILD_OUTPUT),)
# Invoke a second make in the output directory, passing relevant variables
# check that the output directory actually exists
saved-output := $(KBUILD_OUTPUT)
KBUILD_OUTPUT := $(shell cd $(KBUILD_OUTPUT) && /bin/pwd)
$(if $(KBUILD_OUTPUT),, \
     $(error output directory "$(saved-output)" does not exist))

PHONY += $(MAKECMDGOALS) sub-make

$(filter-out _all sub-make $(CURDIR)/Makefile, $(MAKECMDGOALS)) _all: sub-make
	$(Q)@:

sub-make: FORCE
	$(if $(KBUILD_VERBOSE:1=),@)$(MAKE) -C $(KBUILD_OUTPUT) \
	KBUILD_SRC=$(CURDIR) \
	-f $(CURDIR)/Makefile \
	$(filter-out _all sub-make,$(MAKECMDGOALS))

# Leave processing to above invocation of make
skip-makefile := 1
endif # ifneq ($(KBUILD_OUTPUT),)
endif # ifeq ($(KBUILD_SRC),)

# We process the rest of the Makefile if this is the final invocation of make
ifeq ($(skip-makefile),)

TARGET       := znus
TARGET_STAMP := .znus.done
STARGET      := znu
ISOIMAGE     := Znu.iso
# ---------------------------------------------------------------

# If building an external module we do not care about the all: rule
# but instead _all depend on modules
PHONY += all
_all: all

srctree		:= $(if $(KBUILD_SRC),$(KBUILD_SRC),$(CURDIR))
objtree		:= $(CURDIR)
src		:= $(srctree)
obj		:= $(objtree)

VPATH		:= $(srctree)

export srctree objtree VPATH

include $(srctree)/scripts/Makefile.module

CROSS_COMPILE	?= $(CONFIG_CROSS_COMPILE:"%"=%)

KCONFIG_CONFIG	?= .config
export KCONFIG_CONFIG

# SHELL used by kbuild
CONFIG_SHELL := $(shell if [ -x "$$BASH" ]; then echo $$BASH; \
	  else if [ -x /bin/bash ]; then echo /bin/bash; \
	  else echo sh; fi ; fi)

HOSTCC       = gcc
HOSTCXX      = g++
HOSTCFLAGS   = -Wall -Wno-unknown-warning-option -Wno-unused-variable -Wno-format-security -Wmissing-prototypes -Wstrict-prototypes -O2 -fomit-frame-pointer -Wno-discarded-qualifiers -Wno-dangling-pointer -Wno-format -Wno-missing-prototypes
HOSTCXXFLAGS = -O2

# Beautify output
# ---------------------------------------------------------------------------
#
# Normally, we echo the whole command before executing it. By making
# that echo $($(quiet)$(cmd)), we now have the possibility to set
# $(quiet) to choose other forms of output instead, e.g.
#
#         quiet_cmd_cc_o_c = Compiling $(RELDIR)/$@
#         cmd_cc_o_c       = $(CC) $(c_flags) -c -o $@ $<
#
# If $(quiet) is empty, the whole command will be printed.
# If it is set to "quiet_", only the short version will be printed. 
# If it is set to "silent_", nothing will be printed at all, since
# the variable $(silent_cmd_cc_o_c) doesn't exist.
#
# A simple variant is to prefix commands with $(Q) - that's useful
# for commands that shall be hidden in non-verbose mode.
#
#	$(Q)ln $@ :<
#
# If KBUILD_VERBOSE equals 0 then the above command will be hidden.
# If KBUILD_VERBOSE equals 1 then the above command is displayed.

ifeq ($(KBUILD_VERBOSE),1)
  quiet =
  Q =
else
  quiet=quiet_
  Q = @
endif

# If the user is running make -s (silent mode), suppress echoing of
# commands

# Extract only the short options from MAKEFLAGS, ignoring variable assignments
ifeq ($(filter 3.%,$(MAKE_VERSION)),)
    short-opts := $(firstword -$(MAKEFLAGS))
else
    short-opts := $(filter-out --%,$(MAKEFLAGS))
endif

ifneq ($(findstring s,$(short-opts)),)
    quiet=silent_
endif

export quiet Q KBUILD_VERBOSE


# Look for make include files relative to root of kernel src
MAKEFLAGS += --include-dir=$(srctree)

# We need some generic definitions (do not try to remake the file).
$(srctree)/scripts/Kbuild.include: ;
include $(srctree)/scripts/Kbuild.include
KBUILD_CMDFLAGS := 

# Make variables (CC, etc...)
#INSTALLKERNEL   = installkernel

ifneq ($(CONFIG_CLANG), y)
  AS      = $(CROSS_COMPILE)as
  LD      = $(CROSS_COMPILE)ld
  CC      = $(CROSS_COMPILE)gcc
  CXX     = $(CROSS_COMPILE)g++
  CPP     = $(CC) -E
  AR      = $(CROSS_COMPILE)ar
  NM      = $(CROSS_COMPILE)nm
  STRIP   = $(CROSS_COMPILE)strip
  OBJCOPY = $(CROSS_COMPILE)objcopy
  OBJDUMP = $(CROSS_COMPILE)objdump
else
  AS      = llvm-as
  LD      = ld.lld
  CC      = clang
  CXX     = clang++
  CPP     = $(CC) -E
  AR      = llvm-ar --format=gnu
  NM      = llvm-nm
  STRIP   = llvm-strip
  OBJCOPY = llvm-objcopy
  OBJDUMP = llvm-objdump
endif

# This is used for the generation of built-in.a
COMPAR		?= $(AR)

AWK		= awk
PERL		= perl
NASM		= nasm
LZ4		= lz4
ZSTD		= zstd
PV		= pv
XORRISO		= xorriso
MCOPY		= mcopy
MFORMAT		= mformat
MMD		= mmd
CPIO		= cpio
BISON		= bison
FLEX		= flex

ARCH		?= x86
ARCH_CFLAGS     ?= 
ARCH_LDFLAGS     ?= 

ifeq ($(CONFIG_CLANG), y)
ifeq ($(ARCH),arm64)
    ARCH_CFLAGS += --target=aarch64-elf
    ARCH_LDFLAGS += -m aarch64elf
else ifeq ($(ARCH),x86)
    ARCH_CFLAGS += --target=x86_64-elf
    ARCH_LDFLAGS += -m elf_x86_64
endif   
endif
ARCH_CFLAGS  += -I$(srctree)/arch/$(ARCH)/include

ifeq ($(ARCH),x86)
    ARCH_CFLAGS += -mno-mmx -mno-sse -mno-sse2 -mcmodel=large -mno-red-zone
endif

ifeq ($(ARCH),arm64)
    ARCH_CFLAGS += -march=armv8-a
    KBUILD_LDFLAGS += -fuse-ld=lld
endif

LINKER_SCRIPT_x86 := $(srctree)/scripts/linker.ld
LINKER_SCRIPT_arm64 := $(srctree)/arch/arm64/linker.ld
LINKER_SCRIPT := $(LINKER_SCRIPT_$(ARCH))

CHECKFLAGS     := -D__linux__ -Dlinux -D__STDC__ -Dunix -D__unix__ \
		  -Wbitwise -Wno-return-void $(CF)
CFLAGS_KERNEL	= -D__is_libk

ifdef KRNLDBG
CFLAGS_KERNEL   += -g -Og
CFLAGS_KERNEL   += -DKRNLDBG
endif

AFLAGS_KERNEL	=

# Use LINUXINCLUDE when you must reference the include/ directory.
# Needed to be compatible with the O= option
LINUXINCLUDE    := -Iinclude -DLOG_LEVEL=$(CONFIG_DEFAULT_LOGLEVEL) \
                   $(if $(KBUILD_SRC), -I$(srctree)/include) \
                   -include include/generated/autoconf.h

KBUILD_CPPFLAGS := -D__KERNEL__ -include $(srctree)/include/prelude.h
KBUILD_CPPFLAGS += -I$(srctree)/lib/libc/include -I$(srctree)/drivers/include -I$(srctree)/drivers/external/include

KBUILD_CFLAGS   := -Wall -Wno-unused-function -Wno-undef -Wno-array-compare -Wno-address-of-packed-member -Wno-infinite-recursion -Wno-unused-variable -Wno-format-truncation -Wno-misleading-indentation -Wno-undef -Wstrict-prototypes -Wno-trigraphs -Wfatal-errors \
		   -fno-strict-aliasing -fno-common -Wno-incompatible-pointer-types -fno-pic -fno-PIC -fno-PIE -fno-pie \
		   -Werror-implicit-function-declaration \
		   -Wno-format-security \
		   -fno-delete-null-pointer-checks -fno-sanitize=address \
		   $(EXTRA_CFLAGS) $(KBUILD_CMDFLAGS)

KBUILD_CFLAGS += $(ARCH_CFLAGS)

KBUILD_CXXFLAGS := $(KBUILD_CFLAGS) -fno-exceptions -fno-sanitize=vptr -I$(srctree)/include/cxx/include \
                   -fno-use-cxa-atexit -fno-threadsafe-statics -nostdinc++ \
                   -fno-unwind-tables -fno-asynchronous-unwind-tables

LDFLAGS += -nostdlib
LDFLAGS += -z max-page-size=0x1000 $(ARCH_LDFLAGS)

KBUILD_LDFLAGS += -z max-page-size=0x1000 -Wl,--no-relax -Wl,--emit-relocs $(ARCH_LDFLAGS)

KBUILD_AFLAGS_KERNEL :=
KBUILD_CFLAGS_KERNEL := -fno-stack-protector -fno-delete-null-pointer-checks -fno-strict-aliasing -fno-omit-frame-pointer
KBUILD_AFLAGS   := -D__ASSEMBLY__ -Xpreprocessor -P

# Read KERNELRELEASE from include/config/kernel.release (if it exists)
KERNELRELEASE = $(shell cat include/config/kernel.release 2> /dev/null)
KERNELVERSION = $(VERSION)$(if $(PATCHLEVEL),.$(PATCHLEVEL)$(if $(SUBLEVEL),.$(SUBLEVEL)))$(EXTRAVERSION)

export ARCH SRCARCH CONFIG_SHELL HOSTCC HOSTCFLAGS CROSS_COMPILE AS LD CC CXX
export CPP AR NM STRIP OBJCOPY OBJDUMP

export NASM LZ4 XORRISO MCOPY MFORMAT MMD CPIO
export BISON FLEX COMPAR

export MAKE AWK GENKSYMS INSTALLKERNEL PERL UTS_MACHINE
export HOSTCXX HOSTCXXFLAGS

export KBUILD_CPPFLAGS NOSTDINC_FLAGS LINUXINCLUDE OBJCOPYFLAGS LDFLAGS
export KBUILD_CXXFLAGS KBUILD_CFLAGS CFLAGS_KERNEL ARCH_CFLAGS LINKER_SCRIPT
export KBUILD_AFLAGS AFLAGS_KERNEL
export KBUILD_AFLAGS_KERNEL KBUILD_CFLAGS_KERNEL
export KBUILD_ARFLAGS
export KBUILD_LDFLAGS

# Files to ignore in find ... statements

RCS_FIND_IGNORE := \( -name SCCS -o -name BitKeeper -o -name .svn -o -name CVS -o -name .pc -o -name .hg -o -name .git \) -prune -o

kernelversion:
	@echo $(KERNELVERSION)

kernelrelease:
	@echo $(KERNELRELEASE)

# ===========================================================================
# Rules shared between *config targets and build targets

# Basic helpers built in scripts/
PHONY += scripts_basic
scripts_basic:
	$(Q)$(MAKE) $(build)=scripts/basic

# To avoid any implicit rule to kick in, define an empty command.
scripts/basic/%: scripts_basic ;

PHONY += outputmakefile
# outputmakefile generates a Makefile in the output directory, if using a
# separate output directory. This allows convenient use of make in the
# output directory.
outputmakefile:
ifneq ($(KBUILD_SRC),)
	$(Q)ln -fsn $(srctree) source
	$(Q)$(CONFIG_SHELL) $(srctree)/scripts/mkmakefile \
	    $(srctree) $(objtree) $(VERSION) $(PATCHLEVEL)
endif


# To make sure we do not include .config for any of the *config targets
# catch them early, and hand them over to scripts/kconfig/Makefile
# It is allowed to specify more targets when calling make, including
# mixing *config targets and build targets.
# For example 'make oldconfig all'.
# Detect when mixed targets is specified, and make a second invocation
# of make so .config is not included in this case either (for *config).

no-dot-config-targets := clean mrproper distclean \
			 cscope gtags TAGS tags help %docs check% coccicheck \
			 include/linux/version.h headers_% \
			 kernelversion %src-pkg

config-targets := 0
mixed-targets  := 0
dot-config     := 1

ifneq ($(filter $(no-dot-config-targets), $(MAKECMDGOALS)),)
	ifeq ($(filter-out $(no-dot-config-targets), $(MAKECMDGOALS)),)
		dot-config := 0
	endif
endif

ifneq ($(filter config %config,$(MAKECMDGOALS)),)
        config-targets := 1
        ifneq ($(filter-out config %config,$(MAKECMDGOALS)),)
                mixed-targets := 1
        endif
endif

ifeq ($(mixed-targets),1)
# ===========================================================================
# We're called with mixed targets (*config and build targets).
# Handle them one by one.

%:: FORCE
	$(Q)$(MAKE) -C $(srctree) KBUILD_SRC= $@

else
ifeq ($(config-targets),1)
# ===========================================================================
# *config targets only - make sure prerequisites are updated, and descend
# in scripts/kconfig to make the *config target

# Read arch specific Makefile to set KBUILD_DEFCONFIG as needed.
# KBUILD_DEFCONFIG may point out an alternative default configuration
# used for 'make defconfig'
#include $(srctree)/arch/$(SRCARCH)/Makefile
KBUILD_DEFCONFIG := $(if $(filter arm64,$(ARCH)),arm64_defconfig,defconfig)
export KBUILD_DEFCONFIG KBUILD_KCONFIG

config: scripts_basic outputmakefile FORCE
	$(Q)mkdir -p include/config
	$(Q)$(MAKE) $(build)=scripts/kconfig $@

%config: scripts_basic outputmakefile FORCE
	$(Q)mkdir -p include/config
	$(Q)$(MAKE) $(build)=scripts/kconfig $@

else


ifeq ($(dot-config),1)
# Read in config
-include include/config/auto.conf


# Read in dependencies to all Kconfig* files, make sure to run
# oldconfig if changes are detected.
-include include/config/auto.conf.cmd

# To avoid any implicit rule to kick in, define an empty command
$(KCONFIG_CONFIG) include/config/auto.conf.cmd: ;

# If .config is newer than include/config/auto.conf, someone tinkered
# with it and forgot to run make oldconfig.
# if auto.conf.cmd is missing then we are probably in a cleaned tree so
# we execute the config step to be sure to catch updated Kconfig files
include/config/%.conf: $(KCONFIG_CONFIG) include/config/auto.conf.cmd
	$(Q)$(MAKE) -f $(srctree)/Makefile silentoldconfig


else
# Dummy target needed, because used as prerequisite
include/config/auto.conf: ;
endif # $(dot-config)

LEGAL_OBJ := $(objtree)/scripts/temp/legal.o

$(LEGAL_OBJ): $(srctree)/LICENSE $(srctree)/NOTICE $(srctree)/scripts/mklegal.sh
	$(Q)mkdir -p $(objtree)/scripts/temp
	$(Q)bash $(srctree)/scripts/mklegal.sh $(srctree) $(LD)

include Kbuild

# The all: target is the default when no target is given on the
# command line.
# This allow a user to issue only 'make' to build a kernel including modules
# Defaults to vmlinux, but the arch makefile usually adds further targets
all: $(LEGAL_OBJ) $(need-gen-files) $(TARGET)

objs-y		:= kernel
objs-y		+= mm
objs-y		+= arch
ifeq ($(ARCH),x86)
objs-y		+= drivers
endif
libs-y		:= lib
ulibc-y		:= lib/ulibc

# init/ and user/* are not kbuild dirs; see user/init below
$(TARGET)-dirs	:= $(objs-y) $(libs-y) $(ulibc-y)
$(TARGET)-objs	:= $(patsubst %,%/built-in.a, $(objs-y))
$(TARGET)-libs	:= $(patsubst %,%/built-in.a, $(libs-y))
$(TARGET)-all	:= $($(TARGET)-objs) $($(TARGET)-libs) $(LEGAL_OBJ)

scripts/embsym/embsym: scripts/embsym/embsym.c
	@echo "  HOSTCC  $@"
	$(Q)$(HOSTCC) $(HOSTCFLAGS) scripts/embsym/embsym.c -o scripts/embsym/embsym

quiet_cmd_$(TARGET)_a = KRNLA   $@
      cmd_$(TARGET)_a = rm -f $@; $(AR) rcsT $@ \
      $($(TARGET)-libs) $($(TARGET)-objs) $(LEGAL_OBJS)

quiet_cmd_$(TARGET) = KRNLD   $@
      cmd_$(TARGET) = $(LD) -nostdlib -no-pie -z max-page-size=0x1000 --no-relax -o $@ \
      --whole-archive $(TARGET).a --no-whole-archive -T $(LINKER_SCRIPT)

quiet_cmd_syms = SYMS    $@
      cmd_syms = $(srctree)/scripts/gensyms $(TARGET) $(srctree) $(OBJCOPY) $(TARGET) $(AWK)

quiet_cmd_strip = STRIP   $@ -> $(STARGET)
      cmd_strip = $(OBJCOPY) --strip-debug $(TARGET) $(STARGET)

quiet_cmd_build_limine = LIMINE  scripts/limine
      cmd_build_limine = $(srctree)/scripts/mklimine.sh $(srctree) $(MFORMAT) $(MCOPY) # > /dev/null 2>&1

quiet_cmd_zinit = ZCFC    zinit config -> sysroot/etc/zinit.ccb
      cmd_zinit = mkdir -p $(srctree)/configs/sysroot/etc && if [ ! -x $(srctree)/scripts/basic/zcfc/zcfc ]; then cc -std=c17 -I$(srctree)/include -I$(srctree)/scripts/basic/zcfc/vendor/tomlc17/src -o $(srctree)/scripts/basic/zcfc/zcfc $(srctree)/scripts/basic/zcfc/main.c $(srctree)/lib/csexp.c $(srctree)/scripts/basic/zcfc/vendor/tomlc17/src/tomlc17.c -lm; fi && if [ -f $(srctree)/configs/zinit.rtm ]; then $(srctree)/scripts/basic/zcfc/zcfc build $(srctree)/configs/zinit.rtm -o $(srctree)/configs/sysroot/etc/zinit.ccb; elif [ -f $(srctree)/configs/zinit.toml ]; then $(srctree)/scripts/basic/zcfc/zcfc build $(srctree)/configs/zinit.toml -o $(srctree)/configs/sysroot/etc/zinit.ccb; fi

sysroot_bytes := $(shell du -sb $(srctree)/configs/sysroot 2>/dev/null | awk '{print $$1}')

quiet_cmd_cpio_lz4 = MKCPIO  initramfs.cpio (lz4)
      cmd_cpio_lz4 = (cd $(srctree)/configs/sysroot && find . -mindepth 1 -not -path './.git*' -not -name '.gitignore' -not -name '.gitkeep' | $(CPIO) --quiet -o -H newc | $(PV) -f -s $(sysroot_bytes) | $(LZ4) -9) > $(srctree)/configs/iso_root/boot/initramfs.cpio

quiet_cmd_cpio_zstd = MKCPIO  initramfs.cpio (zstd)
      cmd_cpio_zstd = (cd $(srctree)/configs/sysroot && find . -mindepth 1 -not -path './.git*' -not -name '.gitignore' -not -name '.gitkeep' | $(CPIO) --quiet -o -H newc | $(PV) -f -s $(sysroot_bytes) | $(ZSTD) -9) > $(srctree)/configs/iso_root/boot/initramfs.cpio

ISO_OUTPUTS :=

ifeq ($(CONFIG_ISO_MULTI),y)
    ISO_OUTPUTS += Znu.iso
endif
ifeq ($(CONFIG_ISO_BIOS),y)
    ISO_OUTPUTS += Znu.bios.iso
endif
ifeq ($(CONFIG_ISO_UEFI),y)
    ISO_OUTPUTS += Znu.uefi.iso
endif

EMPTY :=
SPACE := $(EMPTY) $(EMPTY)
COMMA := ,$(SPACE)
ISO_STR := $(subst $(SPACE),$(COMMA),$(strip $(ISO_OUTPUTS)))

ifeq ($(CONFIG_INITRAMFS_COMPRESS_ZSTD),y)
CPIO_CMD := cpio_zstd
else
CPIO_CMD := cpio_lz4
endif

quiet_cmd_mkiso = MKISO   $(STARGET) -> $(ISO_STR)
      cmd_mkiso = CONFIG_ISO_MULTI=$(CONFIG_ISO_MULTI) \
                  CONFIG_ISO_BIOS=$(CONFIG_ISO_BIOS) \
                  CONFIG_ISO_UEFI=$(CONFIG_ISO_UEFI) \
                  $(srctree)/scripts/mkiso.sh $(srctree) "Znu" $(XORRISO) > /dev/null 2>&1

quiet_cmd_mkyuki = MKYUKI yuki/Znu.efi
      cmd_mkyuki = $(srctree)/scripts/mkyuki.sh $(srctree) $(MFORMAT) $(MCOPY) $(MMD)

$(TARGET).a: scripts/embsym/embsym $($(TARGET)-all) user init FORCE
	$(call if_changed,$(TARGET)_a)

$(TARGET): $(TARGET).a FORCE 
	$(call if_changed,$(TARGET))
	$(call if_changed,syms)
	$(call if_changed,strip)
ifeq ($(CONFIG_GENERATE_ISO),y)
	$(call if_changed,build_limine)
	$(call if_changed,zinit)
	$(call if_changed,$(CPIO_CMD))
	$(call if_changed,mkiso)
endif
ifeq ($(CONFIG_MAKE_UKI),y)
	$(call if_changed,mkyuki)
endif
	@touch $(TARGET_STAMP)

# The actual objects are generated when descending, 
# make sure no implicit rule kicks in
$(filter-out $(LEGAL_OBJ),$(sort $($(TARGET)-all))): $($(TARGET)-dirs) ;

FAT32IMG := fat32.img

targets += $(FAT32IMG)

quiet_cmd_qemur = QEMU    $(ISOIMAGE)
      cmd_qemur = qemu-system-x86_64 -display gtk,zoom-to-fit=off -enable-kvm -cpu host -debugcon stdio -drive id=boot_cd,file=Znu.bios.iso,format=raw,if=none -device virtio-blk-pci,drive=boot_cd,bootindex=0 -device ich9-ahci,id=ahci -drive id=fat_disk,file=$(FAT32IMG),format=raw,if=none -device ide-hd,bus=ahci.0,drive=fat_disk -netdev user,id=net0 -device e1000,netdev=net0

quiet_cmd_fat32img = GEN     $(FAT32IMG)
      cmd_fat32img = $(srctree)/scripts/mkfat.sh $(srctree) $(MCOPY) > /dev/null 2>&1

$(FAT32IMG): $(srctree)/scripts/mkfat.sh FORCE
ifneq ($(CONFIG_GENERATE_ISO),y)
	$(error Cannot generate image because CONFIG_GENERATE_ISO is disabled)
endif
	$(call if_changed,fat32img)

PHONY += run
run: $(TARGET)
ifneq ($(CONFIG_GENERATE_ISO),y)
	$(error Cannot run QEMU because CONFIG_GENERATE_ISO is disabled)
endif
	$(Q)$(MAKE) $(FAT32IMG)
	$(call if_changed,qemur)

# Handle descending into subdirectories listed in $(vmlinux-dirs)
# Preset locale variables to speed up the build process. Limit locale
# tweaks to this spot to avoid wrong language settings when running
# make menuconfig etc.
# Error messages still appears in the original language

#PHONY += $(vmlinux-dirs)
#$(vmlinux-dirs): prepare scripts
# Dependencies between directories to prevent race conditions in parallel builds

# userspace via scripts/Makefile.user, after lib/ulibc
PHONY += user init
user: lib/ulibc
	$(Q)$(MAKE) -f $(srctree)/scripts/Makefile.user \
		srctree=$(srctree) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) user

init: lib/ulibc
	$(Q)$(MAKE) -f $(srctree)/scripts/Makefile.user \
		srctree=$(srctree) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) init

lib: lib/ulibc

PHONY += $($(TARGET)-dirs)
$($(TARGET)-dirs): scripts_basic $(need-gen-files)
	$(Q)$(MAKE) $(build)=$@

###
# Cleaning is done on three levels.
# make clean     Delete most generated files
#                Leave enough to build external modules
# make mrproper  Delete the current configuration, and all generated files
# make distclean Remove editor backup files, patch leftover files and the like

# Directories & files removed with 'make clean'
CLEAN_DIRS  += 
CLEAN_FILES +=	$(TARGET) $(TARGET_STAMP) $(STARGET) System.map yuki/Znu.efi yuki/ramdisk.img Znu.bios.iso Znu.uefi.iso Znu.iso configs/iso_root/boot/initramfs.cpio configs/iso_root/boot/kernel.bin configs/sysroot/bin/* scripts/embsym/embsym

# Directories & files removed with 'make mrproper'
MRPROPER_DIRS  += include/config include/generated lib/uacpi scripts/limine build/ $(CLEAN_DIRS) lib/uacpi/.uacpi_out lib/flanterm/.flt_out
MRPROPER_FILES += .config .config.old tags TAGS cscope* GPATH GTAGS GRTAGS GSYMS $(CLEAN_FILES) scripts/temp/*

# clean - Delete most, but leave enough to build external modules
#
clean: rm-dirs  := $(CLEAN_DIRS)
clean: rm-files := $(CLEAN_FILES)
clean-dirs      := $(addprefix _clean_, $($(TARGET)-dirs))

PHONY += $(clean-dirs) clean archclean user-clean
$(clean-dirs):
	$(Q)$(MAKE) $(clean)=$(patsubst _clean_%,%,$@)

user-clean:
	$(Q)$(MAKE) -f $(srctree)/scripts/Makefile.user \
		srctree=$(srctree) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) clean

clean: $(clean-dirs) user-clean
	$(call cmd,rmdirs)
	$(call cmd,rmfiles)
	@find . $(RCS_FIND_IGNORE) \
		\( -name '*.[oas]' -o -name '.*.cmd' \
		-o -name '.*.d' -o -name '.*.tmp' -o -name '*.mod.c' \
		-o -name modules.builtin -o -name '.tmp_*.o.*' -o -name '*.ko' \
		-o -name '*.gcno' \) -type f -print | xargs rm -f

# mrproper - Delete all generated files, including .config
#
mrproper: rm-dirs  := $(wildcard $(MRPROPER_DIRS))
mrproper: rm-files := $(wildcard $(MRPROPER_FILES))
mrproper-dirs      := $(addprefix _mrproper_, scripts)

PHONY += $(mrproper-dirs) mrproper
$(mrproper-dirs):
	$(Q)$(MAKE) $(clean)=$(patsubst _mrproper_%,%,$@)

mrproper: clean $(mrproper-dirs)
	$(call cmd,rmdirs)
	$(call cmd,rmfiles)

# distclean
#
PHONY += distclean
distclean: mrproper
	@find $(srctree) $(RCS_FIND_IGNORE) \
		\( -name '*.orig' -o -name '*.rej' -o -name '*~' \
		-o -name '*.bak' -o -name '#*#' -o -name '.*.orig' \
		-o -name '.*.rej' -o -size 0 \
		-o -name '*%' -o -name '.*.cmd' -o -name 'core' \) \
		-type f -print | xargs rm -f


# FIXME Should go into a make.lib or something
# ===========================================================================

quiet_cmd_rmdirs = $(if $(wildcard $(rm-dirs)),CLEAN   $(wildcard $(rm-dirs)))
      cmd_rmdirs = rm -rf $(rm-dirs)

quiet_cmd_rmfiles = $(if $(wildcard $(rm-files)),CLEAN   $(wildcard $(rm-files)))
      cmd_rmfiles = rm -f $(rm-files)

# Shorthand for $(Q)$(MAKE) -f scripts/Makefile.clean obj=dir
# Usage:
# $(Q)$(MAKE) $(clean)=dir
clean := -f $(if $(KBUILD_SRC),$(srctree)/)scripts/Makefile.clean obj



help:
	@echo  'Cleaning targets:'
	@echo  '  clean		  - Remove most generated files but keep the config and'
	@echo  '                    enough build support to build external modules'
	@echo  '  mrproper	  - Remove all generated files + config + various backup files'
	@echo  '  distclean	  - mrproper + remove editor backup and patch files'
	@echo  ''
	@echo  'Configuration targets:'
	@$(MAKE) -f $(srctree)/scripts/kconfig/Makefile help
	@echo  ''
	@echo  'Other generic targets:'
	@echo  '  all		  - Build all targets marked with [*]'
	@echo  '* $(TARGET)	  - Build the application'
	@echo  '  dir/            - Build all files in dir and below'
	@echo  '  run             - Run the application in QEMU'
	@echo  '  user            - Build user/* programs (scripts/Makefile.user)'
	@echo  '  init            - Build /bin/init (scripts/Makefile.user)'
	@echo  '  dir/file.[oisS] - Build specified target only'
	@echo  '  dir/file.lst    - Build specified mixed source/assembly target only'
	@echo  '                    (requires a recent binutils and recent build (System.map))'
	@echo  '  tags/TAGS	  - Generate tags file for editors'
	@echo  '  cscope	  - Generate cscope index'
	@echo  '  gtags           - Generate GNU GLOBAL index'
	@echo  '  kernelrelease	  - Output the release version string'
	@echo  '  kernelversion	  - Output the version stored in Makefile'
#	@$(MAKE) -f $(srctree)/scripts/Makefile.help checker-help
	@echo  ''
#	@echo  'Kernel packaging:'
#	@$(MAKE) $(build)=$(package-dir) help
	@echo  ''
#	@echo  'Documentation targets:'
#	@$(MAKE) -f $(srctree)/Documentation/DocBook/Makefile dochelp
	@echo  ''
	@echo  '  make V=0|1 [targets] 0 => quiet build (default), 1 => verbose build'
	@echo  '  make V=2   [targets] 2 => give reason for rebuild of target'
	@echo  '  make O=dir [targets] Locate all output files in "dir", including .config'
	@echo  '  make W=n   [targets] Enable extra gcc checks, n=1,2,3 where'
	@echo  '		1: warnings which may be relevant and do not occur too often'
	@echo  '		2: warnings which occur quite often but may still be relevant'
	@echo  '		3: more obscure warnings, can most likely be ignored'
	@echo  '		Multiple levels can be combined with W=12 or W=123'
	@echo  '  make RECORDMCOUNT_WARN=1 [targets] Warn about ignored mcount sections'
	@echo  ''
	@echo  'Execute "make" or "make all" to build all targets marked with [*] '
	@echo  'For further info see the ./README file'


endif #ifeq ($(config-targets),1)
endif #ifeq ($(mixed-targets),1)

endif	# skip-makefile

PHONY += FORCE
FORCE:

%.lst: FORCE
	$(Q)$(MAKE) -f $(srctree)/scripts/Makefile.build obj=$(patsubst %/,%,$(dir $@)) $@

# Declare the contents of the .PHONY variable as phony.  We keep that
# information in a variable so we can use it in if_changed and friends.
.PHONY: $(PHONY)
