#include "TraeUsage.h"
#include "AIUsagePlugin.h"
#include "RemoteQuotaCache.h"

#include <cassert>
#include <cmath>
#include <cwchar>

int wmain(int argc, wchar_t** argv)
{
    QoderSnapshot snapshot;
    assert(TraeUsage::ParseUsage(
        LR"({"usage_summary":{"total_amount":600,"consumed_amount":125.5}})", snapshot));
    assert(snapshot.has_data && snapshot.usage.rows.size() == 1);
    assert(std::abs(snapshot.usage.rows[0].quota.remaining - 474.5) < 0.0001);
    QoderSnapshot invalid;
    assert(!TraeUsage::ParseUsage(LR"({"code":1001})", invalid));
    assert(!TraeUsage::ParseUsage(LR"({"usage_summary":{"total_amount":600}})", invalid));
    assert(!TraeUsage::ParseUsage(LR"({"usage_summary":{"total_amount":-1,"consumed_amount":0}})", invalid));
    assert(TraeUsage::ParseUsage(LR"({"usage_summary":{"total_amount":"0","consumed_amount":"0"}})", invalid));
    QoderSnapshot empty, failed;
    failed.status = L"failure";
    assert(!RestoreCachedQuota(failed, empty, true));
    snapshot.history_identity = L"account-a";
    snapshot.fetched_at = 123;
    assert(RestoreCachedQuota(failed, snapshot, true));
    assert(failed.has_data && failed.using_cached_data && failed.fetched_at == 123);
    assert(failed.usage.rows[0].quota.remaining == 474.5);
    assert(failed.status.find(L"缓存") != std::wstring::npos);
    QoderSnapshot again;
    assert(RestoreCachedQuota(again, failed, true) && again.fetched_at == 123);
    QoderSnapshot changed;
    changed.history_identity = L"account-b";
    assert(!RestoreCachedQuota(changed, failed, true) && !changed.has_data);
    QoderSnapshot recovered;
    assert(TraeUsage::ParseUsage(LR"({"usage_summary":{"total_amount":600,"consumed_amount":200}})", recovered));
    assert(!RestoreCachedQuota(recovered, failed, true) && !recovered.using_cached_data);
    if (argc > 1 && std::wcscmp(argv[1], L"--live") == 0)
    {
        QoderSnapshot live;
        TraeUsage::Refresh(live, true);
        if (!live.has_data)
        {
            std::wprintf(L"Live query failed: %ls\n", live.status.c_str());
            return 1;
        }
        const auto& quota = live.usage.rows.at(0).quota;
        std::wprintf(L"TraeCN remaining/total: %.2f/%.2f\n", quota.remaining, quota.total);
    }
    return 0;
}
