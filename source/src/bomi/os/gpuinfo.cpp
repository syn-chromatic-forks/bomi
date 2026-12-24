#include "gpuinfo.hpp"
#include "misc/log.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QMutex>

DECLARE_LOG_CONTEXT(GPU)

namespace {
struct State {
    QMutex mutex;
    QVector<GpuAdapter> adapters;
    bool listed = false, probed = false;
    QString glVendor, glRenderer, status;
};
auto state() -> State& { static State s; return s; }
}

auto GpuAdapter::shortName() const -> QString
{
    auto n = name;
    n.remove(u"(TM)"_q, Qt::CaseInsensitive).remove(u"(R)"_q, Qt::CaseInsensitive);
    n.replace(u"Laptop GPU"_q, QString());
    n.replace(u"NVIDIA GeForce "_q, u"NVIDIA "_q);
    n.replace(u"AMD Radeon(TM) Graphics"_q, u"AMD Radeon"_q);
    return n.simplified();
}

#ifdef Q_OS_WIN
#include <windows.h>
#include <dxgi.h>
#include <d3d11.h>

// D3D11 video decoder profile GUIDs (DXVA spec); defined here because older headers lack some
static const GUID s_h264    = {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID s_hevc    = {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
static const GUID s_hevc10  = {0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
static const GUID s_vp9     = {0x463707f8, 0xa1d0, 0x4585, {0x87, 0x6d, 0x83, 0xaa, 0x6d, 0x60, 0xb8, 0x9e}};
static const GUID s_vp9_10  = {0xa4c749ef, 0x6ecf, 0x48aa, {0x84, 0x48, 0x50, 0xa7, 0xa1, 0x16, 0x5f, 0xf7}};
static const GUID s_av1     = {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};
static const GUID s_mpeg2   = {0xee27417f, 0x5e28, 0x4e65, {0xbe, 0xea, 0x1d, 0x26, 0xb5, 0x08, 0xad, 0xc9}};
static const GUID s_vc1     = {0x1b81bea4, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};

static auto listAdapters() -> QVector<GpuAdapter>
{
    QVector<GpuAdapter> list;
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)))
        return list;
    IDXGIAdapter1 *adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            GpuAdapter a;
            a.name = QString::fromWCharArray(desc.Description).trimmed();
            a.vendor = desc.VendorId;
            a.luid = (quint64(quint32(desc.AdapterLuid.HighPart)) << 32) | desc.AdapterLuid.LowPart;
            a.vram = qint64(desc.DedicatedVideoMemory);
            // the same physical GPU can be listed once per output; keep the first
            bool dup = false;
            for (auto &o : list) dup |= o.luid == a.luid;
            if (!dup)
                list.push_back(a);
        }
        adapter->Release();
    }
    factory->Release();
    return list;
}

static auto probe(GpuAdapter &a) -> void
{
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)))
        return;
    IDXGIAdapter1 *adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        const quint64 luid = (quint64(quint32(desc.AdapterLuid.HighPart)) << 32) | desc.AdapterLuid.LowPart;
        if (luid == a.luid) {
            ID3D11Device *dev = nullptr;
            if (SUCCEEDED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                            D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                                            D3D11_SDK_VERSION, &dev, nullptr, nullptr))) {
                ID3D11VideoDevice *video = nullptr;
                if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)&video))) {
                    const UINT n = video->GetVideoDecoderProfileCount();
                    for (UINT p = 0; p < n; ++p) {
                        GUID g;
                        if (FAILED(video->GetVideoDecoderProfile(p, &g)))
                            continue;
                        a.h264   |= IsEqualGUID(g, s_h264);
                        a.hevc   |= IsEqualGUID(g, s_hevc);
                        a.hevc10 |= IsEqualGUID(g, s_hevc10);
                        a.vp9    |= IsEqualGUID(g, s_vp9);
                        a.vp9_10 |= IsEqualGUID(g, s_vp9_10);
                        a.av1    |= IsEqualGUID(g, s_av1);
                        a.mpeg2  |= IsEqualGUID(g, s_mpeg2);
                        a.vc1    |= IsEqualGUID(g, s_vc1);
                    }
                    video->Release();
                    a.probed = true;
                }
                dev->Release();
            }
            adapter->Release();
            break;
        }
        adapter->Release();
    }
    factory->Release();
    _Info("%%: H.264 %%, HEVC %%, HEVC 10-bit %%, VP9 %%, VP9 10-bit %%, AV1 %%", a.name,
          (int)a.h264, (int)a.hevc, (int)a.hevc10, (int)a.vp9, (int)a.vp9_10, (int)a.av1);
}

