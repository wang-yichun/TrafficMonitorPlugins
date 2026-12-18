#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>

#include "TraeUsage.h"
#include "AIUsagePlugin.h"
#include "QuotaHttp.h"
#include "DailyCheckin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    using namespace QuotaHttp;

    // Trae's stored sign-in envelope uses a six-byte format ID followed by
    // 32 random bytes and AES-CBC data. Verify the SHA-512 prefix before use.
    bool DecodeEnvelope(const std::wstring& encoded, JsonValue& result)
    {
        static constexpr std::array<BYTE, 64> salts[] = {
            {77,212,194,230,184,49,98,9,14,82,179,199,166,115,59,164,28,178,70,43,130,154,181,138,25,107,57,219,87,23,117,36,244,155,175,127,8,232,214,141,38,167,46,55,193,169,90,47,31,5,165,24,146,174,242,148,151,50,182,42,56,170,221,88},
            {73,12,194,18,146,176,93,12,192,108,203,233,31,185,46,33,181,167,197,56,129,29,200,94,39,169,110,40,16,78,28,246,156,113,102,239,171,35,40,7,57,13,167,138,139,145,228,156,68,180,154,67,254,185,65,161,228,111,38,86,230,19,228,123}
        };
        static constexpr BYTE ids[][6] = {{0x74,0x63,0x05,0x10,0,0},{0x12,0x39,0x20,0x20,0x02,0x03}};
        DWORD length{};
        if (encoded.size() > 1024 * 1024 || !CryptStringToBinaryW(encoded.c_str(), 0,
            CRYPT_STRING_BASE64, nullptr, &length, nullptr, nullptr) || length <= 102 ||
            (length - 38) % 16 != 0) return false;
        std::vector<BYTE> bytes(length);
        if (!CryptStringToBinaryW(encoded.c_str(), 0, CRYPT_STRING_BASE64,
            bytes.data(), &length, nullptr, nullptr)) return false;
        size_t index = 0;
        while (index < 2 && !std::equal(bytes.begin(), bytes.begin() + 6, ids[index])) ++index;
        if (index == 2) return false;
        auto inner = Hash(BCRYPT_SHA512_ALGORITHM, {bytes.begin() + 6, bytes.begin() + 38}, 64);
        if (inner.size() != 64) return false;
        inner.insert(inner.end(), salts[index].begin(), salts[index].end());
        auto key = Hash(BCRYPT_SHA512_ALGORITHM, inner, 64);
        if (key.size() != 64) return false;
        Crypto c;
        if (BCryptOpenAlgorithmProvider(&c.alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0 ||
            BCryptSetProperty(c.alg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(
                const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)), sizeof(BCRYPT_CHAIN_MODE_CBC), 0) < 0 ||
            BCryptGenerateSymmetricKey(c.alg, &c.key, nullptr, 0, key.data(), 16, 0) < 0) return false;
        std::array<BYTE, 16> iv{};
        std::copy_n(key.begin() + 16, 16, iv.begin());
        std::vector<BYTE> plain(length - 38);
        ULONG written{};
        if (BCryptDecrypt(c.key, bytes.data() + 38, length - 38, nullptr, iv.data(), 16,
            plain.data(), static_cast<ULONG>(plain.size()), &written, BCRYPT_BLOCK_PADDING) < 0 || written <= 64) return false;
        plain.resize(written);
        std::vector<BYTE> body(plain.begin() + 64, plain.end());
        const auto digest = Hash(BCRYPT_SHA512_ALGORITHM, body, 64);
        if (digest.size() != 64 || !std::equal(digest.begin(), digest.end(), plain.begin())) return false;
        const auto text = Wide(body);
        SecureZeroMemory(plain.data(), plain.size());
        SecureZeroMemory(body.data(), body.size());
        SecureZeroMemory(key.data(), key.size());
        return ParseJson(text, result);
    }

    bool LoadCredential(std::wstring& token, std::wstring& uid)
    {
        const auto appdata = Environment(L"APPDATA");
        if (appdata.empty()) return false;
        const auto path = std::filesystem::path(appdata) / L"Trae CN" / L"User" / L"globalStorage" / L"storage.json";
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (error || size == 0 || size > 16 * 1024 * 1024) return false;
        std::ifstream file(path, std::ios::binary);
        std::vector<BYTE> bytes((std::istreambuf_iterator<char>(file)), {});
        JsonValue storage, auth;
        if (!ParseJson(Wide(bytes), storage)) return false;
        const auto entry = storage.Get(L"iCubeAuthInfo://icube.cloudide");
        if (!entry || entry->type != JsonValue::Type::String) return false;
        const auto& text = entry->string;
        if (text.empty() || !(text.front() == L'{' ? ParseJson(text, auth) : DecodeEnvelope(text, auth))) return false;
        const auto t = auth.Get(L"token"), u = auth.Get(L"userId");
        if (!t || t->type != JsonValue::Type::String || !u) return false;
        token = t->string;
        uid = u->type == JsonValue::Type::String ? u->string : std::wstring{};
        if (u->type == JsonValue::Type::Number && u->number >= 0 && u->number < 9007199254740992.0)
            uid = std::to_wstring(static_cast<unsigned long long>(u->number));
        const auto safe = [](const std::wstring& s) {
            return !s.empty() && s.size() < 16384 && s.find_first_of(L"\r\n") == std::wstring::npos;
        };
        return safe(token) && safe(uid);
    }

    bool Query(const std::wstring& token, const std::wstring& uid, std::wstring& body, DWORD& status,
        DWORD& network_error, const std::wstring& proxy = {})
    {
        std::wstring headers = L"Content-Type: application/json\r\nAccept: application/json\r\n"
            L"Authorization: Cloud-IDE-JWT " + token + L"\r\nX-Cloudide-Token: " + token +
            L"\r\nx-ide-token: " + token + L"\r\nx-uid: " + uid +
            L"\r\nx-app-id: 6eefa01c-1036-4c7e-9ca5-d891f63bfcd8\r\nx-app-version: 0.1.69\r\nx-app-version-code: 20260917"
            L"\r\nx-ide-version: 3.4.38\r\nx-ide-version-code: 20260401\r\nx-ide-version-type: stable"
            L"\r\nx-device-type: windows\r\nx-os-version: Windows 10\r\nx-system-type: Windows\r\nX-User-Region: CN\r\n";
        char payload[] = "{\"require_usage\":true,\"req_source\":0}";
        return Request(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) TRAE-SOLO-CN/0.1.69 Chrome/120.0.6099.291 Electron/28.2.10 Safari/537.36",
            L"api.trae.cn", L"POST", L"/trae/api/v2/pay/ide_user_ent_usage", std::move(headers),
            payload, sizeof(payload) - 1, body, status, network_error, proxy);
    }
}

