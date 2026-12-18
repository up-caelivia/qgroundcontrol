#!/usr/bin/env bash
set -euo pipefail

destination=$1

stage_library() {
    local library=$1 soname
    soname=$(objdump -p "$library" | awk '$1 == "SONAME" { print $2 }')
    if [[ -z "$soname" ]]; then
        echo "Cannot determine the runtime name of $library" >&2
        return 1
    fi
    if ! cmp -s "$library" "$destination/$soname"; then
        cp -L "$library" "$destination/$soname"
    fi
}

for package in libsecret-1 libcrypto libssl; do
    stage_library "$(pkg-config --variable=libdir "$package")/$package.so"
done

# Qt 5.15.2 kits built with OpenSSL 1.1 cannot load the OpenSSL 3 ABI.
openssl_dir=$(pkg-config --variable=libdir libssl)
if [[ -f "$openssl_dir/libssl.so.1.1" && -f "$openssl_dir/libcrypto.so.1.1" ]]; then
    stage_library "$openssl_dir/libssl.so.1.1"
    stage_library "$openssl_dir/libcrypto.so.1.1"
fi
