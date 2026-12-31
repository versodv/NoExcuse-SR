#pragma once
// NoExcuse-SR: AMD RDNA 2 & RDNA 3/3.5 APU compatibility shim for official fsr412_core.dll
//
// Why this is needed:
// AMD's official amd_fidelityfx_upscaler_dx12.dll (FSR 4.1.2.4555) queries the AMD UMD
// (family, eRevId) via gdi32.dll!D3DKMTQueryAdapterInfo(KMTQAITYPE_UMDRIVERPRIVATE) inside
// its provider CanProvide() checks:
//   - ffxProvider_FSR4_Common     : family == 0x98 (RDNA 4 FP8)
//   - ffxProvider_FSR4_Int8       : family == 0x91 (Navi 3x dGPU) or (family == 0x96 && eRevId in [0xC0..0xCF])
//   - ffxProvider_FSR4_Int8_Navi2 : family == 0x8F && eRevId in [0x28..0x4F] (Navi 21/22/23/24 dGPU ONLY)
//   - ffxProvider_FSR4Lite_Int8   : family == 0x90 (Van Gogh) or (family == 0x96 && eRevId in [0x01..0x3F]) (10-pass Lite)
//   - ffxProvider_FSR3Upscale     : fallback to FSR 3.1.5 (0 FSR4 shaders!)
//
// As a result, RDNA 2 APUs like Radeon 680M / 660M (Rembrandt, DeviceId 0x1681/0x164D, family 0x92),
// Raphael (0x164E, family 0x95), and Mendocino (0x1506, family 0x97) silently fall back to FSR 3.1.5,
// while Van Gogh (Steam Deck, 0x90) and RDNA 3/3.5 APUs (780M/890M, 0x96 eRevId < 0xC0) route to the
// 10-pass FSR4Lite_Int8 model instead of the full 14-pass FSR 4.1.2 INT8 model.
//
// All of these APUs have full RDNA 2 / RDNA 3+ SM 6.6 Wave64 + DP4A + FP16 hardware support and run
// NoExcuse-SR's 0-WMMA, 0-AmdExt shaders natively. By hooking ONLY fsr412_core.dll's own PE IAT slot
// for KERNEL32.dll!GetProcAddress -> D3DKMTQueryAdapterInfo, we remap only those AMD APU families
// to Navi 21 (family=0x8F, eRevId=0x28) so fsr412_core.dll selects ffxProvider_FSR4_Int8_Navi2
// (full 14-pass, 0-WMMA, 0-AmdExt) in both fsr412_transpiler.exe and the runtime proxy DLL.
// RDNA 4 (0x98+), RDNA 3 dGPUs (0x91), Strix Halo (0x96/0xC0..0xCF), RDNA 2 dGPUs (0x8F),
// RDNA 1 (<0x28), and older GPUs (<0x8F) are NEVER modified.

#include <windows.h>
#include <dxgi1_6.h>
#include <cstdint>
#include <cstring>
#include <atomic>