static auto prefKey() -> QString
{
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}

auto Gpu::renderPreference() -> int
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences",
                      0, KEY_READ, &key) != ERROR_SUCCESS)
        return 0;
    wchar_t buf[256] = {0};
    DWORD size = sizeof(buf) - sizeof(wchar_t), type = 0;
    const auto name = prefKey().toStdWString();
    int ret = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, (BYTE*)buf, &size) == ERROR_SUCCESS
            && type == REG_SZ) {
        const auto v = QString::fromWCharArray(buf);
        const int i = v.indexOf(u"GpuPreference="_q);
        if (i >= 0)
            ret = qBound(0, v.mid(i + 14, 1).toInt(), 2);
    }
    RegCloseKey(key);
    return ret;
}

auto Gpu::setRenderPreference(int pref) -> bool
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\DirectX\\UserGpuPreferences",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    const auto name = prefKey().toStdWString();
    bool ok;
    if (pref <= 0) { // back to "let Windows decide"
        const auto r = RegDeleteValueW(key, name.c_str());
        ok = r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    } else {
        const auto value = QString(u"GpuPreference="_q % QString::number(qBound(1, pref, 2)) % ';'_q).toStdWString();
        ok = RegSetValueExW(key, name.c_str(), 0, REG_SZ, (const BYTE*)value.c_str(),
                            DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }
    RegCloseKey(key);
    _Info("GPU preference for %% set to %%: %%", prefKey(), pref, (int)ok);
    return ok;
}
#else
static auto listAdapters() -> QVector<GpuAdapter> { return {}; }
static auto probe(GpuAdapter &) -> void { }
auto Gpu::renderPreference() -> int { return 0; }
auto Gpu::setRenderPreference(int) -> bool { return false; }
#endif

auto Gpu::adapters() -> QVector<GpuAdapter>
{
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    if (!s.listed) {
        s.adapters = listAdapters();
        s.listed = true;
        for (auto &a : s.adapters)
            _Info("Adapter: %% (vendor 0x%%, %% MiB)", a.name, QString::number(a.vendor, 16), a.vram >> 20);
    }
    return s.adapters;
}

auto Gpu::probedAdapters() -> QVector<GpuAdapter>
{
    adapters();
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    if (!s.probed) {
        for (auto &a : s.adapters)
            probe(a);
        s.probed = true;
    }
    return s.adapters;
}

auto Gpu::indexOfVendor(quint32 vendor) -> int
{
    const auto list = adapters();
    for (int i = 0; i < list.size(); ++i)
        if (list[i].vendor == vendor)
            return i;
    return -1;
}

auto Gpu::vulkanDevices() -> QVector<QPair<quint32, QString>>
{
    static QVector<QPair<quint32, QString>> cache;
    static bool done = false;
    if (done)
        return cache;
    done = true;
    HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
    if (!vk)
        return cache;
    struct AppInfo { int sType; const void *next; const char *app; quint32 appVer; const char *eng; quint32 engVer; quint32 api; };
    struct InstInfo { int sType; const void *next; quint32 flags; const AppInfo *app;
                      quint32 nLayers; const char *const *layers; quint32 nExts; const char *const *exts; };
    using Create = int (*)(const InstInfo*, const void*, void**);
    using Destroy = void (*)(void*, const void*);
    using Enum = int (*)(void*, quint32*, void**);
    using Props = void (*)(void*, void*);
    auto create = reinterpret_cast<Create>(GetProcAddress(vk, "vkCreateInstance"));
    auto destroy = reinterpret_cast<Destroy>(GetProcAddress(vk, "vkDestroyInstance"));
    auto enumerate = reinterpret_cast<Enum>(GetProcAddress(vk, "vkEnumeratePhysicalDevices"));
    auto props = reinterpret_cast<Props>(GetProcAddress(vk, "vkGetPhysicalDeviceProperties"));
    AppInfo app{0, nullptr, "bomi", 1, "bomi", 1, (1u << 22)}; // Vulkan 1.0
    InstInfo info{1, nullptr, 0, &app, 0, nullptr, 0, nullptr};
    void *inst = nullptr;
    if (create && destroy && enumerate && props && create(&info, nullptr, &inst) == 0 && inst) {
        quint32 n = 0;
        enumerate(inst, &n, nullptr);
        QVector<void*> devs(n);
        if (n && enumerate(inst, &n, devs.data()) >= 0) {
            alignas(16) static char buf[8192]; // VkPhysicalDeviceProperties (~820 bytes)
            for (quint32 i = 0; i < n; ++i) {
                memset(buf, 0, sizeof buf);
                props(devs[i], buf);
                quint32 vendor; memcpy(&vendor, buf + 8, 4);
                cache.push_back(qMakePair(vendor, QString::fromUtf8(buf + 20)));
            }
        }
        destroy(inst, nullptr);
    }
    FreeLibrary(vk);
    return cache;
}

