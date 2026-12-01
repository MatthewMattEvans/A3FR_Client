#include "a3fr/radio_player.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <oleauto.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <string>

using Microsoft::WRL::ComPtr;

namespace a3fr::radio {

namespace {

// Minimal Media Engine callback required by IMFMediaEngineClassFactory::CreateInstance.
class MediaEngineNotify final : public IMFMediaEngineNotify {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
            *ppv = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return ++m_refCount;
    }

    STDMETHODIMP_(ULONG) Release() override {
        const ULONG rc = --m_refCount;
        if (rc == 0) {
            delete this;
        }
        return rc;
    }

    STDMETHODIMP EventNotify(DWORD /*event*/, DWORD_PTR /*param1*/, DWORD /*param2*/) override {
        return S_OK;
    }

private:
    std::atomic<ULONG> m_refCount{1};
};

std::mutex g_radioMutex;
bool g_comInit = false;
bool g_mfStarted = false;
ComPtr<IMFMediaEngine> g_engine;
ComPtr<MediaEngineNotify> g_notify;

bool g_playing = false;
bool g_muted = false;
float g_volume = 0.65f;
std::string g_currentUrl;

std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return out;
}

bool IsIpv4Literal(std::string_view host) {
    return !host.empty() && std::all_of(host.begin(), host.end(), [](unsigned char c) {
        return std::isdigit(c) || c == '.';
    });
}

bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

bool ValidateStreamUrl(std::string_view url) {
    constexpr std::string_view kHttps = "https://";
    if (url.size() <= kHttps.size() + 3 || url.size() > 512) {
        return false;
    }
    if (url.rfind(kHttps, 0) != 0) {
        return false;
    }
    for (unsigned char c : url) {
        if (c <= 0x20 || c == 0x7F || c == '\\' || c == '@' || c == '"') {
            return false;
        }
    }

    const std::string_view rest = url.substr(kHttps.size());
    const std::size_t slash = rest.find('/');
    const std::string_view hostPort = (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    if (hostPort.empty() || hostPort.find(':') != std::string_view::npos) {
        // Disallow non-standard ports and IPv6 literals.
        return false;
    }

    std::string host(hostPort);
    std::transform(host.begin(), host.end(), host.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (host.find('.') == std::string::npos || host.front() == '.' || host.back() == '.') {
        return false;
    }
    if (host == "localhost" || EndsWith(host, ".local") || EndsWith(host, ".internal") || IsIpv4Literal(host)) {
        return false;
    }

    return std::all_of(host.begin(), host.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '.';
    });
}

RadioPlayer& RadioPlayer::Instance() {
    static RadioPlayer instance;
    return instance;
}

bool RadioPlayer::EnsureEngineLocked() {
    if (g_engine) {
        return true;
    }

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hrCom == S_OK || hrCom == S_FALSE) {
        g_comInit = true;
    }

    if (!g_mfStarted) {
        if (FAILED(MFStartup(MF_VERSION))) {
            return false;
        }
        g_mfStarted = true;
    }

    ComPtr<IMFMediaEngineClassFactory> factory;
    if (FAILED(CoCreateInstance(
            CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        !factory) {
        return false;
    }

    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 1)) || !attrs) {
        return false;
    }

    g_notify = new MediaEngineNotify();
    if (FAILED(attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, g_notify.Get()))) {
        g_notify.Reset();
        return false;
    }

    if (FAILED(factory->CreateInstance(MF_MEDIA_ENGINE_AUDIOONLY, attrs.Get(), &g_engine)) || !g_engine) {
        g_notify.Reset();
        return false;
    }

    // Enable real-time streaming mode to avoid the ~5s rebuffering stall after Icecast initial burst.
    ComPtr<IMFMediaEngineEx> engineEx;
    if (SUCCEEDED(g_engine.As(&engineEx)) && engineEx) {
        engineEx->SetRealTimeMode(TRUE);
    }
    g_engine->SetPreload(MF_MEDIA_ENGINE_PRELOAD_NONE);
    g_engine->SetAutoPlay(TRUE);
    g_engine->SetVolume(static_cast<double>(g_volume));
    g_engine->SetMuted(g_muted ? TRUE : FALSE);
    return true;
}

bool RadioPlayer::Play(std::string_view url, float volume) {
    if (!ValidateStreamUrl(url)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_radioMutex);
    g_volume = std::clamp(volume, 0.0f, 1.0f);

    if (!EnsureEngineLocked()) {
        return false;
    }

    g_engine->SetVolume(static_cast<double>(g_volume));
    g_engine->SetMuted(g_muted ? TRUE : FALSE);

    // If same stream is already playing, only update volume.
    if (g_playing && g_currentUrl == url) {
        return true;
    }

    const std::wstring wUrl = Utf8ToWide(url);
    if (wUrl.empty()) {
        return false;
    }

    BSTR bstrUrl = SysAllocString(wUrl.c_str());
    if (!bstrUrl) {
        return false;
    }

    g_engine->Pause();
    const HRESULT hrSrc = g_engine->SetSource(bstrUrl);
    SysFreeString(bstrUrl);
    if (FAILED(hrSrc)) {
        g_playing = false;
        g_currentUrl.clear();
        return false;
    }

    const HRESULT hrPlay = g_engine->Play();
    if (FAILED(hrPlay)) {
        g_playing = false;
        g_currentUrl.clear();
        return false;
    }

    g_playing = true;
    g_currentUrl.assign(url);
    return true;
}

void RadioPlayer::Stop() {
    std::lock_guard<std::mutex> lock(g_radioMutex);
    g_playing = false;
    g_currentUrl.clear();
    if (g_engine) {
        g_engine->Pause();
        g_engine->SetSource(nullptr);
    }
}

void RadioPlayer::SetVolume(float volume) {
    std::lock_guard<std::mutex> lock(g_radioMutex);
    g_volume = std::clamp(volume, 0.0f, 1.0f);
    if (g_engine) {
        g_engine->SetVolume(static_cast<double>(g_volume));
    }
}

void RadioPlayer::SetMuted(bool muted) {
    std::lock_guard<std::mutex> lock(g_radioMutex);
    g_muted = muted;
    if (g_engine) {
        g_engine->SetMuted(g_muted ? TRUE : FALSE);
    }
}

Status RadioPlayer::GetStatus() const {
    std::lock_guard<std::mutex> lock(g_radioMutex);
    return {g_playing, g_muted, g_volume, g_currentUrl};
}

void RadioPlayer::Shutdown() {
    std::lock_guard<std::mutex> lock(g_radioMutex);
    g_playing = false;
    g_currentUrl.clear();
    if (g_engine) {
        g_engine->Pause();
        g_engine->Shutdown();
        g_engine.Reset();
    }
    g_notify.Reset();
    if (g_mfStarted) {
        MFShutdown();
        g_mfStarted = false;
    }
    if (g_comInit) {
        CoUninitialize();
        g_comInit = false;
    }
}

bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace a3fr::radio
