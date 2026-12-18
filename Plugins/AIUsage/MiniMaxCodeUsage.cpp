#include "QuotaHttp.h"
#include "DailyCheckin.h"
#include <algorithm>
#include <cmath>
#include "MiniMaxCodeUsage.h"

#include <ctime>
#include <filesystem>
#include <fstream>

namespace
{
    constexpr wchar_t kHost[] = L"agent.minimax.cn";
    constexpr int kPageSize = 50;
    constexpr int kMaxPages = 20;

    bool ReadJson(const std::filesystem::path& path, JsonValue& root)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error || !size || size > 1024 * 1024) return false;
        std::ifstream file(path, std::ios::binary);
        std::vector<BYTE> bytes(static_cast<size_t>(size));
        if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) return false;
        auto text = QuotaHttp::Wide(bytes);
        SecureZeroMemory(bytes.data(), bytes.size());
        const bool parsed = ParseJson(text, root);
        SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t));
        return parsed;
    }

    bool Matches(const JsonValue& object, const wchar_t* key, const wchar_t* expected)
    {
        const auto field = object.Get(key);
        return field && field->type == JsonValue::Type::String && field->string == expected;
    }

    struct Session
    {
        std::wstring token, identity;
        ~Session() { SecureZeroMemory(token.data(), token.size() * sizeof(wchar_t)); }

        bool Load()
        {
            const auto home = QuotaHttp::Environment(L"USERPROFILE");
            if (home.empty()) return false;
            const auto dir = std::filesystem::path(home) / L".minimax/auth/prod/cn/mcode-public";
            JsonValue state, auth;
            if (!ReadJson(dir / L"auth-state.json", state) || !Matches(state, L"status", L"authenticated") ||
                !Matches(state, L"region", L"cn") || !Matches(state, L"buildEnv", L"prod") ||
                !Matches(state, L"clientId", L"mcode-public") || !Matches(state, L"audience", L"agent-backend") ||
                !ReadJson(dir / L"auth.json", auth)) return false;

            const auto records = auth.Get(L"records"), generation = state.Get(L"generation");
            if (!records || !generation || generation->Number(-1) < 0) return false;
            for (const auto& [key, record] : records->object)
            {
                // MiniMax separates the region namespace and record ID with a JSON NUL.
                if (key.substr(0, key.find(L'\0')) != L"com.minimax.mcode.oauth.prod.cn" ||
                    !Matches(record, L"clientId", L"mcode-public") || !Matches(record, L"audience", L"agent-backend") ||
                    !Matches(record, L"tokenType", L"Bearer")) continue;
                const auto gen = record.Get(L"generation"), expiry = record.Get(L"expiresAtMs");
                const auto access = record.Get(L"accessToken"), epoch = record.Get(L"loginEpoch");
                if (!gen || gen->Number(-1) != generation->number || !expiry || expiry->Number() <= std::time(nullptr) * 1000LL ||
                    !epoch || epoch->String().empty() || !access || access->string.empty() || access->string.size() > 16384 ||
                    !std::all_of(access->string.begin(), access->string.end(), [](wchar_t c) { return c > 32 && c < 127; }))
                    continue;
                if (!token.empty()) return false; // Ambiguous active account.
                token = access->string;
                identity = QuotaHttp::AccountIdentity(L"minimaxcn-", epoch->string);
            }
            return !token.empty() && !identity.empty();
        }
    };
}

bool MiniMaxCodeUsage::Credits::AddPage(const std::wstring& body, long long now)
{
    JsonValue root;
    if (!ParseJson(body, root)) return false;
    const auto base = root.Get(L"base_resp"), count = root.Get(L"total_count"), details = root.Get(L"details");
    const auto code = base ? base->Get(L"status_code") : nullptr;
    if (!code || code->Number(-1) != 0 || !count || count->Number(-1) < 0 || count->number > kPageSize * kMaxPages ||
        std::floor(count->number) != count->number || !details || details->type != JsonValue::Type::Array) return false;
    if (expected < 0) expected = static_cast<int>(count->number);
    if (count->number != expected || details->array.size() > static_cast<size_t>(expected - received) ||
        (details->array.empty() && received < expected)) return false;
    for (const auto& item : details->array)
    {
        double expires{}, granted{}, remaining{}, consumed{};
        const auto type = item.Get(L"credit_type");
        if (!type || (type->Number() != 1 && type->Number() != 2) ||
            !QuotaHttp::Count(item.Get(L"expire_at_ms"), expires) || expires > 253402300799999.0 ||
            !QuotaHttp::Count(item.Get(L"granted_amount"), granted) || granted > 1e12 ||
            !QuotaHttp::Count(item.Get(L"remaining_amount"), remaining) || remaining > granted ||
            !QuotaHttp::Count(item.Get(L"consumed_amount"), consumed) || consumed > granted) return false;
        if (expires > 0 && expires <= now * 1000LL) continue;
        auto& quota = type->number == 1 ? purchased : free;
        quota.total += granted;
        quota.remaining += remaining;
        quota.used += consumed;
        const auto end = static_cast<long long>(expires / 1000);
        if (remaining > 0 && end > 0 && (!quota.expires_at || end < quota.expires_at)) quota.expires_at = end;
    }
    received += static_cast<int>(details->array.size());
    return true;
}

