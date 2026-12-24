#ifndef GPUINFO_HPP
#define GPUINFO_HPP

// Which GPU does what: adapter list + hardware decode capabilities (D3D11 video decoder
// profiles), the GPU that renders (OpenGL), and the Windows per-app GPU preference.

struct GpuAdapter {
    QString name;
    quint32 vendor = 0;             // PCI vendor id: 0x1002 AMD, 0x10DE NVIDIA, 0x8086 Intel
    quint64 luid = 0;
    qint64 vram = 0;                // dedicated video memory (bytes)
    bool probed = false;            // decode profiles below are valid
    bool h264 = false, hevc = false, hevc10 = false, vp9 = false, vp9_10 = false,
         av1 = false, mpeg2 = false, vc1 = false;
    auto isNvidia() const -> bool { return vendor == 0x10DE; }
    auto isAmd() const -> bool { return vendor == 0x1002; }
    auto shortName() const -> QString;
};

#include <QPair>

namespace Gpu {
// hardware GPUs in DXGI order (index 0 = the GPU D3D/DXVA decoding uses for this process)
auto adapters() -> QVector<GpuAdapter>;
// same, with decode profiles probed (creates a D3D11 device per GPU: wakes a sleeping dGPU briefly)
auto probedAdapters() -> QVector<GpuAdapter>;
auto indexOfVendor(quint32 vendor) -> int;
// Vulkan physical devices in loader order (= RIFE/ncnn gpu_id); vendor id + name
auto vulkanDevices() -> QVector<QPair<quint32, QString>>;
// OpenGL renderer of the video window (set once the GL context exists)
auto setGlRenderer(const QString &vendor, const QString &renderer) -> void;
auto glRenderer() -> QString;
auto renderAdapterIndex() -> int;   // adapter that runs OpenGL, -1 = unknown
auto renderIsNvidia() -> bool;
// adapter that decodes for an mpv hwdec name ("dxva2", "d3d11va-copy", "nvdec", ...), -1 = CPU/unknown
auto decodeAdapterIndex(const QString &hwdec) -> int;
// Windows per-app GPU preference of this exe: 0 = let Windows decide, 1 = power saving, 2 = high performance
auto renderPreference() -> int;
auto setRenderPreference(int pref) -> bool;
// human-readable status, e.g. "Decode: AMD Radeon (DXVA2 zero-copy) / Render: AMD Radeon"
auto describeHwdec(const QString &hwdec) -> QString;
// last status line of the player (shown in Preferences)
auto setStatus(const QString &status) -> void;
auto status() -> QString;
}

#endif // GPUINFO_HPP
