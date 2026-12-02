====================
glibc 应用开发
====================

在仓库根执行 ``make fetch`` 和 ``make sdk``。开发包在
``O/packages/arch/``，实际文件名记录于 ``libreliefos-current``。
安装后头文件在 ``/usr/include/reliefos/``，共享库在 ``/usr/lib/``，
SONAME 为 ``libreliefos.so.2``。开发包同时包含链接器使用的
``libreliefos.so`` 符号链接。

在 ReliefOS 或隔离的 Arch/glibc 开发环境中使用 GCC 或 Clang。
在软件包来自已签名 RPR 时，通过 ``pacman -S libreliefos`` 安装。
从本地签名发布构建到 sysroot 和软件包验证的步骤见 :doc:`building`。

使用 ReliefOS 接口的 C 应用包含相应 ``<reliefos/...>`` 头并链接
``-lreliefos``。POSIX 接口直接使用 glibc 标准头与库。应用若直接引用
zlib、libpng、SQLite、X11 或其他共享库，应按其开发文档显式链接该库。

自研程序仍从根 Makefile 进入 Kbuild。添加程序时在本目录的 Kbuild
声明对象，在 ``tools/build/arch-applications.list`` 和对应 PKGBUILD
声明需要交付的包与依赖。接口归属见 :doc:`../userspace-api/abi`。
