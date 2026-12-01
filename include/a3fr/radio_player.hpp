#pragma once

#include <string>
#include <string_view>

namespace a3fr::radio {

struct Status {
    bool        playing = false;
    bool        muted   = false;
    float       volume  = 0.65f;
    std::string url;
};

// Validates an HTTPS webradio stream URL (blocks file://, private/local hosts, raw IPs).
bool ValidateStreamUrl(std::string_view url);

// Audio-only HTTPS stream player backed by Windows Media Foundation (IMFMediaEngine).
class RadioPlayer {
public:
    static RadioPlayer& Instance();

    bool Play(std::string_view url, float volume);
    void Stop();
    void SetVolume(float volume);
    void SetMuted(bool muted);
    Status GetStatus() const;
    void Shutdown();

private:
    RadioPlayer() = default;
    bool EnsureEngineLocked();
};

} // namespace a3fr::radio
