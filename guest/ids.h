// Identity of the virtual camera, shared by the camera DLL and the setup tool.
#pragma once

#include <guiddef.h>

namespace cameratunnel {

// {81B6B2C1-1DFC-4739-B30E-BFE030910C63}
inline constexpr GUID kCameraClsid =
    {0x81B6B2C1, 0x1DFC, 0x4739, {0xB3, 0x0E, 0xBF, 0xE0, 0x30, 0x91, 0x0C, 0x63}};
inline constexpr wchar_t kCameraClsidString[] = L"{81B6B2C1-1DFC-4739-B30E-BFE030910C63}";

// The name apps in the VM show for the camera.
inline constexpr wchar_t kCameraName[] = L"NVIDIA Broadcast (Host)";

}  // namespace cameratunnel
