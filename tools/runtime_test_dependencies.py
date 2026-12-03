"""Host-test linkage to the distribution's native development libraries."""
import os
from pathlib import Path
import shlex
import subprocess

# Use libc's sys/mount.h declarations without the conflicting guest MNT_* macros.
# Keep ReliefNT's UAPI ahead of system headers for its prefixed fcntl ABI.
INSTALLER_HOST_INCLUDES = [
    "-DRELIEFOS_UAPI_LINUX_MOUNT_H", "-Ikernel/reliefnt/include",
    "-Ikernel/reliefnt/include/uapi", "-idirafter", "include",
    "-idirafter", "userland/runtime/include",
]


def crypto_flags(*libraries):
    """Locate host Mbed TLS, including Arch's separate mbedtls3 directory."""
    libraries = libraries or ("mbedcrypto",)
    environment = os.environ.copy()
    arch_pkgconfig = Path("/usr/lib/mbedtls3/pkgconfig")
    if arch_pkgconfig.is_dir():
        environment["PKG_CONFIG_PATH"] = os.pathsep.join(
            filter(None, (str(arch_pkgconfig), environment.get("PKG_CONFIG_PATH")))
        )
    try:
        result = subprocess.run(["pkg-config", "--cflags", "--libs", *libraries],
                                env=environment, capture_output=True, text=True, check=True)
    except (FileNotFoundError, subprocess.CalledProcessError):
        return [*("-l" + name for name in libraries), "-pthread"]
    flags = shlex.split(result.stdout)
    runtime_paths = ["-Wl,-rpath," + flag[2:] for flag in flags if flag.startswith("-L/")]
    return [*flags, *runtime_paths, "-pthread"]