bool TraeUsage::ParseUsage(const std::wstring& json, QoderSnapshot& snapshot)
{
    JsonValue root;
    if (!ParseJson(json, root)) return false;
    if (const auto code = root.Get(L"code"); code && (code->type != JsonValue::Type::Number || code->number != 0)) return false;
    const auto summary = root.Get(L"usage_summary");
    QoderQuota quota;
    if (!summary || !Count(summary->Get(L"total_amount"), quota.total) ||
        !Count(summary->Get(L"consumed_amount"), quota.used)) return false;
    quota.remaining = (std::max)(0.0, quota.total - quota.used);
    quota.used_percentage = quota.total > 0 ? (std::min)(100.0, quota.used / quota.total * 100) : 0;
    QoderUsage usage;
    usage.detail_url = L"https://www.trae.cn/";
    usage.total_usage_percentage = quota.used_percentage;
    usage.quota_exceeded = quota.total > 0 && quota.remaining <= 0;
    usage.rows.push_back({ QoderQuotaKind::User, L"credits", L"Credits", quota });
    snapshot.usage = std::move(usage);
    snapshot.has_data = true;
    return true;
}

void TraeUsage::Refresh(QoderSnapshot& snapshot, bool chinese)
{
    snapshot.region = L"cn";
    snapshot.credential_label = chinese ? L"TraeCN 桌面登录（本机只读）" : L"Trae CN desktop sign-in (read-only)";
    std::wstring token, uid;
    if (!LoadCredential(token, uid))
    {
        // The IDE can replace storage.json while it is being read.
        Sleep(200);
        if (!LoadCredential(token, uid))
        {
            snapshot.status = chinese ? L"TraeCN 登录凭据缺失或无法读取" : L"Trae CN sign-in missing or unreadable";
            return;
        }
    }
    snapshot.history_identity = AccountIdentity(L"traecn-", uid);
    std::wstring body;
    DWORD status{}, network_error{};
    bool ok = Query(token, uid, body, status, network_error);
    if (!ok && (network_error != 0 || status == 429 || status >= 500))
    {
        Sleep(700);
        const auto proxy = network_error ? EnvironmentProxy(L"api.trae.cn") : std::wstring{};
        status = network_error = 0;
        ok = Query(token, uid, body, status, network_error, proxy);
    }
    if (ok)
    {
        // The desktop uses req_source 2 for SOLO CN check-in status.
        const auto checkin = [&](const std::wstring& proxy) {
            std::wstring response;
            DWORD check_status{}, check_error{};
            char payload[] = "{\"req_source\":2}";
            return Request(L"TrafficMonitor/AIUsage", L"api.trae.cn", L"POST",
                L"/trae/api/v2/ug/checkin_credits/status",
                L"Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Cloud-IDE-JWT " + token +
                L"\r\nx-uid: " + uid + L"\r\nx-app-id: 6eefa01c-1036-4c7e-9ca5-d891f63bfcd8\r\nX-User-Region: CN\r\n",
                payload, sizeof(payload) - 1, response, check_status, check_error, proxy) &&
                DailyCheckin::ParseTrae(response, snapshot);
        };
        if (!checkin({})) checkin(EnvironmentProxy(L"api.trae.cn"));
    }
    SecureZeroMemory(token.data(), token.size() * sizeof(wchar_t));
    if (!ok)
    {
        snapshot.status = status == 401 ? (chinese ? L"请重新登录 TraeCN" : L"Sign in to Trae CN again")
            : (chinese ? L"TraeCN 查询失败" : L"Trae CN request failed");
        if (status && status != 200) snapshot.status += L" (HTTP " + std::to_wstring(status) + L")";
        else if (network_error) snapshot.status += L" (WinHTTP " + std::to_wstring(network_error) + L")";
        return;
    }
    if (!ParseUsage(body, snapshot))
    {
        snapshot.status = chinese ? L"TraeCN 响应格式不支持" : L"Unsupported Trae CN response";
        return;
    }
    if (chinese && !snapshot.usage.rows.empty()) snapshot.usage.rows.front().label = L"积分";
    snapshot.status = chinese ? L"已连接" : L"Connected";
}

std::wstring TraeUsage::ExecutablePath()
{
    const auto local = Environment(L"LOCALAPPDATA");
    if (local.empty()) return {};
    const auto path = std::filesystem::path(local) / L"Programs" / L"Trae CN" / L"Trae CN.exe";
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) ? path.wstring() : std::wstring{};
}
