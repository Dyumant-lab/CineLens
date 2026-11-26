#include "HardwareDevice.h"

#include "FFmpeg.h"

#include <windows.h>
#include <d3d11.h> // before the C block below: it declares C++ operators
#include <dxgi.h>

extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

#include <algorithm>
#include <mutex>

namespace cl {

namespace {

std::once_flag g_once;
AVBufferRef* g_device = nullptr;
std::string g_adapterName;

std::string toUtf8(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(std::max(0, n - 1)), '\0');
    if (n > 1)
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

void create()
{
    if (av_hwdevice_ctx_create(&g_device, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) < 0) {
        g_device = nullptr;
        return;
    }
    auto* hw = reinterpret_cast<AVHWDeviceContext*>(g_device->data);
    auto* d3d = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
    IDXGIDevice* dxgi = nullptr;
    if (SUCCEEDED(d3d->device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc)))
                g_adapterName = toUtf8(desc.Description);
            adapter->Release();
        }
        dxgi->Release();
    }
    if (g_adapterName.empty())
        g_adapterName = "GPU";
}

} // namespace

AVBufferRef* hardwareDecodeDevice()
{
    std::call_once(g_once, create);
    return g_device;
}

std::string hardwareDecodeAdapterName()
{
    std::call_once(g_once, create);
    return g_adapterName;
}

} // namespace cl
