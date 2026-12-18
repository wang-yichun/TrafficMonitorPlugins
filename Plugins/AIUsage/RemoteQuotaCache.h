#pragma once

#include "AIUsagePlugin.h"

// Preserve the original success time and history values. A known account change
// must never display the previous account's balance.
inline bool RestoreCachedQuota(QoderSnapshot& next, const QoderSnapshot& previous, bool chinese)
{
    if (next.has_data || !previous.has_data) return false;
    if (!next.history_identity.empty() && next.history_identity != previous.history_identity) return false;
    next.usage = previous.usage;
    next.has_data = true;
    next.using_cached_data = true;
    next.fetched_at = previous.fetched_at;
    next.history_identity = previous.history_identity;
    next.recent_percent = previous.recent_percent;
    next.recent_buckets = previous.recent_buckets;
    next.status += chinese ? L"（显示上次缓存）" : L" (showing cached values)";
    return true;
}
