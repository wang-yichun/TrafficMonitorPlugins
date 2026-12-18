#pragma once

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>
#include "JsonValue.h"

namespace QuotaHttp
{
    inline std::wstring Environment(const wchar_t* name)
    {
        const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
        if (!size || size > 32768) return {};
        std::wstring result(size, L'\0');
        const DWORD written = GetEnvironmentVariableW(name, result.data(), size);
        if (!written || written >= size) return {};
        result.resize(written);
        return result;
    }

    inline std::wstring Wide(const std::vector<BYTE>& bytes)
    {
        if (bytes.empty() || bytes.size() > 16 * 1024 * 1024) return {};
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), nullptr, 0);
        if (length <= 0) return {};
        std::wstring out(length, L'\0');
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), out.data(), length)) return {};
        return out;
    }

    struct Crypto
    {
        BCRYPT_ALG_HANDLE alg{};
        BCRYPT_KEY_HANDLE key{};
        ~Crypto()
        {
            if (key) BCryptDestroyKey(key);
            if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        }
    };

    inline std::vector<BYTE> Hash(LPCWSTR algorithm, const std::vector<BYTE>& input, DWORD size)
    {
        Crypto c;
        std::vector<BYTE> out(size);
        if (BCryptOpenAlgorithmProvider(&c.alg, algorithm, nullptr, 0) < 0 ||
            BCryptHash(c.alg, nullptr, 0, const_cast<PUCHAR>(input.data()),
                static_cast<ULONG>(input.size()), out.data(), size) < 0) return {};
        return out;
    }

    struct HttpHandle
    {
        HINTERNET value{};
        explicit HttpHandle(HINTERNET h) : value(h) {}
        ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
        operator HINTERNET() const { return value; }
    };

    inline std::wstring AccountIdentity(const wchar_t* prefix, const std::wstring& uid)
    {
        const auto* bytes = reinterpret_cast<const BYTE*>(uid.data());
        const auto digest = Hash(BCRYPT_SHA256_ALGORITHM, std::vector<BYTE>(bytes, bytes + uid.size() * sizeof(wchar_t)), 32);
        static constexpr wchar_t hex[] = L"0123456789abcdef";
        std::wstring identity = prefix;
        for (size_t i = 0; i < (std::min)(size_t{8}, digest.size()); ++i)
        {
            identity += hex[digest[i] >> 4];
            identity += hex[digest[i] & 15];
        }
        return digest.size() == 32 ? identity : std::wstring{};
    }

    // WinHTTP's automatic proxy does not necessarily honor HTTPS_PROXY.
    // Only use an explicitly configured HTTP proxy and respect NO_PROXY.
    inline std::wstring EnvironmentProxy(const std::wstring& host)
    {
        auto bypass = Environment(L"NO_PROXY");
        std::transform(bypass.begin(), bypass.end(), bypass.begin(), towlower);
        size_t start = 0;
        while (start < bypass.size())
        {
            const auto end = bypass.find_first_of(L",; \t", start);
            auto entry = bypass.substr(start, end == std::wstring::npos ? end : end - start);
            if (!entry.empty() && entry.front() == L'.') entry.erase(0, 1);
            if (entry == L"*" || entry == host ||
                (host.size() > entry.size() && !entry.empty() &&
                 host.compare(host.size() - entry.size(), entry.size(), entry) == 0 &&
                 host[host.size() - entry.size() - 1] == L'.')) return {};
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        auto url = Environment(L"HTTPS_PROXY");
        if (url.empty()) url = Environment(L"HTTP_PROXY");
        if (url.empty()) return {};
        if (url.find(L"://") == std::wstring::npos) url = L"http://" + url;
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTP ||
            !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength) return {};
        return std::wstring(parts.lpszHostName, parts.dwHostNameLength) + L":" + std::to_wstring(parts.nPort);
    }

    inline bool Request(const wchar_t* agent, const wchar_t* host, const wchar_t* method, const wchar_t* path,
        std::wstring headers, void* payload, DWORD length, std::wstring& body, DWORD& status,
        DWORD& network_error, const std::wstring& proxy)
    {
        const auto failed = [&]() { network_error = GetLastError(); return false; };
        const bool named_proxy = !proxy.empty();
        HttpHandle session(WinHttpOpen(agent,
            named_proxy ? WINHTTP_ACCESS_TYPE_NAMED_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            named_proxy ? proxy.c_str() : WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.value) return failed();
        WinHttpSetTimeouts(session, 15000, 15000, 15000, 15000);
        HttpHandle connection(WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0));
        if (!connection.value) return failed();
        HttpHandle request(WinHttpOpenRequest(connection, method, path,
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!request.value) return failed();
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect))) return failed();
        const BOOL sent = WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()),
            payload, length, length, 0);
        SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));
        if (!sent || !WinHttpReceiveResponse(request, nullptr)) return failed();
        DWORD size = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return failed();
        if (status != 200) return false;
        std::vector<BYTE> bytes;
        for (;;)
        {
            DWORD available{}, read{};
            if (!WinHttpQueryDataAvailable(request, &available)) return failed();
            if (!available) break;
            if (available > 1024 * 1024 || bytes.size() + available > 1024 * 1024) return false;
            const auto offset = bytes.size();
            bytes.resize(offset + available);
            if (!WinHttpReadData(request, bytes.data() + offset, available, &read)) return failed();
            if (!read) return false;
            bytes.resize(offset + read);
        }
        body = Wide(bytes);
        return !body.empty();
    }

    inline bool Count(const JsonValue* value, double& number)
    {
        if (!value) return false;
        if (value->type == JsonValue::Type::Number) number = value->number;
        else if (value->type == JsonValue::Type::String && !value->string.empty())
        {
            wchar_t* end{};
            number = wcstod(value->string.c_str(), &end);
            if (end != value->string.c_str() + value->string.size()) return false;
        }
        else return false;
        return std::isfinite(number) && number >= 0;
    }
}