namespace noexcuse_apu {

struct D3dkmtQueryAdapterInfoMin {
    UINT  hAdapter;
    UINT  Type;
    VOID* pPrivateDriverData;
    UINT  PrivateDriverDataSize;
};

using PFN_D3DKMTQueryAdapterInfo = LONG (WINAPI *)(const D3dkmtQueryAdapterInfoMin*);
using LogCallback = void (*)(uint16_t deviceId, uint32_t origFamily, uint32_t origRevId, uint32_t targetFamily, uint32_t targetRevId);

inline std::atomic<PFN_D3DKMTQueryAdapterInfo>& realD3dkmtQuery() {
    static std::atomic<PFN_D3DKMTQueryAdapterInfo> fn{nullptr};
    return fn;
}

inline std::atomic<LogCallback>& logCallback() {
    static std::atomic<LogCallback> cb{nullptr};
    return cb;
}

inline std::atomic<bool>& forceNavi2Flag() {
    static std::atomic<bool> fl{false};
    return fl;
}

inline std::atomic<bool>& remappedAnyFlag() {
    static std::atomic<bool> fl{false};
    return fl;
}

inline std::atomic<bool>& intelCompatFlag() {
    static std::atomic<bool> fl{false};
    return fl;
}

inline void setIntelCompat(bool enabled) {
    intelCompatFlag().store(enabled, std::memory_order_release);
}

inline bool isKnownRdna2DeviceId(uint16_t deviceId) {
    // Navi 21/22/23/24 dGPUs (RX 6400..6950 XT)
    if (deviceId >= 0x73A0u && deviceId <= 0x743Fu) return true;
    // RDNA 2 APUs: Rembrandt (680M/660M), Van Gogh (Steam Deck), Mendocino, Raphael (Ryzen 7000 iGPU)
    if (deviceId == 0x1681u || deviceId == 0x164Du || deviceId == 0x163Fu ||
        deviceId == 0x1435u || deviceId == 0x1506u || deviceId == 0x164Eu) {
        return true;
    }
    return false;
}

inline bool isKnownRdna3DgpuDeviceId(uint16_t deviceId) {
    // Navi 31/32/33 dGPUs (RX 7600..7900 XTX)
    return deviceId >= 0x7440u && deviceId <= 0x74DFu;
}

inline bool isKnownRdna4DeviceId(uint16_t deviceId) {
    // Navi 44/48 (RX 9060/9070/9070 XT)
    return deviceId >= 0x7550u && deviceId <= 0x759Fu;
}

inline bool resolveCompatTarget(uint32_t family, uint32_t eRevId, uint16_t deviceId,
                                uint32_t& outFamily, uint32_t& outRevId) {
    // Never touch genuine RDNA 4 (Navi 4x)
    if (isKnownRdna4DeviceId(deviceId)) return false;

    // Guard against OptiScaler / driver spoofing family >= 0x98 (RDNA 4 FP8) on RDNA 2 or RDNA 3 hardware.
    // Unknown future AMD PCI DeviceIds with family >= 0x98 are left untouched.
    if (family >= 0x98u) {
        if (isKnownRdna2DeviceId(deviceId)) {
            outFamily = 0x8Fu;
            outRevId  = 0x28u;
            return true;
        }
        if (isKnownRdna3DgpuDeviceId(deviceId)) {
            outFamily = 0x91u;
            outRevId  = eRevId;
            return true;
        }
        return false;
    }

    if (forceNavi2Flag().load(std::memory_order_relaxed)) {
        // Explicit test/override mode (still never touches RDNA 4 or pre-RDNA 2)
        if (family >= 0x8Fu) {
            outFamily = 0x8Fu;
            outRevId  = 0x28u;
            return true;
        }
    }

    // Never touch pre-RDNA 2 (Vega/Polaris/GCN) or Navi 1x/2x dGPUs (0x8F) or Navi 3x dGPUs (0x91)
    if (family < 0x8Fu || family == 0x8Fu || family == 0x91u) return false;
    // Never touch Strix Halo (0x96, eRevId 0xC0..0xCF), already natively supported by FSR4_Int8
    if (family == 0x96u && eRevId >= 0xC0u && eRevId <= 0xCFu) return false;

    // RDNA 2 & RDNA 3/3.5 APUs:
    //   0x90 = Van Gogh (Steam Deck)
    //   0x92 = Yellow Carp / Rembrandt (Radeon 680M / 660M)
    //   0x94 = Phoenix / GC 11.0.1 (780M / 760M / Z1 Extreme)
    //   0x95 = Raphael (Ryzen 7000 iGPU)
    //   0x96 = Phoenix / Hawk Point / Strix Point (eRevId < 0xC0)
    //   0x97 = Mendocino
    if (family == 0x90u || family == 0x92u || family == 0x94u ||
        family == 0x95u || family == 0x96u || family == 0x97u) {
        outFamily = 0x8Fu;
        outRevId  = 0x28u;
        return true;
    }

    // Fallback by known RDNA 2 APU DeviceIds in case a driver reports an unexpected family ID
    if (deviceId == 0x1681u || deviceId == 0x164Du || deviceId == 0x163Fu ||
        deviceId == 0x1435u || deviceId == 0x1506u || deviceId == 0x164Eu) {
        outFamily = 0x8Fu;
        outRevId  = 0x28u;
        return true;
    }

    return false;
}

inline bool needsNavi2Compat(uint32_t family, uint32_t eRevId, uint16_t deviceId) {
    uint32_t targetFam = 0, targetRev = 0;
    return resolveCompatTarget(family, eRevId, deviceId, targetFam, targetRev) && targetFam == 0x8Fu;
}

inline LONG WINAPI hkD3DKMTQueryAdapterInfo(const D3dkmtQueryAdapterInfoMin* pData) {
    auto orig = realD3dkmtQuery().load(std::memory_order_acquire);
    if (!orig) return static_cast<LONG>(0xC0000001L); // STATUS_UNSUCCESSFUL
    LONG status = orig(pData);
    // Only inspect KMTQAITYPE_UMDRIVERPRIVATE (Type == 0) queries
    if (!pData || pData->Type != 0u || !pData->pPrivateDriverData) {
        return status;
    }

    auto* buf = static_cast<uint8_t*>(pData->pPrivateDriverData);
    const size_t sz = static_cast<size_t>(pData->PrivateDriverDataSize);

    // Intel Arc capability-gated mode: synthesize a Navi 21 (0x1002:0x73BF, family=0x8F, eRevId=0x28)
    // UMD private record ONLY for fsr412_core.dll so it selects ffxProvider_FSR4_Int8_Navi2 (0-WMMA, 0-AmdExt).
    if (intelCompatFlag().load(std::memory_order_acquire)) {
        if (sz >= 0x4360u) {
            memset(buf, 0, sz);
            const uint32_t count    = 1u;
            const uint16_t vendorId = 0x1002u;
            const uint16_t deviceId = 0x73BFu;
            const uint32_t navi2Fam = 0x8Fu;
            const uint32_t navi2Rev = 0x28u;
            memcpy(buf + 0x08u, &count, sizeof(count));
            memcpy(buf + 0x0Cu, &vendorId, sizeof(vendorId));
            memcpy(buf + 0x14u, &deviceId, sizeof(deviceId));
            memcpy(buf + 0x1364u, &navi2Fam, sizeof(navi2Fam));
            memcpy(buf + 0x1368u, &navi2Rev, sizeof(navi2Rev));
            if (!remappedAnyFlag().exchange(true, std::memory_order_acq_rel)) {
                if (auto cb = logCallback().load(std::memory_order_acquire)) {
                    cb(0x8086u, 0u, 0u, navi2Fam, navi2Rev);
                }
            }
            return 0L; // STATUS_SUCCESS
        } else if (sz == 0x260u) {
            memset(buf, 0, sz);
            const uint32_t navi2Fam = 0x8Fu;
            const uint32_t navi2Rev = 0x28u;
            memcpy(buf + 0x30u, &navi2Fam, sizeof(navi2Fam));
            memcpy(buf + 0x34u, &navi2Rev, sizeof(navi2Rev));
            if (!remappedAnyFlag().exchange(true, std::memory_order_acq_rel)) {
                if (auto cb = logCallback().load(std::memory_order_acquire)) {
                    cb(0x8086u, 0u, 0u, navi2Fam, navi2Rev);
                }
            }
            return 0L; // STATUS_SUCCESS
        }
    }

    if (status < 0) {
        return status;
    }

    // Modern Adrenalin multi-adapter UMD private struct (>= 0x4360 bytes)
    if (sz >= 0x4360u) {
        uint32_t count = 0;
        memcpy(&count, buf + 0x08u, sizeof(count));
        if (count > 4u) count = 4u;
        for (uint32_t i = 0; i < count; ++i) {
            const size_t famOff = 0x1364u + static_cast<size_t>(i) * 0x3A00u;
            const size_t revOff = 0x1368u + static_cast<size_t>(i) * 0x3A00u;
            if (revOff + sizeof(uint32_t) > sz) break;
            uint16_t vendorId = 0, deviceId = 0;
            uint32_t family = 0, eRevId = 0;
            memcpy(&vendorId, buf + 0x0Cu + static_cast<size_t>(i) * 2u, sizeof(vendorId));
            memcpy(&deviceId, buf + 0x14u + static_cast<size_t>(i) * 2u, sizeof(deviceId));
            memcpy(&family, buf + famOff, sizeof(family));
            memcpy(&eRevId, buf + revOff, sizeof(eRevId));
            uint32_t targetFam = 0, targetRev = 0;
            if (vendorId == 0x1002u && resolveCompatTarget(family, eRevId, deviceId, targetFam, targetRev)) {
                memcpy(buf + famOff, &targetFam, sizeof(targetFam));
                memcpy(buf + revOff, &targetRev, sizeof(targetRev));
                if (!remappedAnyFlag().exchange(true, std::memory_order_acq_rel)) {
                    if (auto cb = logCallback().load(std::memory_order_acquire)) {
                        cb(deviceId, family, eRevId, targetFam, targetRev);
                    }
                }
            }
        }
    } else if (sz == 0x260u) {
        // Legacy single-adapter UMD private struct (0x260 bytes)
        uint32_t family = 0, eRevId = 0;
        memcpy(&family, buf + 0x30u, sizeof(family));
        memcpy(&eRevId, buf + 0x34u, sizeof(eRevId));
        uint32_t targetFam = 0, targetRev = 0;
        if (resolveCompatTarget(family, eRevId, 0u, targetFam, targetRev)) {
            memcpy(buf + 0x30u, &targetFam, sizeof(targetFam));
            memcpy(buf + 0x34u, &targetRev, sizeof(targetRev));
            if (!remappedAnyFlag().exchange(true, std::memory_order_acq_rel)) {
                if (auto cb = logCallback().load(std::memory_order_acquire)) {
                    cb(0u, family, eRevId, targetFam, targetRev);
                }
            }
        }
    }

    return status;
}

using PFN_CreateDXGIFactory1 = HRESULT (WINAPI *)(REFIID, void**);
using PFN_CreateDXGIFactory2 = HRESULT (WINAPI *)(UINT, REFIID, void**);

inline std::atomic<PFN_CreateDXGIFactory1>& realCreateDxgiFactory1() {
    static std::atomic<PFN_CreateDXGIFactory1> fn{nullptr};
    return fn;
}

inline std::atomic<PFN_CreateDXGIFactory2>& realCreateDxgiFactory2() {
    static std::atomic<PFN_CreateDXGIFactory2> fn{nullptr};
    return fn;
}

// Thin COM proxy for IDXGIAdapter1..4 used ONLY inside fsr412_core.dll when intelCompatFlag() is active.
// Translates Intel VendorId (0x8086) -> AMD Navi 21 (0x1002:0x73BF) in GetDesc/GetDesc1/GetDesc2/GetDesc3
// without touching any global DXGI vtables (game, OptiScaler, and NoExcuse-FG stay 100% isolated).
class CoreDxgiAdapterProxy final : public IDXGIAdapter4 {
    IDXGIAdapter* m_inner = nullptr;
    std::atomic<ULONG> m_ref{1};

