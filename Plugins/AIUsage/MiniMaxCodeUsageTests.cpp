#include "MiniMaxCodeUsage.h"
#include "DailyCheckin.h"

#include <cassert>
#include <cstdio>
#include <cwchar>

int wmain(int argc, wchar_t** argv)
{
    QoderSnapshot badge;
    std::wstring days;
    for (int i = 1; i <= 7; ++i)
    {
        if (i > 1) days += L",";
        days += L"{\"day_no\":" + std::to_wstring(i) + L",\"points\":400,\"is_today\":" + (i == 1 ? L"true" : L"false") + L",\"status\":" + (i == 1 ? L"2" : L"1") + L"}";
    }
    const auto panel = L"{\"base_resp\":{\"status_code\":0},\"data\":{\"days\":[" + days + L"]}}";
    assert(DailyCheckin::ParseMiniMax(panel, badge));
    assert(badge.checkin_known && badge.checkin_active && !badge.checkin_done && badge.checkin_today == 400);
    QoderSnapshot invalid_badge;
    assert(!DailyCheckin::ParseMiniMax(LR"({"base_resp":{"status_code":0},"data":{"days":[]}})", invalid_badge) && !invalid_badge.checkin_known);
    using MiniMaxCodeUsage::Credits;
    const auto page = [](const std::wstring& rows, int count = 1, int code = 0) {
        return L"{\"base_resp\":{\"status_code\":" + std::to_wstring(code) + L"},\"total_count\":"
            + std::to_wstring(count) + L",\"details\":[" + rows + L"]}";
    };
    const std::wstring gift = LR"({"credit_type":2,"granted_amount":"400.00","remaining_amount":"350.50","consumed_amount":"49.50","expire_at_ms":300000})";
    const std::wstring paid = LR"({"credit_type":1,"granted_amount":100,"remaining_amount":75,"consumed_amount":25,"expire_at_ms":0})";
    const std::wstring old = LR"({"credit_type":2,"granted_amount":50,"remaining_amount":50,"consumed_amount":0,"expire_at_ms":100000})";
    Credits credits;
    QoderSnapshot snapshot;
    assert(credits.AddPage(page(gift + L"," + old, 3), 100));
    assert(!credits.Finish(snapshot, true) && !snapshot.has_data);
    assert(!credits.AddPage(page(paid, 2), 100));
    assert(credits.AddPage(page(paid, 3), 100));
    assert(credits.Finish(snapshot, true) && snapshot.has_data);
    assert(snapshot.usage.rows.size() == 2);
    assert(credits.free.total == 400 && credits.free.remaining == 350.5 && credits.free.expires_at == 300);
    assert(credits.purchased.total == 100 && credits.purchased.remaining == 75 && !credits.purchased.expires_at);
    assert(snapshot.usage.total_usage_percentage == 14.9);
    Credits empty;
    assert(empty.AddPage(page(L"", 0), 100) && empty.Finish(snapshot, false));
    assert(snapshot.has_data && snapshot.usage.rows.empty());
    assert(!Credits{}.AddPage(page(L""), 100));
    assert(!Credits{}.AddPage(page(gift, 1, 401), 100));
    assert(!Credits{}.AddPage(page(L"{}"), 100));
    assert(!Credits{}.AddPage(page(gift + L"," + paid), 100));
    assert(!Credits{}.AddPage(page(LR"({"credit_type":2,"granted_amount":10,"remaining_amount":12,"consumed_amount":0,"expire_at_ms":0})"), 100));
    assert(!Credits{}.AddPage(LR"({"total_count":0,"details":[]})", 100));
    std::puts("MiniMaxCodeCN credit parser passed");
    if (argc > 1 && std::wcscmp(argv[1], L"--live") == 0)
    {
        QoderSnapshot live;
        MiniMaxCodeUsage::Refresh(live, false);
        std::printf("Check-in known=%d active=%d done=%d credits=%.0f\n", live.checkin_known, live.checkin_active, live.checkin_done, live.checkin_today);
        if (!live.has_data) { std::printf("Failed: %ls\n", live.status.c_str()); return 1; }
        assert(!live.history_identity.empty() && live.region == L"cn");
        assert(!MiniMaxCodeUsage::ExecutablePath().empty());
        for (const auto& row : live.usage.rows)
            std::printf("%ls: %.2f/%.2f, expires %lld\n", row.key.c_str(), row.quota.remaining, row.quota.total, row.quota.expires_at);
    }
    return 0;
}
