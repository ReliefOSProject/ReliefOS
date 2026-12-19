# ReliefOS build entry point.
#
# GNU Make owns the dependency graph, the parallel schedule and the incremental
# decisions. C helpers under tools/host/ perform data transforms only; short
# scripts under tools/build/ drive third-party builds. Nothing here shells out to
# a second scheduler. OS compilation runs no Python, Meson or Ninja; Sphinx
# serves only the separate documentation and Pages targets.
#
# Kbuild migration: Documentation/process/testing.rst

# --- GNU Make version ------------------------------------------------------
# Grouped targets ('&:') and the $(file) function both need 4.3.
reliefos_make_min := $(shell printf '4.3\n$(MAKE_VERSION)\n' | LC_ALL=C sort -V | head -n1)
ifeq ($(reliefos_make_min),4.3)
else
$(error GNU Make >= 4.3 is required, this is $(MAKE_VERSION))
endif

RELIEFOS_SRC := $(patsubst %/,%,$(dir $(realpath $(firstword $(MAKEFILE_LIST)))))
.DEFAULT_GOAL := help

# --- user-facing variables --------------------------------------------------
reliefos_arch_goals := doctor fetch fetch-check build all release userland runtime sdk \
	rootfs image image-vmdk iso image-iso installer rpr-testing pages \
	arch-doctor arch-fetch arch-build arch-kernel arch-rpr-testing arch-rootfs arch-image arch-installer
reliefos_run_goals := run run-debug run-only run-iso run-iso-only run-installer run-installer-only
reliefos_arch_goal := $(filter $(reliefos_arch_goals) $(reliefos_run_goals),$(MAKECMDGOALS))
# Serialise product stages sharing O; their container Kbuilds remain parallel.
# Native and product builds use separate ownership markers and output layouts.
ifneq ($(strip $(reliefos_arch_goal)),)
ifneq ($(filter-out help $(reliefos_arch_goals) $(reliefos_run_goals),$(MAKECMDGOALS)),)
$(error use a separate make invocation for native, documentation or cleanup targets)
endif
.NOTPARALLEL:
endif
ifneq ($(filter clean distclean,$(MAKECMDGOALS)),)
ifneq ($(filter-out help clean distclean,$(MAKECMDGOALS)),)
$(error use a separate make invocation for cleanup)
endif
endif
ifneq ($(filter glibc-runtime glibc-boot glibc-apps glibc-installer glibc-ntfs glibc-sandbox,$(MAKECMDGOALS)),)
ifneq ($(words $(MAKECMDGOALS)),1)
$(error build each internal glibc target in its own make invocation)
endif
endif
# ARCH, PROFILE and O may come from the command line or from these defaults
# only. An inherited environment value is ignored on purpose: an unrelated shell
# setting must not silently change what gets built (plan section 6.2).
ifneq ($(origin ARCH),command line)
override ARCH := x86_64
endif
ifneq ($(origin PROFILE),command line)
override PROFILE := release
endif
ifneq ($(origin O),command line)
override O := $(RELIEFOS_SRC)/out/$(if $(or $(reliefos_arch_goal),$(filter help clean distclean,$(MAKECMDGOALS)),$(if $(MAKECMDGOALS),,1)),arch-root/)$(ARCH)/$(PROFILE)
endif

V ?= 0
CPUS ?=
MEMORY ?=
# Kernel-only suffixes; an empty default leaves the standalone kernel's
# Makefile defaults in effect. Package release versions remain numeric.
EXTRAVERSION ?=
LOCALVERSION ?=
SOURCE_DATE_EPOCH ?= $(shell git -C $(RELIEFOS_SRC) show -s --format=%ct HEAD 2>/dev/null || echo 0)
TOOLCHAIN ?= $(RELIEFOS_SRC)/configs/toolchains/llvm-x86_64.mk

O := $(patsubst %/,%,$(O))

# --- input validation -------------------------------------------------------
# The supported character set is enumerated rather than promising arbitrary
# paths: Make word splitting, shell quoting and the generated manifests all break
# on the rejected set, so failing here is far cheaper than failing mid-build.
RELIEFOS_ALLOWED_CHARS := a b c d e f g h i j k l m n o p q r s t u v w x y z \
	A B C D E F G H I J K L M N O P Q R S T U V W X Y Z \
	0 1 2 3 4 5 6 7 8 9 . _ / -