    template <typename DescT>
    static void patchIntelDesc(DescT* pDesc) {
        if (pDesc && pDesc->VendorId == 0x8086u && intelCompatFlag().load(std::memory_order_acquire)) {
            pDesc->VendorId = 0x1002u;
            pDesc->DeviceId = 0x73BFu;
        }
    }

public:
    explicit CoreDxgiAdapterProxy(IDXGIAdapter* inner) : m_inner(inner) {}
    ~CoreDxgiAdapterProxy() { if (m_inner) m_inner->Release(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDXGIObject) ||
            riid == __uuidof(IDXGIAdapter) || riid == __uuidof(IDXGIAdapter1) ||
            riid == __uuidof(IDXGIAdapter2) || riid == __uuidof(IDXGIAdapter3) ||
            riid == __uuidof(IDXGIAdapter4)) {
            void* probe = nullptr;
            if (SUCCEEDED(m_inner->QueryInterface(riid, &probe)) && probe) {
                reinterpret_cast<IUnknown*>(probe)->Release();
                AddRef();
                *ppv = static_cast<IDXGIAdapter4*>(this);
                return S_OK;
            }
            return E_NOINTERFACE;
        }
        return m_inner->QueryInterface(riid, ppv);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return m_ref.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (r == 0) delete this;
        return r;
    }

