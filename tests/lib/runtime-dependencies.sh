# Use distribution development packages. Arch packages mbedtls3 in a separate
# pkg-config directory; the other supported hosts use the normal host search.
if [ -d /usr/lib/mbedtls3/pkgconfig ]; then
    export PKG_CONFIG_PATH="/usr/lib/mbedtls3/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
crypto_cflags=$(pkg-config --cflags mbedtls mbedx509 mbedcrypto 2>/dev/null || :)
crypto_libs=$(pkg-config --libs mbedtls mbedx509 mbedcrypto 2>/dev/null || printf '%s' '-lmbedtls -lmbedx509 -lmbedcrypto')
sqlite_cflags=$(pkg-config --cflags sqlite3)
sqlite_libs=$(pkg-config --libs sqlite3)
