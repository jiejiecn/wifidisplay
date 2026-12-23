# SPDX-License-Identifier: GPL-3.0-only
# cmake -DINPUT=<file> -DOUTPUT=<header> -P hash.cmake: the installer knows the service program it installs.
file(SHA256 "${INPUT}" _hash)
file(WRITE "${OUTPUT}" "// SPDX-License-Identifier: GPL-3.0-only\n#pragma once\ninline constexpr char kServiceSha256[] = \"${_hash}\";\n")