    // IDXGIObject
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID n, UINT s, const void* d) override { return m_inner->SetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID n, const IUnknown* u) override { return m_inner->SetPrivateDataInterface(n, u); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID n, UINT* s, void* d) override { return m_inner->GetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID r, void** p) override { return m_inner->GetParent(r, p); }

    // IDXGIAdapter
    HRESULT STDMETHODCALLTYPE EnumOutputs(UINT o, IDXGIOutput** pp) override { return m_inner->EnumOutputs(o, pp); }
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_ADAPTER_DESC* pDesc) override {
        HRESULT hr = m_inner->GetDesc(pDesc);
        if (SUCCEEDED(hr)) patchIntelDesc(pDesc);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CheckInterfaceSupport(REFGUID g, LARGE_INTEGER* v) override { return m_inner->CheckInterfaceSupport(g, v); }

    // IDXGIAdapter1
    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_ADAPTER_DESC1* pDesc) override {
        IDXGIAdapter1* a1 = nullptr;
        HRESULT hr = m_inner->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a1));
        if (FAILED(hr) || !a1) return E_NOINTERFACE;
        hr = a1->GetDesc1(pDesc);
        a1->Release();
        if (SUCCEEDED(hr)) patchIntelDesc(pDesc);
        return hr;
    }

    // IDXGIAdapter2
    HRESULT STDMETHODCALLTYPE GetDesc2(DXGI_ADAPTER_DESC2* pDesc) override {
        IDXGIAdapter2* a2 = nullptr;
        HRESULT hr = m_inner->QueryInterface(__uuidof(IDXGIAdapter2), reinterpret_cast<void**>(&a2));
        if (FAILED(hr) || !a2) return E_NOINTERFACE;
        hr = a2->GetDesc2(pDesc);
        a2->Release();
        if (SUCCEEDED(hr)) patchIntelDesc(pDesc);
        return hr;
    }

    // IDXGIAdapter3
    HRESULT STDMETHODCALLTYPE RegisterHardwareContentProtectionTeardownStatusEvent(HANDLE e, DWORD* c) override {
        IDXGIAdapter3* a3 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) || !a3) return E_NOINTERFACE;
        HRESULT hr = a3->RegisterHardwareContentProtectionTeardownStatusEvent(e, c);
        a3->Release();
        return hr;
    }
    void STDMETHODCALLTYPE UnregisterHardwareContentProtectionTeardownStatus(DWORD c) override {
        IDXGIAdapter3* a3 = nullptr;
        if (SUCCEEDED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) && a3) {
            a3->UnregisterHardwareContentProtectionTeardownStatus(c);
            a3->Release();
        }
    }
    HRESULT STDMETHODCALLTYPE QueryVideoMemoryInfo(UINT n, DXGI_MEMORY_SEGMENT_GROUP g, DXGI_QUERY_VIDEO_MEMORY_INFO* i) override {
        IDXGIAdapter3* a3 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) || !a3) return E_NOINTERFACE;
        HRESULT hr = a3->QueryVideoMemoryInfo(n, g, i);
        a3->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetVideoMemoryReservation(UINT n, DXGI_MEMORY_SEGMENT_GROUP g, UINT64 r) override {
        IDXGIAdapter3* a3 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) || !a3) return E_NOINTERFACE;
        HRESULT hr = a3->SetVideoMemoryReservation(n, g, r);
        a3->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterVideoMemoryBudgetChangeNotificationEvent(HANDLE e, DWORD* c) override {
        IDXGIAdapter3* a3 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) || !a3) return E_NOINTERFACE;
        HRESULT hr = a3->RegisterVideoMemoryBudgetChangeNotificationEvent(e, c);
        a3->Release();
        return hr;
    }
    void STDMETHODCALLTYPE UnregisterVideoMemoryBudgetChangeNotification(DWORD c) override {
        IDXGIAdapter3* a3 = nullptr;
        if (SUCCEEDED(m_inner->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) && a3) {
            a3->UnregisterVideoMemoryBudgetChangeNotification(c);
            a3->Release();
        }
    }

    // IDXGIAdapter4
    HRESULT STDMETHODCALLTYPE GetDesc3(DXGI_ADAPTER_DESC3* pDesc) override {
        IDXGIAdapter4* a4 = nullptr;
        HRESULT hr = m_inner->QueryInterface(__uuidof(IDXGIAdapter4), reinterpret_cast<void**>(&a4));
        if (FAILED(hr) || !a4) return E_NOINTERFACE;
        hr = a4->GetDesc3(pDesc);
        a4->Release();
        if (SUCCEEDED(hr)) patchIntelDesc(pDesc);
        return hr;
    }
};

