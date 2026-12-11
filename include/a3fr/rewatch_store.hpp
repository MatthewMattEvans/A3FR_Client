#pragma once

#include <cstddef>
#include <string>

namespace a3fr::rewatch {

struct LoadResult {
    bool        ok = false;
    std::string payload;     // "clipId|title|minT|maxT|frameCount|eventCount"
    std::string errorCode;
    std::string errorDetail;
};

struct StatusInfo {
    bool        loaded     = false;
    int         clipId     = 0;
    double      minT       = 0.0;
    double      maxT       = 0.0;
    std::size_t frameCount = 0;
    std::size_t eventCount = 0;
};

// Downloads and parses a signed Rewatch clip from /api/client-dll/rewatch/clip/<id>?token=...
// Strictly sandboxed via a3fr::sandbox::ValidateHttpsUrl (fishersreborn.fr HTTPS only).
LoadResult LoadClipFromUrl(const std::string& url);

// Returns an SQF array string of interpolated player states at timestamp tSec:
// [[cid, name, job, x, y, z, dir, stance, wep, vehCls, vehRole, spd, alive, cuffed], ...]
std::string GetInterpolatedFrameSqf(double tSec);

// Returns an SQF array string of events active in [tSec - windowSec, tSec + 0.25]:
// [[tSec, type, actorName, targetName, x, y, z, dir, meta], ...]
std::string GetEventsWindowSqf(double tSec, double windowSec);

// Returns all appearance snapshots in the loaded clip: [[tSec, actorCid, appStr], ...]
std::string GetAppearancesSqf();

// Returns current in-memory clip status.
StatusInfo GetStatus();

// Releases all in-memory clip frames and events.
void Unload();

} // namespace a3fr::rewatch
