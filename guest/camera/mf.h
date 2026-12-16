// Media Foundation and kernel-streaming headers in the order they need, plus
// the error-checking macro used throughout the camera DLL.
#pragma once

#include <winsock2.h>
#include <windows.h>

#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include "common/log.h"

// The DLL runs inside the Windows camera service where nothing can be
// debugged interactively, so every failed call is logged with its location.
#define CT_RETURN_IF_FAILED(expression)                                              \
    do {                                                                             \
        const HRESULT ctResult_ = (expression);                                      \
        if (FAILED(ctResult_)) {                                                     \
            ::cameratunnel::Log("%s:%d  %s failed: 0x%08lX", __FUNCTION__, __LINE__, \
                                #expression, static_cast<unsigned long>(ctResult_)); \
            return ctResult_;                                                        \
        }                                                                            \
    } while (0)