class CoreDxgiFactoryProxy final : public IDXGIFactory6 {
    IDXGIFactory1* m_inner = nullptr;
    std::atomic<ULONG> m_ref{1};

    static HRESULT wrapAdapter(HRESULT hr, REFIID riid, void** ppOut) {
        if (FAILED(hr) || !ppOut || !*ppOut) return hr;
        if (!intelCompatFlag().load(std::memory_order_acquire)) return hr;
        IDXGIAdapter* adp = nullptr;
        auto* unk = reinterpret_cast<IUnknown*>(*ppOut);
        if (SUCCEEDED(unk->QueryInterface(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&adp))) && adp) {
            unk->Release();
            auto* proxy = new CoreDxgiAdapterProxy(adp);
            void* qiOut = nullptr;
            HRESULT qhr = proxy->QueryInterface(riid, &qiOut);
            proxy->Release();
            if (SUCCEEDED(qhr) && qiOut) {
                *ppOut = qiOut;
                return hr;
            }
        }
        return hr;
    }

public:
    explicit CoreDxgiFactoryProxy(IDXGIFactory1* inner) : m_inner(inner) {}
    ~CoreDxgiFactoryProxy() { if (m_inner) m_inner->Release(); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDXGIObject) ||
            riid == __uuidof(IDXGIFactory) || riid == __uuidof(IDXGIFactory1) ||
            riid == __uuidof(IDXGIFactory2) || riid == __uuidof(IDXGIFactory3) ||
            riid == __uuidof(IDXGIFactory4) || riid == __uuidof(IDXGIFactory5) ||
            riid == __uuidof(IDXGIFactory6)) {
            void* probe = nullptr;
            if (SUCCEEDED(m_inner->QueryInterface(riid, &probe)) && probe) {
                reinterpret_cast<IUnknown*>(probe)->Release();
                AddRef();
                *ppv = static_cast<IDXGIFactory6*>(this);
                return S_OK;
            }
            return E_NOINTERFACE;
        }
        return m_inner->QueryInterface(riid, ppv);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return m_ref.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (r == 0) delete this;
        return r;
    }

    // IDXGIObject
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID n, UINT s, const void* d) override { return m_inner->SetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID n, const IUnknown* u) override { return m_inner->SetPrivateDataInterface(n, u); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID n, UINT* s, void* d) override { return m_inner->GetPrivateData(n, s, d); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID r, void** p) override { return m_inner->GetParent(r, p); }

    // IDXGIFactory
    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT i, IDXGIAdapter** pp) override {
        return wrapAdapter(m_inner->EnumAdapters(i, pp), __uuidof(IDXGIAdapter), reinterpret_cast<void**>(pp));
    }
    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND h, UINT f) override { return m_inner->MakeWindowAssociation(h, f); }
    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* h) override { return m_inner->GetWindowAssociation(h); }
    HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* d, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** pp) override { return m_inner->CreateSwapChain(d, desc, pp); }
    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE m, IDXGIAdapter** pp) override { return m_inner->CreateSoftwareAdapter(m, pp); }

    // IDXGIFactory1
    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT i, IDXGIAdapter1** pp) override {
        return wrapAdapter(m_inner->EnumAdapters1(i, pp), __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(pp));
    }
    BOOL STDMETHODCALLTYPE IsCurrent() override { return m_inner->IsCurrent(); }

    // IDXGIFactory2
    BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return FALSE;
        BOOL r = f2->IsWindowedStereoEnabled(); f2->Release(); return r;
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown* d, HWND h, const DXGI_SWAP_CHAIN_DESC1* p1, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* p2, IDXGIOutput* o, IDXGISwapChain1** pp) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->CreateSwapChainForHwnd(d, h, p1, p2, o, pp); f2->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown* d, IUnknown* w, const DXGI_SWAP_CHAIN_DESC1* p1, IDXGIOutput* o, IDXGISwapChain1** pp) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->CreateSwapChainForCoreWindow(d, w, p1, o, pp); f2->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE h, LUID* l) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->GetSharedResourceAdapterLuid(h, l); f2->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND h, UINT m, DWORD* c) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->RegisterStereoStatusWindow(h, m, c); f2->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE e, DWORD* c) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->RegisterStereoStatusEvent(e, c); f2->Release(); return hr;
    }
    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD c) override {
        IDXGIFactory2* f2 = nullptr;
        if (SUCCEEDED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) { f2->UnregisterStereoStatus(c); f2->Release(); }
    }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND h, UINT m, DWORD* c) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->RegisterOcclusionStatusWindow(h, m, c); f2->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE e, DWORD* c) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->RegisterOcclusionStatusEvent(e, c); f2->Release(); return hr;
    }
    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD c) override {
        IDXGIFactory2* f2 = nullptr;
        if (SUCCEEDED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) { f2->UnregisterOcclusionStatus(c); f2->Release(); }
    }
    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown* d, const DXGI_SWAP_CHAIN_DESC1* p1, IDXGIOutput* o, IDXGISwapChain1** pp) override {
        IDXGIFactory2* f2 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return E_NOINTERFACE;
        HRESULT hr = f2->CreateSwapChainForComposition(d, p1, o, pp); f2->Release(); return hr;
    }

    // IDXGIFactory3
    UINT STDMETHODCALLTYPE GetCreationFlags() override {
        IDXGIFactory3* f3 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory3), reinterpret_cast<void**>(&f3))) || !f3) return 0;
        UINT r = f3->GetCreationFlags(); f3->Release(); return r;
    }

    // IDXGIFactory4
    HRESULT STDMETHODCALLTYPE EnumAdapterByLuid(LUID luid, REFIID riid, void** ppvAdapter) override {
        IDXGIFactory4* f4 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&f4))) || !f4) return E_NOINTERFACE;
        HRESULT hr = f4->EnumAdapterByLuid(luid, riid, ppvAdapter);
        f4->Release();
        return wrapAdapter(hr, riid, ppvAdapter);
    }
    HRESULT STDMETHODCALLTYPE EnumWarpAdapter(REFIID riid, void** ppvAdapter) override {
        IDXGIFactory4* f4 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&f4))) || !f4) return E_NOINTERFACE;
        HRESULT hr = f4->EnumWarpAdapter(riid, ppvAdapter);
        f4->Release();
        return hr;
    }

    // IDXGIFactory5
    HRESULT STDMETHODCALLTYPE CheckFeatureSupport(DXGI_FEATURE feat, void* pData, UINT sz) override {
        IDXGIFactory5* f5 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&f5))) || !f5) return E_NOINTERFACE;
        HRESULT hr = f5->CheckFeatureSupport(feat, pData, sz); f5->Release(); return hr;
    }

    // IDXGIFactory6
    HRESULT STDMETHODCALLTYPE EnumAdapterByGpuPreference(UINT idx, DXGI_GPU_PREFERENCE pref, REFIID riid, void** ppvAdapter) override {
        IDXGIFactory6* f6 = nullptr;
        if (FAILED(m_inner->QueryInterface(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f6))) || !f6) return E_NOINTERFACE;
        HRESULT hr = f6->EnumAdapterByGpuPreference(idx, pref, riid, ppvAdapter);
        f6->Release();
        return wrapAdapter(hr, riid, ppvAdapter);
    }
};

