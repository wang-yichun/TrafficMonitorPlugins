#pragma once

#include "AIUsagePlugin.h"

namespace MiniMaxCodeUsage
{
    // Counts include expired entries for pagination, balances only include active grants.
    struct Credits
    {
        int expected{ -1 }, received{};
        QoderQuota purchased, free;
        bool AddPage(const std::wstring& body, long long now);
        bool Finish(QoderSnapshot& snapshot, bool chinese) const;
    };

    void Refresh(QoderSnapshot& snapshot, bool chinese);
    std::wstring ExecutablePath();
}
