// Test harness for cameratunnel-guest.dll (developer tool, not shipped).
//
// Loads the DLL directly, without registering it or involving the Windows
// camera service, and reads from its media source with a Source Reader.
//
//   source-test [seconds] [typeIndex] [--allocator]
//
// --allocator hands the source a video sample allocator the way the camera
// service does; without it the source's own-sample fallback is exercised.
// The last frame is written as raw NV12 to source-test.nv12.
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

#include "guest/ids.h"

using Microsoft::WRL::ComPtr;
using namespace cameratunnel;

namespace {

#define CHECK(expression)                                                             \
    do {                                                                              \
        const HRESULT checkResult_ = (expression);                                    \
        if (FAILED(checkResult_)) {                                                   \
            printf("FAILED: %s -> 0x%08lX\n", #expression,                            \
                   static_cast<unsigned long>(checkResult_));                         \
            return 1;                                                                 \
        }                                                                             \
    } while (0)

template <typename T>
void Has(IUnknown* object, const char* name) {
    ComPtr<T> p;
    printf("  %-28s %s\n", name, SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&p))) ? "yes" : "NO");
}

int Run(double seconds, int typeIndex, bool useAllocator) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    std::wstring dllPath = path;
    dllPath = dllPath.substr(0, dllPath.find_last_of(L'\\') + 1) + L"cameratunnel-guest.dll";
    const HMODULE dll = LoadLibraryW(dllPath.c_str());
    if (!dll) {
        printf("FAILED: cannot load %ls (error %lu)\n", dllPath.c_str(), GetLastError());
        return 1;
    }
    const auto getClassObject =
        reinterpret_cast<LPFNGETCLASSOBJECT>(GetProcAddress(dll, "DllGetClassObject"));
    if (!getClassObject) {
        printf("FAILED: DllGetClassObject is not exported\n");
        return 1;
    }

    ComPtr<IClassFactory> factory;
    ComPtr<IMFActivate> activate;
    ComPtr<IMFMediaSource> source;
    CHECK(getClassObject(kCameraClsid, IID_PPV_ARGS(&factory)));
    CHECK(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activate)));
    CHECK(activate->ActivateObject(IID_PPV_ARGS(&source)));

    printf("interfaces on the source:\n");
    Has<IMFMediaSourceEx>(source.Get(), "IMFMediaSourceEx");
    Has<IMFGetService>(source.Get(), "IMFGetService");
    Has<IKsControl>(source.Get(), "IKsControl");
    Has<IMFSampleAllocatorControl>(source.Get(), "IMFSampleAllocatorControl");

    ComPtr<IMFMediaSourceEx> sourceEx;
    ComPtr<IMFAttributes> sourceAttributes;
    ComPtr<IMFAttributes> streamAttributes;
    CHECK(source.As(&sourceEx));
    CHECK(sourceEx->GetSourceAttributes(&sourceAttributes));
    CHECK(sourceEx->GetStreamAttributes(0, &streamAttributes));
    UINT32 count = 0, streamId = 99, shared = 0;
    GUID category{};
    sourceAttributes->GetCount(&count);
    streamAttributes->GetUINT32(MF_DEVICESTREAM_STREAM_ID, &streamId);
    streamAttributes->GetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, &shared);
    streamAttributes->GetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, &category);
    printf("source attributes: %u; stream id %u, shared %u, category is capture pin: %s\n", count,
           streamId, shared, category == PINNAME_VIDEO_CAPTURE ? "yes" : "NO");

    ComPtr<IMFVideoSampleAllocatorEx> allocator;
    if (useAllocator) {
        ComPtr<IMFSampleAllocatorControl> control;
        CHECK(source.As(&control));
        CHECK(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator)));
        CHECK(control->SetDefaultAllocator(0, allocator.Get()));
        printf("allocator handed to the source\n");
    }

    ComPtr<IMFSourceReader> reader;
    CHECK(MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader));
    const DWORD video = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

    printf("advertised formats:\n");
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(video, i, &type))) break;
        UINT32 w = 0, h = 0, num = 0, den = 1;
        GUID subtype{};
        MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h);
        MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den);
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        printf("  [%lu] %ux%u, %u/%u fps, %s\n", i, w, h, num, den,
               subtype == MFVideoFormat_NV12 ? "NV12" : "other");
        if (static_cast<int>(i) == typeIndex) CHECK(reader->SetCurrentMediaType(video, nullptr, type.Get()));
    }
    CHECK(reader->SetStreamSelection(video, TRUE));

    ComPtr<IMFMediaType> current;
    UINT32 width = 0, height = 0;
    CHECK(reader->GetCurrentMediaType(video, &current));
    CHECK(MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height));
    printf("reading %ux%u for %.0f s...\n", width, height, seconds);

    ComPtr<IMFSample> last;
    uint64_t samples = 0;
    LONGLONG firstTime = 0, lastTime = 0;
    const ULONGLONG started = GetTickCount64();
    while (GetTickCount64() - started < static_cast<ULONGLONG>(seconds * 1000)) {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG time = 0;
        ComPtr<IMFSample> sample;
        CHECK(reader->ReadSample(video, 0, &streamIndex, &flags, &time, &sample));
        if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) {
            printf("FAILED: reader flags 0x%lX\n", flags);
            return 1;
        }
        if (!sample) continue;
        if (samples == 0) firstTime = time;
        lastTime = time;
        ++samples;
        last = sample;
    }
    if (samples < 2 || !last) {
        printf("FAILED: only %llu samples\n", static_cast<unsigned long long>(samples));
        return 1;
    }

    ComPtr<IMFMediaBuffer> buffer;
    CHECK(last->ConvertToContiguousBuffer(&buffer));
    BYTE* data = nullptr;
    DWORD length = 0;
    CHECK(buffer->Lock(&data, nullptr, &length));
    const size_t lumaBytes = static_cast<size_t>(width) * height;
    uint64_t lumaSum = 0, chromaSum = 0;
    for (size_t i = 0; i < lumaBytes && i < length; ++i) lumaSum += data[i];
    for (size_t i = lumaBytes; i < length; ++i) chromaSum += data[i];
    FILE* out = nullptr;
    if (fopen_s(&out, "source-test.nv12", "wb") == 0 && out) {
        fwrite(data, 1, length, out);
        fclose(out);
    }
    buffer->Unlock();

    const double span = (lastTime - firstTime) / 1e7;
    printf("RESULT: %llu samples, %.1f fps by timestamps, buffer %lu bytes (expected %zu), "
           "average luma %.1f, average chroma %.1f\n",
           static_cast<unsigned long long>(samples), span > 0 ? (samples - 1) / span : 0.0, length,
           lumaBytes * 3 / 2, static_cast<double>(lumaSum) / lumaBytes,
           length > lumaBytes ? static_cast<double>(chromaSum) / (length - lumaBytes) : 0.0);

    reader.Reset();  // the reader shuts the source down when it is released
    const HRESULT again = source->Shutdown();
    printf("after the reader closed, Shutdown returns %s\n",
           again == MF_E_SHUTDOWN ? "MF_E_SHUTDOWN (as expected)" : "something else");
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    double seconds = 3;
    int typeIndex = -1;
    bool useAllocator = false;
    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--allocator") == 0) useAllocator = true;
        else if (positional++ == 0) seconds = _wtof(argv[i]);
        else typeIndex = _wtoi(argv[i]);
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION))) {
        printf("FAILED: cannot start COM or Media Foundation\n");
        return 1;
    }
    const int result = Run(seconds, typeIndex, useAllocator);
    MFShutdown();
    CoUninitialize();
    return result;
}
