// SPDX-License-Identifier: GPL-3.0-only
// What h264_transform.cpp uses and mingw-w64 lacks; only check-windows-syntax.sh includes this.
#pragma once

#include <windows.h>

#include <mfapi.h>
#include <mftransform.h>

extern const GUID MFT_ENUM_ADAPTER_LUID;
extern "C" HRESULT WINAPI MFTEnum2(GUID category, UINT32 flags, const MFT_REGISTER_TYPE_INFO* input,
                                   const MFT_REGISTER_TYPE_INFO* output, IMFAttributes* attributes,
                                   IMFActivate*** activate, UINT32* count);