inline HRESULT wrapCoreDxgiFactory(HRESULT hr, REFIID riid, void** ppFactory) {
    if (FAILED(hr) || !ppFactory || !*ppFactory) return hr;
    if (!intelCompatFlag().load(std::memory_order_acquire)) return hr;
    IDXGIFactory1* f1 = nullptr;
    auto* unk = reinterpret_cast<IUnknown*>(*ppFactory);
    if (SUCCEEDED(unk->QueryInterface(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f1))) && f1) {
        unk->Release();
        auto* proxy = new CoreDxgiFactoryProxy(f1);
        void* qiOut = nullptr;
        HRESULT qhr = proxy->QueryInterface(riid, &qiOut);
        proxy->Release();
        if (SUCCEEDED(qhr) && qiOut) {
            *ppFactory = qiOut;
            return hr;
        }
    }
    return hr;
}

inline HRESULT WINAPI hkCreateDXGIFactory1ForCore(REFIID riid, void** ppFactory) {
    auto orig = realCreateDxgiFactory1().load(std::memory_order_acquire);
    if (!orig) return E_FAIL;
    return wrapCoreDxgiFactory(orig(riid, ppFactory), riid, ppFactory);
}

inline HRESULT WINAPI hkCreateDXGIFactory2ForCore(UINT flags, REFIID riid, void** ppFactory) {
    auto orig = realCreateDxgiFactory2().load(std::memory_order_acquire);
    if (!orig) return E_FAIL;
    return wrapCoreDxgiFactory(orig(flags, riid, ppFactory), riid, ppFactory);
}

