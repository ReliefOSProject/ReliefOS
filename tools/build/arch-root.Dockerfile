# Official x86_64 Arch build userspace. Package signatures use the base image's
# pacman.conf and Arch keyring; never turn them off to work around a mirror.
ARG ARCH_BASE_REGISTRY=docker.io
FROM ${ARCH_BASE_REGISTRY}/library/archlinux@sha256:d4594bb2300cba11f41c2f27923eb56f63d9988909c402f9c95517d1e362c899
RUN pacman -Syu --noconfirm --needed gcc make clang lld llvm compiler-rt bison flex diffutils git \
    glibc pam libxcrypt libpng mbedtls3 pkgconf fakeroot binutils kmod \
    && pacman -Scc --noconfirm
# Keep the native toolchain layer reusable. Refresh and upgrade in the same
# transaction when installing Rust, rather than partially upgrading Arch.
RUN pacman -Syu --noconfirm --needed rust && pacman -Scc --noconfirm
# st builds against the same official X11 libraries used in the guest.
RUN pacman -Syu --noconfirm --needed libx11 libxft && pacman -Scc --noconfirm
# Self-developed graphical applications use the distribution's FLTK ABI.
RUN pacman -Syu --noconfirm --needed fltk glib2 cairo freetype2 ffmpeg sqlite alsa-lib && pacman -Scc --noconfirm
# Offline disk composition uses upstream filesystem and BIOS/UEFI tools.
RUN pacman -Syu --noconfirm --needed grub dosfstools mtools e2fsprogs util-linux qemu-img xorriso patch texinfo python cpio gzip zstd \
    && pacman -Scc --noconfirm
# Prefer Arch's geo mirror for the build container and offline installer cache.
RUN printf 'Server = https://geo.mirror.pkgbuild.com/$repo/os/$arch\nServer = https://mirrors.tuna.tsinghua.edu.cn/archlinux/$repo/os/$arch\n' > /etc/pacman.d/mirrorlist
# Driver builds need the SDK. Installing the server here would also select the
# distribution's libinput driver, which can lag a new server ABI.
RUN pacman -Syu --noconfirm --needed pango gdk-pixbuf2 json-c librsvg libcups libarchive libxml2 \
    xorg-server-devel libinput libevdev libxi mtdev && pacman -Scc --noconfirm
# The NTFS daemon uses the libfuse3 low-level API.
RUN pacman -Syu --noconfirm --needed fuse3 && pacman -Scc --noconfirm

# The live installer keeps its large runtime on read-only SquashFS media.
RUN pacman -Syu --noconfirm --needed squashfs-tools && pacman -Scc --noconfirm

# ReliefShare uses upstream HTTP and QR encoders from signed packages.
RUN pacman -Syu --noconfirm --needed libmicrohttpd qrencode && pacman -Scc --noconfirm