bool MiniMaxCodeUsage::Credits::Finish(QoderSnapshot& snapshot, bool chinese) const
{
    if (received != expected) return false;
    QoderUsage usage;
    const auto add = [&](QoderQuota quota, const wchar_t* key, const wchar_t* label) {
        if (quota.total <= 0) return;
        quota.used_percentage = 100.0 * quota.used / quota.total;
        quota.unit = chinese ? L"积分" : L"credits";
        usage.rows.push_back({ QoderQuotaKind::Package, key, label, quota });
    };
    add(free, L"free", chinese ? L"赠送积分" : L"Free credits");
    add(purchased, L"purchased", chinese ? L"购买积分" : L"Purchased credits");
    const double total = purchased.total + free.total;
    if (total > 0) usage.total_usage_percentage = 100.0 * (purchased.used + free.used) / total;
    usage.quota_exceeded = total > 0 && purchased.remaining + free.remaining == 0;
    snapshot.usage = std::move(usage);
    snapshot.has_data = true;
    snapshot.status = chinese ? L"已连接" : L"Connected";
    return true;
}

void MiniMaxCodeUsage::Refresh(QoderSnapshot& snapshot, bool chinese)
{
    snapshot.region = L"cn";
    snapshot.credential_label = chinese ? L"MiniMaxCodeCN 桌面登录（只读）" : L"MiniMaxCodeCN desktop sign-in (read-only)";
    Session session;
    if (!session.Load())
    {
        snapshot.status = chinese ? L"请打开 MiniMaxCodeCN 并确认登录" : L"Open MiniMaxCodeCN and check sign-in";
        return;
    }
    snapshot.history_identity = session.identity;
    Credits credits;
    const auto now = std::time(nullptr);
    const auto start = GetTickCount64();
    for (int page = 1; page <= kMaxPages && GetTickCount64() - start < 15000; ++page)
    {
        const auto path = L"/minimax-cloud/api/v1/credit/details?page_number=" + std::to_wstring(page)
            + L"&page_size=" + std::to_wstring(kPageSize) + L"&include_expired=false";
        DWORD status{}, error{};
        std::wstring body;
        const auto query = [&](const std::wstring& proxy) {
            status = error = 0;
            return QuotaHttp::Request(L"TrafficMonitor/AIUsage", kHost, L"GET", path.c_str(),
                L"Authorization: Bearer " + session.token + L"\r\nAccept: application/json\r\n",
                nullptr, 0, body, status, error, proxy);
        };
        bool ok = query({});
        if (!ok && error && GetTickCount64() - start < 15000)
            ok = query(QuotaHttp::EnvironmentProxy(kHost));
        if (!ok)
        {
            snapshot.status = status == 401 || status == 403
                ? (chinese ? L"请重新登录 MiniMaxCodeCN" : L"Sign in to MiniMaxCodeCN again")
                : (chinese ? L"MiniMaxCodeCN 查询失败" : L"MiniMaxCodeCN request failed");
            if (error) snapshot.status += L" (WinHTTP " + std::to_wstring(error) + L")";
            else if (status) snapshot.status += L" (HTTP " + std::to_wstring(status) + L")";
            return;
        }
        if (!credits.AddPage(body, now)) break;
        if (credits.Finish(snapshot, chinese))
        {
            // Status only. Never call the claim endpoint.
            const auto checkin = [&](const std::wstring& proxy) {
                DWORD check_status{}, check_error{};
                std::wstring response;
                return QuotaHttp::Request(L"TrafficMonitor/AIUsage", kHost, L"GET",
                    L"/minimax-cloud/api/v1/signin/status?timezone_id=Asia%2FShanghai",
                    L"Authorization: Bearer " + session.token + L"\r\nAccept: application/json\r\n",
                    nullptr, 0, response, check_status, check_error, proxy) &&
                    DailyCheckin::ParseMiniMax(response, snapshot);
            };
            if (!checkin({})) checkin(QuotaHttp::EnvironmentProxy(kHost));
            return;
        }
    }
    snapshot.status = chinese ? L"MiniMaxCodeCN 积分明细不完整或格式异常" : L"Invalid or incomplete MiniMaxCodeCN credit details";
}

std::wstring MiniMaxCodeUsage::ExecutablePath()
{
    const auto local = QuotaHttp::Environment(L"LOCALAPPDATA");
    if (local.empty()) return {};
    const auto path = std::filesystem::path(local) / L"Programs" / L"MiniMax Code" / L"MiniMax Code.exe";
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) ? path.wstring() : std::wstring{};
}