RELIEFOS_TOOL_SAFE_CHARS := $(RELIEFOS_ALLOWED_CHARS) + = : @
reliefos_empty :=
reliefos_space := $(reliefos_empty) $(reliefos_empty)
reliefos_comma := ,

# $(call strip_allowed,text,chars): keep only characters outside the allow-list.
strip_allowed = $(if $(2),$(call strip_allowed,$(subst $(firstword $(2)),,$(1)),$(wordlist 2,9999,$(2))),$(1))

reliefos_suffix_residual := $(call strip_allowed,$(EXTRAVERSION)$(LOCALVERSION),$(filter-out /,$(RELIEFOS_ALLOWED_CHARS)) +)
ifneq ($(reliefos_suffix_residual),)
$(error EXTRAVERSION and LOCALVERSION accept only A-Z a-z 0-9 . _ + -)
endif

ifeq ($(O),)
$(error O= must not be empty; it names this build's output directory)
endif
ifneq ($(words $(O)),1)
$(error O='$(O)' is unsupported: whitespace and newlines are not accepted in an output path)
endif
reliefos_O_residual := $(call strip_allowed,$(O),$(RELIEFOS_ALLOWED_CHARS))
ifneq ($(reliefos_O_residual),)
$(error O='$(O)' is unsupported: offending characters are [$(reliefos_O_residual)]; accepted are A-Z a-z 0-9 . _ / -)
endif
# Compare absolute paths: `O=.` and `O=<src>` are the same refusal. O has already
# been restricted to a safe character set above, so quoting here cannot be escaped.
reliefos_O_absolute := $(shell realpath -m -- '$(O)' 2>/dev/null || printf '%s' '$(O)')
# Resolve child overrides before the native Kbuild instance changes into O.
reliefos_kernel_path_keys := RELIEFNT_DIR RELIEFNT_O
reliefos_kernel_path_unsafe := $(foreach key,$(reliefos_kernel_path_keys),$(call strip_allowed,$($(key)),$(RELIEFOS_ALLOWED_CHARS)))
ifneq ($(strip $(reliefos_kernel_path_unsafe)),)
$(error kernel checkout/output paths accept only A-Z a-z 0-9 . _ / -)
endif
reliefos_kernel_path_args := $(foreach key,$(reliefos_kernel_path_keys),$(if $(strip $($(key))),$(key)='$(abspath $($(key)))'))
ifeq ($(reliefos_O_absolute),/)
$(error refusing / as the output directory)
endif
ifeq ($(reliefos_O_absolute),$(RELIEFOS_SRC))
$(error refusing the source root as the output directory (O='$(O)'))
endif
ifneq ($(filter $(ARCH),x86_64),)
else
$(error unsupported ARCH '$(ARCH)'; this build supports ARCH=x86_64)
endif
ifneq ($(filter $(PROFILE),debug release),)
else
$(error unsupported PROFILE '$(PROFILE)'; use PROFILE=debug or PROFILE=release)
endif

# Reject misspelled configuration overrides before any output is created.
reliefos_config_symbols := $(shell awk '$$1 == "config" || $$1 == "menuconfig" { print "CONFIG_" $$2 }' $(RELIEFOS_SRC)/Kconfig)
reliefos_config_cli := $(foreach key,$(filter CONFIG_%,$(.VARIABLES)),$(if $(filter command line,$(origin $(key))),$(key)))
reliefos_config_unknown := $(filter-out CONFIG_SHELL $(reliefos_config_symbols),$(reliefos_config_cli))
ifneq ($(strip $(reliefos_config_unknown)),)
$(error unknown configuration override: $(reliefos_config_unknown))
endif

# A document or native Kbuild output has a checkout-specific ownership marker.
RELIEFOS_O_MARKER := $(O)/.reliefos-out
export RELIEFOS_BUILD_OWNER

# --- same-output-directory mutual exclusion ---------------------------------
# Two top-level makes sharing one O would race on objects, generated headers and
# command records, so one of them has to be refused outright (plan section 6.3).
# Different O directories are independent and may build concurrently.
#
# The owner is the make process that acquired the lock, and the token names the
# output directory it owns: RELIEFOS_BUILD_OWNER is "<pid>.<start ticks>:<absolute O>".
# A nested make for that same directory inherits it, so recursive build
# invocations do not refuse their own outer build. A nested
# make for a different directory acquires its own lock, so a test suite that
# spawns builds still gets real exclusion for the trees it creates.
#
# Three cases skip acquisition: dry runs and `make -q` (they promise no output,
# and refusing them would make `make -n` depend on unrelated builds), and goals
# that write nothing at all -- a bare `make` and `make help` must keep working
# while a build is running elsewhere, and must not create the output tree.
# Arch entry points do not delegate to host Kbuild or take its PID-based lock.
# Only the container can run native Kbuild in an owned Arch output directory.
ifneq ($(filter-out help clean distclean $(reliefos_arch_goals) $(reliefos_run_goals),$(MAKECMDGOALS)),)
ifneq ($(abspath $(O)),$(reliefos_O_absolute))
$(error refusing a symlink in the native output path '$(O)')
endif
ifneq ($(wildcard $(reliefos_O_absolute)/.reliefos-arch-root),)
ifneq ($(reliefos_O_absolute),/reliefos-build)
$(error '$(O)' is an Arch build output; use the arch targets or choose another O)
endif
endif
endif
reliefos_read_only_goals := help clean distclean $(reliefos_arch_goals) $(reliefos_run_goals)
reliefos_lock_not_needed :=
ifeq ($(MAKECMDGOALS),)
reliefos_lock_not_needed := 1
else ifeq ($(words $(filter $(reliefos_read_only_goals),$(MAKECMDGOALS))),$(words $(MAKECMDGOALS)))
reliefos_lock_not_needed := 1
endif
reliefos_lock_dir := $(O)/.build-lock
reliefos_lock_skip := \
	$(if $(findstring n,$(firstword -$(MAKEFLAGS))),1)\
	$(if $(findstring q,$(firstword -$(MAKEFLAGS))),1)\
	$(reliefos_lock_not_needed)
ifeq ($(strip $(reliefos_lock_skip)),)
RELIEFOS_BUILD_OWNER := $(shell sh $(RELIEFOS_SRC)/scripts/build-lock.sh acquire \
	$(reliefos_lock_dir) $(reliefos_O_absolute))
ifeq ($(RELIEFOS_BUILD_OWNER),)
$(error refusing to build: '$(O)' is already being built by another make)
endif
export RELIEFOS_BUILD_OWNER
endif

# The source entry validates inputs and delegates compilation to Kbuild.
ifeq ($(V),1)
Q :=
else
Q := @
endif
include $(RELIEFOS_SRC)/scripts/reliefos/Makefile.product

.PHONY: help clean distclean htmldocs gettext gettext-check __kbuild
help:
	@O='$(O)' ARCH='$(ARCH)' PROFILE='$(PROFILE)' sh $(RELIEFOS_SRC)/scripts/help.sh

clean distclean:
	@O='$(abspath $(O))' SRC='$(RELIEFOS_SRC)' KEEP_CONFIG=$(if $(filter clean,$@),1,0) \
	    sh $(RELIEFOS_SRC)/scripts/clean.sh

SPHINXBUILD ?= sphinx-build
SPHINXOPTS ?=
DOCS_PYTHON ?=
RELIEFOS_DOCS_I18N_INPUTS := $(RELIEFOS_SRC)/scripts/docs-python.sh \
	$(RELIEFOS_SRC)/scripts/update-doc-translations.py \
	$(RELIEFOS_SRC)/Documentation/locale/identical.json
$(RELIEFOS_O_MARKER):
	$(Q)mkdir -p $(O)
	$(Q)printf 'reliefos-build-out version=1 root=%s\n' '$(RELIEFOS_SRC)' > $@.tmp
	$(Q)mv -f $@.tmp $@

htmldocs: $(RELIEFOS_O_MARKER) $(RELIEFOS_SRC)/scripts/build-docs.sh $(RELIEFOS_DOCS_I18N_INPUTS)
	$(Q)SPHINXBUILD='$(SPHINXBUILD)' SPHINXOPTS='$(SPHINXOPTS)' DOCS_PYTHON='$(DOCS_PYTHON)' \
	    sh $(RELIEFOS_SRC)/scripts/build-docs.sh $(RELIEFOS_SRC)/Documentation $(O)/Documentation/html

gettext gettext-check: $(RELIEFOS_O_MARKER) $(RELIEFOS_DOCS_I18N_INPUTS)
	$(Q)SPHINXBUILD='$(SPHINXBUILD)' SPHINXOPTS='$(SPHINXOPTS)' DOCS_PYTHON='$(DOCS_PYTHON)' \
	    sh $(RELIEFOS_SRC)/scripts/docs-python.sh $(RELIEFOS_SRC)/scripts/update-doc-translations.py \
	    --output $(O)/Documentation/gettext $(if $(filter gettext-check,$@),--check)

reliefos_goals := $(filter-out help clean distclean htmldocs gettext gettext-check $(reliefos_arch_goals) $(reliefos_run_goals),$(MAKECMDGOALS))
reliefos_kbuild_goals := $(patsubst $(reliefos_O_absolute)/%,%,$(patsubst $(O)/%,%,$(reliefos_goals)))
ifneq ($(strip $(reliefos_goals)),)
.PHONY: $(reliefos_goals)
$(reliefos_goals): __kbuild ;
endif

# Inspection never creates O or configures a tree.
ifneq ($(strip $(reliefos_lock_skip)$(findstring t,$(firstword -$(MAKEFLAGS)))),)
ifneq ($(strip $(reliefos_goals)),)
ifeq ($(wildcard $(reliefos_O_absolute)),)
$(error initialize this output with make O=$(O) defconfig before -n/-q)
endif
endif
endif

# HOSTCC is a whitespace-separated command with optional wrapper/driver words.
# Keep its syntax shell-safe before interpolating the words into the native
# command, then hash every command word that resolves to a file so launcher and
# wrapped-driver replacements both invalidate .cmd records.
reliefos_hostcc_command := $(if $(strip $(HOSTCC)),$(HOSTCC),cc)
ifneq ($(findstring $(reliefos_comma),$(reliefos_hostcc_command)),)
$(error HOSTCC does not support comma characters; use simple command words and arguments)
endif
reliefos_hostcc_residual := $(call strip_allowed,$(subst $(reliefos_space),,$(reliefos_hostcc_command)),$(RELIEFOS_TOOL_SAFE_CHARS))
ifneq ($(strip $(reliefos_hostcc_residual)),)
$(error HOSTCC contains unsupported shell characters: [$(reliefos_hostcc_residual)]; use simple command words and arguments)
endif
# Include the actual host compiler identity in native saved commands. This
# covers in-place tool replacement even when the command path and flags match.
# It is evaluated only for build delegation, never by help/doctor.
reliefos_hostcc_fingerprint = $(shell sh $(RELIEFOS_SRC)/scripts/reliefos/hostcc-identity.sh $(reliefos_hostcc_command))
reliefos_native_hostcc = env RELIEFOS_HOST_COMPILER_ID=$(reliefos_hostcc_fingerprint) $(reliefos_hostcc_command)

__kbuild:
ifneq ($(strip $(reliefos_kbuild_goals)),)
	$(Q)mkdir -p '$(reliefos_O_absolute)'
	$(Q)test -f '$(RELIEFOS_O_MARKER)' || printf 'reliefos-build-out version=1 root=%s\n' '$(RELIEFOS_SRC)' > '$(RELIEFOS_O_MARKER)'
	+$(Q)CONFIG_SHELL=/bin/sh AWK=awk srctree='$(RELIEFOS_SRC)' objtree=. VPATH='$(RELIEFOS_SRC)' \
	    $(MAKE) --no-print-directory -rR -C '$(reliefos_O_absolute)' \
	    -f '$(RELIEFOS_SRC)/scripts/Makefile.port' -f '$(RELIEFOS_SRC)/scripts/Makefile.build' \
	    obj=scripts/basic KBUILD_HOSTCFLAGS='-O2 -I$(RELIEFOS_SRC)/scripts/include' \
	    HOSTCC='$(reliefos_native_hostcc)'
endif
	+$(Q)CONFIG_SHELL=/bin/sh AWK=awk srctree='$(RELIEFOS_SRC)' objtree=. VPATH='$(RELIEFOS_SRC)' \
	    RELIEFOS_SRC='$(RELIEFOS_SRC)' ARCH='$(ARCH)' PROFILE='$(PROFILE)' \
	    SOURCE_DATE_EPOCH='$(SOURCE_DATE_EPOCH)' TOOLCHAIN='$(TOOLCHAIN)' \
	    $(MAKE) --no-print-directory -rR -C '$(reliefos_O_absolute)' \
	    -f '$(RELIEFOS_SRC)/scripts/Makefile.port' -f '$(RELIEFOS_SRC)/scripts/Makefile.build' \
	    obj=. KBUILD_BUILTIN=1 HOSTCC='$(reliefos_native_hostcc)' $(reliefos_kernel_path_args) $(reliefos_kbuild_goals)

# The source Makefile itself is never an implicit product.
$(firstword $(MAKEFILE_LIST)): ;