inline FARPROC WINAPI hkGetProcAddressForCore(HMODULE hModule, LPCSTR lpProcName) {
    FARPROC res = ::GetProcAddress(hModule, lpProcName);
    if (res && (reinterpret_cast<uintptr_t>(lpProcName) >> 16) != 0 &&
        strcmp(lpProcName, "D3DKMTQueryAdapterInfo") == 0) {
        realD3dkmtQuery().store(reinterpret_cast<PFN_D3DKMTQueryAdapterInfo>(res), std::memory_order_release);
        return reinterpret_cast<FARPROC>(&hkD3DKMTQueryAdapterInfo);
    }
    return res;
}

// Patches ONLY hCoreDll's own PE64 IAT entries for:
//   - KERNEL32.dll!GetProcAddress (intercepts D3DKMTQueryAdapterInfo for AMD APU/spoof-guard & Intel Arc Navi21 shim)
//   - dxgi.dll!CreateDXGIFactory1 / CreateDXGIFactory2 (Intel Arc -> Navi21 VendorId shim ONLY when intelCompatFlag() is true)
// Returns true if KERNEL32!GetProcAddress was patched (or already patched). Safe to call multiple times.
inline bool installCoreApuCompat(HMODULE hCoreDll, LogCallback cb = nullptr, bool forceNavi2 = false) {
    if (cb) logCallback().store(cb, std::memory_order_release);
    if (forceNavi2) forceNavi2Flag().store(true, std::memory_order_release);
    if (!hCoreDll) return false;

    auto* base = reinterpret_cast<uint8_t*>(hCoreDll);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }

    const auto& impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (impDir.VirtualAddress == 0 || impDir.Size == 0) return false;

    bool patchedGpa = false;
    auto patchSlot = [](void** slot, void* target, void** outOrig) -> bool {
        if (*slot == target) return true;
        DWORD oldProt = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) return false;
        void* prev = InterlockedExchangePointer(slot, target);
        if (outOrig && prev != target) *outOrig = prev;
        if (oldProt != PAGE_READWRITE) {
            VirtualProtect(slot, sizeof(void*), oldProt, &oldProt);
        }
        return true;
    };

    const auto* imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + impDir.VirtualAddress);
    for (; imp->Name != 0; ++imp) {
        const char* modName = reinterpret_cast<const char*>(base + imp->Name);
        const bool isKernel32 = (_stricmp(modName, "KERNEL32.dll") == 0);
        const bool isDxgi     = (_stricmp(modName, "dxgi.dll") == 0);
        if (!isKernel32 && !isDxgi) continue;

        const auto* origThunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* iatThunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + imp->FirstThunk);

        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk) {
            if (IMAGE_SNAP_BY_ORDINAL64(origThunk->u1.Ordinal)) continue;
            const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
            const char* fnName = reinterpret_cast<const char*>(ibn->Name);
            void** slot = reinterpret_cast<void**>(&iatThunk->u1.Function);
            if (isKernel32 && strcmp(fnName, "GetProcAddress") == 0) {
                if (patchSlot(slot, reinterpret_cast<void*>(&hkGetProcAddressForCore), nullptr)) {
                    patchedGpa = true;
                }
            } else if (isDxgi && strcmp(fnName, "CreateDXGIFactory1") == 0) {
                void* origFn = nullptr;
                if (patchSlot(slot, reinterpret_cast<void*>(&hkCreateDXGIFactory1ForCore), &origFn) && origFn) {
                    realCreateDxgiFactory1().store(reinterpret_cast<PFN_CreateDXGIFactory1>(origFn), std::memory_order_release);
                }
            } else if (isDxgi && strcmp(fnName, "CreateDXGIFactory2") == 0) {
                void* origFn = nullptr;
                if (patchSlot(slot, reinterpret_cast<void*>(&hkCreateDXGIFactory2ForCore), &origFn) && origFn) {
                    realCreateDxgiFactory2().store(reinterpret_cast<PFN_CreateDXGIFactory2>(origFn), std::memory_order_release);
                }
            }
        }
    }
    return patchedGpa;
}

} // namespace noexcuse_apu
