// Capture WASAPI en "loopback" : recupere ce que Windows envoie a un
// peripherique de rendu, le reechantillonne en 16 kHz stereo et le met dans une
// file lue par la minuterie BTstack. Le volume ASHA suit le curseur Windows du
// peripherique capture.
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propsys.h>

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <pico/time.h>

#include "capture_ring.hpp"
#include "capture_win.hpp"
#include "realtime_win.hpp"
#include "resampler.hpp"

namespace asha::win
{
namespace
{
// GUID definis ici pour ne pas dependre de libuuid.
const GUID k_CLSID_MMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const GUID k_IID_IMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const GUID k_IID_IAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID k_IID_IAudioCaptureClient = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
const GUID k_IID_IAudioEndpointVolume = {0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};
// PKEY_Device_FriendlyName
const PROPERTYKEY k_PKEY_FriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

// IAudioEndpointVolume : on n'utilise que 2 methodes ; on declare l'interface
// minimale nous-memes pour ne pas dependre de endpointvolume.h.
struct IMyEndpointVolume : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE RegisterControlChangeNotify(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterControlChangeNotify(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelCount(UINT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMasterVolumeLevel(float, LPCGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMasterVolumeLevelScalar(float, LPCGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMasterVolumeLevel(float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMasterVolumeLevelScalar(float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetChannelVolumeLevel(UINT, float, LPCGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetChannelVolumeLevelScalar(UINT, float, LPCGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelVolumeLevel(UINT, float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelVolumeLevelScalar(UINT, float*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMute(BOOL, LPCGUID) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMute(BOOL*) = 0;
};

// Structure et constantes WAVEFORMATEXTENSIBLE definies ici (independantes des en-tetes).
struct MyWaveFormatExtensible {
    WAVEFORMATEX Format;
    WORD Samples;
    DWORD dwChannelMask;
    GUID SubFormat;
};
constexpr WORD k_WAVE_FORMAT_IEEE_FLOAT = 3;
constexpr WORD k_WAVE_FORMAT_EXTENSIBLE = 0xFFFE;

constexpr size_t ring_capacity = 16384;         // ~1 s a 16 kHz
unsigned prefill_samples = 640;                 // 40 ms par defaut avant de commencer a consommer
unsigned max_level_samples = 1920;              // 3x : au-dela on rattrape la derive

SpscRing<PCMStereoSample, ring_capacity> g_ring;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_ready{false};
std::atomic<bool> g_failed{false};
std::atomic<int> g_volume_milli{0};   // curseur du peripherique, 0..1000
std::atomic<int> g_mute{0};           // muet Windows du peripherique
std::atomic<bool> g_slider_valid{false};  // le curseur a ete lu au moins une fois
std::atomic<int> g_manual_percent{-1};    // >= 0 : volume manuel (option --volume ou touches)
std::atomic<int> g_manual_mute{0};        // muet commande au clavier
std::atomic<unsigned> g_underruns{0};
std::atomic<unsigned> g_overruns{0};
std::atomic<unsigned> g_max_gap_ms{0};
HANDLE g_thread = nullptr;
CaptureOptions g_opts;

std::string narrow(const wchar_t* w)
{
    if (!w) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s((size_t)n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

std::string friendly_name(IMMDevice* dev)
{
    IPropertyStore* ps = nullptr;
    std::string name = "?";
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(k_PKEY_FriendlyName, &v)) && v.vt == VT_LPWSTR) {
            name = narrow(v.pwszVal);
        }
        PropVariantClear(&v);
        ps->Release();
    }
    return name;
}

std::string lower(std::string s)
{
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Choisit le peripherique : filtre par nom, sinon peripherique par defaut.
IMMDevice* pick_device(IMMDeviceEnumerator* en, std::string const& filter, std::string& chosen_name)
{
    IMMDevice* dev = nullptr;
    if (filter.empty()) {
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return nullptr;
        chosen_name = friendly_name(dev);
        return dev;
    }
    IMMDeviceCollection* coll = nullptr;
    if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) return nullptr;
    UINT n = 0;
    coll->GetCount(&n);
    const std::string f = lower(filter);
    for (UINT i = 0; i < n; ++i) {
        IMMDevice* d = nullptr;
        if (FAILED(coll->Item(i, &d)) || !d) continue;
        const std::string nm = friendly_name(d);
        if (lower(nm).find(f) != std::string::npos) {
            dev = d;
            chosen_name = nm;
            break;
        }
        d->Release();
    }
    coll->Release();
    return dev;
}

float read_sample(const BYTE* p, int bits, bool is_float)
{
    if (is_float && bits == 32) return *(const float*)p;
    if (bits == 16) return (float)(*(const int16_t*)p) / 32768.0f;
    if (bits == 24) {
        int32_t v = (int32_t)((p[0] << 8) | (p[1] << 16) | ((uint32_t)p[2] << 24)) >> 8;
        return (float)v / 8388608.0f;
    }
    if (bits == 32) return (float)((double)(*(const int32_t*)p) / 2147483648.0);
    return 0.0f;
}

int16_t to_i16(float v)
{
    float x = v * 32767.0f;
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32768.0f) x = -32768.0f;
    return (int16_t)std::lrint(x);
}

DWORD WINAPI capture_thread(LPVOID)
{
    boost_audio_thread("capture");
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* cap = nullptr;
    IMyEndpointVolume* epv = nullptr;
    WAVEFORMATEX* wfx = nullptr;
    std::string chosen;

    auto fail = [&](const char* what, HRESULT hr) {
        std::printf("Capture audio : %s (HRESULT 0x%08lx)\n", what, (unsigned long)hr);
        std::fflush(stdout);
        g_failed = true;
    };

    HRESULT hr = CoCreateInstance(k_CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, k_IID_IMMDeviceEnumerator, (void**)&en);
    if (FAILED(hr)) { fail("creation de l'enumerateur impossible", hr); goto done; }

    dev = pick_device(en, g_opts.device_filter, chosen);
    if (!dev) { fail("peripherique de rendu introuvable (voir --list-devices)", E_FAIL); goto done; }

    hr = dev->Activate(k_IID_IAudioClient, CLSCTX_ALL, nullptr, (void**)&client);
    if (FAILED(hr)) { fail("activation du client audio impossible", hr); goto done; }

    hr = client->GetMixFormat(&wfx);
    if (FAILED(hr) || !wfx) { fail("format de melange illisible", hr); goto done; }

    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000 /* 200 ms */, 0, wfx, nullptr);
    if (FAILED(hr)) { fail("initialisation du loopback impossible", hr); goto done; }

    hr = client->GetService(k_IID_IAudioCaptureClient, (void**)&cap);
    if (FAILED(hr)) { fail("service de capture indisponible", hr); goto done; }

    if (g_opts.fixed_volume_percent < 0) {
        if (FAILED(dev->Activate(k_IID_IAudioEndpointVolume, CLSCTX_ALL, nullptr, (void**)&epv))) {
            std::printf("Capture audio : curseur du peripherique illisible, volume manuel a 50 %% (touches + / -)\n");
            g_manual_percent = 50;
            epv = nullptr;
        }
    }

    {
        const int channels = wfx->nChannels;
        const int bits = wfx->wBitsPerSample;
        const int block = wfx->nBlockAlign;
        bool is_float = (wfx->wFormatTag == k_WAVE_FORMAT_IEEE_FLOAT);
        if (wfx->wFormatTag == k_WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= 22) {
            is_float = (((const MyWaveFormatExtensible*)wfx)->SubFormat.Data1 == 3);
        }
        const int bytes_per_sample = bits / 8;

        std::printf("Capture audio : \"%s\" (%lu Hz, %d canaux, %d bits%s)\n", chosen.c_str(),
                    (unsigned long)wfx->nSamplesPerSec, channels, bits, is_float ? " flottant" : "");
        std::fflush(stdout);

        StreamResampler rs((double)wfx->nSamplesPerSec, 16000.0);
        client->Start();
        g_ready = true;

        DWORD last_vol_poll = 0;
        uint64_t last_loop_us = time_us_64();
        while (!g_stop) {
            Sleep(4);

            // Mesure des retards de ce thread (attendu : ~4 ms).
            const uint64_t loop_us = time_us_64();
            const unsigned gap_ms = (unsigned)((loop_us - last_loop_us) / 1000);
            last_loop_us = loop_us;
            unsigned prev = g_max_gap_ms.load();
            while (gap_ms > prev && !g_max_gap_ms.compare_exchange_weak(prev, gap_ms)) {}

            UINT32 pkt = 0;
            while (SUCCEEDED(cap->GetNextPacketSize(&pkt)) && pkt > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                for (UINT32 i = 0; i < frames; ++i) {
                    float l = 0.0f, r = 0.0f;
                    if (!silent && data) {
                        const BYTE* f = data + (size_t)i * (size_t)block;
                        l = read_sample(f, bits, is_float);
                        r = (channels >= 2) ? read_sample(f + bytes_per_sample, bits, is_float) : l;
                    }
                    rs.push(l, r, [](float lo, float ro) {
                        PCMStereoSample s;
                        s.left = to_i16(lo);
                        s.right = to_i16(ro);
                        g_ring.push(s);
                    });
                }
                cap->ReleaseBuffer(frames);
            }

            const DWORD now = GetTickCount();
            if (epv && now - last_vol_poll >= 100) {
                last_vol_poll = now;
                float sc = 0.0f;
                BOOL mute = TRUE;
                if (SUCCEEDED(epv->GetMasterVolumeLevelScalar(&sc)) && SUCCEEDED(epv->GetMute(&mute))) {
                    g_volume_milli = (int)std::lround(sc * 1000.0f);
                    g_mute = mute ? 1 : 0;
                    g_slider_valid = true;
                }
            }
        }
        client->Stop();
    }

done:
    if (epv) epv->Release();
    if (cap) cap->Release();
    if (wfx) CoTaskMemFree(wfx);
    if (client) client->Release();
    if (dev) dev->Release();
    if (en) en->Release();
    CoUninitialize();
    return 0;
}
} // namespace

void list_render_devices()
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(k_CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, k_IID_IMMDeviceEnumerator, (void**)&en))) {
        std::string def;
        IMMDevice* d = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &d)) && d) {
            def = friendly_name(d);
            d->Release();
        }
        IMMDeviceCollection* coll = nullptr;
        if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) {
            UINT n = 0;
            coll->GetCount(&n);
            std::printf("Peripheriques de rendu actifs :\n");
            for (UINT i = 0; i < n; ++i) {
                IMMDevice* dv = nullptr;
                if (SUCCEEDED(coll->Item(i, &dv)) && dv) {
                    const std::string nm = friendly_name(dv);
                    std::printf("  %s%s\n", nm.c_str(), nm == def ? "   <-- par defaut" : "");
                    dv->Release();
                }
            }
            coll->Release();
        }
        en->Release();
    }
    CoUninitialize();
}

bool capture_start(CaptureOptions const& opts)
{
    g_opts = opts;
    if (g_opts.latency_ms < 20) g_opts.latency_ms = 20;
    if (g_opts.latency_ms > 300) g_opts.latency_ms = 300;
    prefill_samples = (unsigned)g_opts.latency_ms * 16u;
    max_level_samples = prefill_samples * 3u;
    g_manual_percent = opts.fixed_volume_percent;
    g_manual_mute = 0;
    g_slider_valid = false;
    g_stop = false;
    g_ready = false;
    g_failed = false;
    g_thread = CreateThread(nullptr, 0, capture_thread, nullptr, 0, nullptr);
    if (!g_thread) {
        std::printf("Capture audio : impossible de creer le thread\n");
        return false;
    }
    // attend l'initialisation (au plus 3 s)
    for (int i = 0; i < 300 && !g_ready && !g_failed; ++i) Sleep(10);
    if (g_failed || !g_ready) {
        if (!g_failed) std::printf("Capture audio : delai d'initialisation depasse\n");
        capture_stop();
        return false;
    }
    return true;
}

void capture_stop()
{
    g_stop = true;
    if (g_thread) {
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
}

bool capture_pull_1ms(PCMStereoSample* buf)
{
    static bool primed = false;
    constexpr unsigned n = ASHA_PCM_PACKET_SIZE;
    auto zeros = [&]() {
        for (unsigned i = 0; i < n; ++i) { buf[i].left = 0; buf[i].right = 0; }
    };

    size_t level = g_ring.size();
    if (!primed) {
        if (level < prefill_samples) { zeros(); return false; }
        primed = true;
    }
    if (level > max_level_samples) {          // derive d'horloge : on jette le surplus
        g_ring.discard(level - prefill_samples);
        ++g_overruns;
        level = g_ring.size();
    }
    if (level < n) {                          // sous-alimentation : on repart en pre-remplissage
        primed = false;
        ++g_underruns;
        zeros();
        return false;
    }
    for (unsigned i = 0; i < n; ++i) g_ring.pop(buf[i]);
    return true;
}

bool capture_get_volume(int16_t* usb_vol)
{
    static int last = 0x7fffffff;
    const int manual = g_manual_percent.load();
    int milli;
    bool muted;
    const char* source;
    if (manual >= 0) {
        milli = manual * 10;
        muted = g_manual_mute.load() != 0;
        source = "manuel";
    } else if (!g_slider_valid.load()) {
        milli = 0;           // curseur pas encore lu : muet par securite
        muted = true;
        source = "attente du curseur";
    } else {
        milli = g_volume_milli.load();
        muted = g_manual_mute.load() != 0 || (g_opts.follow_mute && g_mute.load() != 0);
        source = "curseur Windows";
    }
    const int cap = g_opts.max_volume_percent * 10;
    if (milli > cap) milli = cap;
    if (milli < 0) milli = 0;
    const int v = muted ? (int)ASHA_USB_VOL_MUTE : (int)((long)ASHA_WIN_RANGE_MIN * (1000 - milli) / 1000);
    if (v == last) return false;
    last = v;
    std::printf("[volume] %s : %d %%%s (plafond %d %%)\n", source, milli / 10, muted ? ", MUET" : "",
                g_opts.max_volume_percent);
    std::fflush(stdout);
    *usb_vol = (int16_t)v;
    return true;
}

void capture_adjust_volume(int delta_percent)
{
    int cur = g_manual_percent.load();
    if (cur < 0) cur = g_volume_milli.load() / 10;   // part de la position du curseur
    cur += delta_percent;
    if (cur > g_opts.max_volume_percent) cur = g_opts.max_volume_percent;
    if (cur < 0) cur = 0;
    g_manual_percent = cur;
}

void capture_toggle_mute()
{
    g_manual_mute = g_manual_mute.load() ? 0 : 1;
}

void capture_resync()
{
    const size_t level = g_ring.size();
    if (level > prefill_samples) {
        g_ring.discard(level - prefill_samples);
    }
}

CaptureStats capture_take_stats()
{
    CaptureStats s;
    s.level_ms = (unsigned)(g_ring.size() / 16);
    s.underruns = g_underruns.exchange(0);
    s.overruns = g_overruns.exchange(0);
    s.max_gap_ms = g_max_gap_ms.exchange(0);
    return s;
}
} // namespace asha::win
