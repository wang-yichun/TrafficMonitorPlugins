#pragma once

#include <string>

struct QoderSnapshot;

namespace TraeUsage
{
    // Reads the signed-in Trae CN profile and queries its credit balance.
    void Refresh(QoderSnapshot& snapshot, bool chinese);
    std::wstring ExecutablePath();
    // Kept separate from transport for regression tests.
    bool ParseUsage(const std::wstring& json, QoderSnapshot& snapshot);
}
