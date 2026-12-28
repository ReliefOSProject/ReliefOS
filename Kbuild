# ReliefOS product Kbuild. Linux owns host/object actions and dependency files.
include $(srctree)/scripts/reliefos/Makefile.environment
include $(srctree)/scripts/reliefos/Makefile.parameters
include $(srctree)/scripts/reliefos/Makefile.logging
include $(srctree)/scripts/reliefos/Makefile.host
include $(srctree)/scripts/reliefos/Makefile.toolchain
include $(srctree)/scripts/reliefos/Makefile.config
include $(srctree)/scripts/reliefos/Makefile.kernel
include $(srctree)/scripts/reliefos/Makefile.headers
include $(srctree)/scripts/reliefos/Makefile.tool-identity
include $(srctree)/tools/host/Kbuild
include $(srctree)/system/installer/Kbuild
include $(srctree)/tests/integration/Kbuild
include $(srctree)/scripts/reliefos/Makefile.nls
include $(srctree)/scripts/reliefos/Makefile.grub
include $(srctree)/scripts/reliefos/Makefile.tests
ifneq ($(filter glibc-runtime glibc-boot glibc-apps glibc-installer glibc-sandbox,$(MAKECMDGOALS)),)
include $(srctree)/scripts/reliefos/Makefile.runtime
endif
ifeq ($(MAKECMDGOALS),glibc-ntfs)
include $(srctree)/scripts/reliefos/Makefile.ntfs
endif

.PHONY: kernel tools config-sync build-info
kernel: $(RELIEFOS_KERNEL_IMAGE) $(RELIEFOS_KERNEL_SYMBOLS)
tools: $(RELIEFOS_HOST_TOOLS)
config-sync: $(AUTOCONF_H)
build-info: $(BUILD_INFO_HEADER)
