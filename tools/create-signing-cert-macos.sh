#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Creates the self-signed code signing identity "ED Host Local Signing" in the default keychain, once.
# tools/package-macos.sh then signs with it, so that the screen recording permission survives new builds.
# The certificate is not added to the trusted ones; codesign does not need that.
set -eu

name="ED Host Local Signing"

if security find-identity -p codesigning | grep -qF "\"$name\""; then
    echo "the identity \"$name\" already exists: nothing to do"
    exit 0
fi
if security find-certificate -c "$name" >/dev/null 2>&1; then
    echo "a certificate \"$name\" exists without a usable private key: sort it out in Keychain Access" >&2
    exit 1
fi
keychain=$(security default-keychain | sed -e 's/^[[:space:]]*"//' -e 's/"[[:space:]]*$//')

umask 077
work=$(mktemp -d /tmp/ed-signing.XXXXXX) # 0700
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat >"$work/openssl.cnf" <<CNF
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $name
[ext]
basicConstraints = critical, CA:false
keyUsage = critical, digitalSignature
extendedKeyUsage = critical, codeSigning
CNF

# The system's LibreSSL: security cannot read the p12 files of newer OpenSSL releases.
openssl=/usr/bin/openssl
"$openssl" req -x509 -newkey rsa:2048 -nodes -days 3650 -config "$work/openssl.cnf" \
    -keyout "$work/key.pem" -out "$work/cert.pem"
ED_P12_PASSWORD=$("$openssl" rand -hex 24)
export ED_P12_PASSWORD
"$openssl" pkcs12 -export -name "$name" -inkey "$work/key.pem" -in "$work/cert.pem" \
    -passout env:ED_P12_PASSWORD -out "$work/identity.p12"

# -x: the private key cannot be exported again; -T: codesign uses it without asking.
security import "$work/identity.p12" -f pkcs12 -k "$keychain" -x -T /usr/bin/codesign -P "$ED_P12_PASSWORD"
echo "created \"$name\" in $keychain"