auto Gpu::setGlRenderer(const QString &vendor, const QString &renderer) -> void
{
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    s.glVendor = vendor;
    s.glRenderer = renderer;
    _Info("OpenGL renderer: %% / %%", vendor, renderer);
}

auto Gpu::glRenderer() -> QString
{
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    return s.glRenderer;
}

auto Gpu::renderAdapterIndex() -> int
{
    QString vendor, renderer;
    {
        auto &s = state();
        QMutexLocker locker(&s.mutex);
        vendor = s.glVendor.toLower();
        renderer = s.glRenderer.toLower();
    }
    if (vendor.isEmpty() && renderer.isEmpty())
        return -1;
    if (vendor.contains(u"nvidia"_q) || renderer.contains(u"nvidia"_q) || renderer.contains(u"geforce"_q))
        return indexOfVendor(0x10DE);
    if (vendor.contains(u"intel"_q)) // before "ati", which is also in "corporation"
        return indexOfVendor(0x8086);
    if (vendor.contains(u"ati"_q) || vendor.contains(u"amd"_q) || renderer.contains(u"radeon"_q))
        return indexOfVendor(0x1002);
    return -1;
}

auto Gpu::renderIsNvidia() -> bool
{
    const int i = renderAdapterIndex();
    const auto list = adapters();
    return i >= 0 && i < list.size() && list[i].isNvidia();
}

auto Gpu::decodeAdapterIndex(const QString &hwdec) -> int
{
    if (hwdec.isEmpty() || hwdec == "no"_a)
        return -1;
    if (hwdec.startsWith(u"nvdec"_q) || hwdec.startsWith(u"cuda"_q))
        return indexOfVendor(0x10DE);
    if (hwdec == "dxva2"_a) // zero-copy interop only works on the GPU that renders
        return renderAdapterIndex();
    return adapters().isEmpty() ? -1 : 0; // d3d11va(-copy)/dxva2-copy: first DXGI adapter of this process
}

auto Gpu::describeHwdec(const QString &hwdec) -> QString
{
    const auto list = adapters();
    auto gpuName = [&] (int i) {
        return (i >= 0 && i < list.size()) ? list[i].shortName() : qApp->translate("Gpu", "unknown GPU");
    };
    QString api;
    if (hwdec.isEmpty() || hwdec == "no"_a)
        api = qApp->translate("Gpu", "CPU (software)");
    else if (hwdec == "dxva2"_a)
        api = gpuName(decodeAdapterIndex(hwdec)) % u" (DXVA2 zero-copy)"_q;
    else if (hwdec.startsWith(u"nvdec"_q) || hwdec.startsWith(u"cuda"_q))
        api = gpuName(decodeAdapterIndex(hwdec)) % (hwdec.endsWith(u"-copy"_q) ? u" (NVDEC copy)"_q : u" (NVDEC zero-copy)"_q);
    else
        api = gpuName(decodeAdapterIndex(hwdec)) % u" ("_q % hwdec.toUpper() % ')'_q;
    return qApp->translate("Gpu", "Decode: %1 / Render: %2").arg(api, gpuName(renderAdapterIndex()));
}

auto Gpu::setStatus(const QString &status) -> void
{
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    s.status = status;
}

auto Gpu::status() -> QString
{
    auto &s = state();
    QMutexLocker locker(&s.mutex);
    return s.status;
}
