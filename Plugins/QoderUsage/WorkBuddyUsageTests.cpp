#include <windows.h>
#include "QoderUsagePlugin.h"
#include "WorkBuddyUsage.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
    int failures{};
    void Check(bool passed, const char* message)
    {
        if (!passed) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
    }

    void CheckQueryExecutablePath()
    {
        using WorkBuddyUsage::Edition;
        using WorkBuddyUsage::QueryExecutablePath;
        namespace fs = std::filesystem;
        const auto temp = fs::temp_directory_path();
        const auto install = temp /
            (L"WorkBuddyUsageTests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        if (!fs::create_directory(install)) { Check(false, "create unique install fixture"); return; }
        const auto launcher = install / L"WorkBuddy.exe";
        const auto activation = install / L"activation.record";
        const auto active_runtime = install / L"versions" / L"5.12.3" / L"WorkBuddy-app.exe";
        const auto staged_runtime = install / L"versions" / L"5.13.0" / L"WorkBuddy-app.exe";
        Check(QueryExecutablePath(Edition::China, launcher.wstring()) == launcher.wstring(), "legacy executable");
        fs::create_directories(active_runtime.parent_path());
        fs::create_directories(staged_runtime.parent_path());
        std::ofstream(active_runtime).put('\n');
        std::ofstream(staged_runtime).put('\n');
        Check(QueryExecutablePath(Edition::China, launcher.wstring()).empty(), "no launcher execution during activation");
        std::ofstream(activation) << "WB-ACTIVATION-1\n1\nhealthy\n5.12.3\n-\n0\n";
        Check(QueryExecutablePath(Edition::China, launcher.wstring()) == active_runtime.wstring(),
            "active version takes precedence over newer staged version");
        Check(QueryExecutablePath(Edition::China, staged_runtime.wstring()) == staged_runtime.wstring(), "explicit runtime path");
        Check(QueryExecutablePath(Edition::International, launcher.wstring()) == launcher.wstring(), "international path is independent");
        fs::remove(active_runtime);
        Check(QueryExecutablePath(Edition::China, launcher.wstring()).empty(), "missing active runtime cannot use another version");
        std::ofstream(activation) << "WB-ACTIVATION-1\n2\nhealthy\n5.13.0\n5.12.3\n0\n";
        Check(QueryExecutablePath(Edition::China, launcher.wstring()) == staged_runtime.wstring(), "activation changes take effect on refresh");
        std::ofstream(activation) << "WB-ACTIVATION-1\n3\nhealthy\n5.13.0/../5.13.0\n-\n0\n";
        Check(QueryExecutablePath(Edition::China, launcher.wstring()).empty(), "activation must specify one version component");
        fs::remove_all(install);
    }
}

int main(int argc, char** argv)
{
    CheckQueryExecutablePath();
    QoderSnapshot snapshot;
    Check(WorkBuddyUsage::ParseSummary(LR"({"code":0,"account":"0123456789abcdef","data":{
      "SubscriptionPackageName":"Trial","Packages":[
       {"PackageCode":"trial","CapacityUnit":"credits","CycleTotalCapacity":"500","CycleRemainCapacity":"420.25","CycleFrozenCapacity":"10"},
       {"PackageCode":"gift","CapacityUnit":"credits","CycleTotalCapacity":100,"CycleRemainCapacity":80},
       {"CapacityUnit":"tokens","CycleTotalCapacity":1000000,"CycleRemainCapacity":999999}],
      "CreditGroups":[{"CycleTotalCapacity":"600","CycleRemainCapacity":"500.25"}]}})", snapshot), "valid numeric strings and numbers");
    Check(snapshot.has_data && snapshot.usage.rows.size() == 2, "credits only; groups must not double-count packages");
    if (snapshot.usage.rows.size() == 2)
    {
        Check(std::abs(snapshot.usage.rows[0].quota.remaining - 420.25) < 1e-9, "reserved must not be deducted a second time");
        Check(snapshot.usage.rows[0].quota.reserved == 10, "preserve reserved separately");
        Check(std::abs(snapshot.usage.total_usage_percentage - 99.75 / 600 * 100) < 1e-9, "aggregate ratio");
    }
    Check(snapshot.history_identity == L"workbuddy-cn-0123456789abcdef", "account-isolated history");
    const std::wstring international_json = LR"({"code":0,"account":"0123456789abcdef","data":{"Packages":[
      {"CapacityUnit":"credit","CycleTotalCapacity":"250","CycleRemainCapacity":"250"},
      {"CapacityUnit":"credits","CycleTotalCapacity":"100","CycleRemainCapacity":"100"}],
      "CreditGroups":[{"CycleTotalCapacity":"350","CycleRemainCapacity":"350"}]}})";
    QoderSnapshot international;
    Check(WorkBuddyUsage::ParseSummary(international_json, international, WorkBuddyUsage::Edition::International), "international summary");
    Check(international.usage.rows.size() == 2 && international.usage.rows[0].quota.remaining + international.usage.rows[1].quota.remaining == 350,
        "singular credit signup grant is included exactly once");
    Check(international.history_identity == L"workbuddy-global-0123456789abcdef" && international.history_identity != snapshot.history_identity,
        "same uid across editions must have separate history");
    Check(international.usage.detail_url == L"https://www.workbuddy.ai/profile/plans-usage" &&
        snapshot.usage.detail_url == L"https://www.workbuddy.cn/profile/plans-usage", "edition-specific website links");
    for (const wchar_t* malformed : {
        LR"({"code":1,"data":{"Packages":[]}})",
        LR"({"data":{"Packages":[]}})",
        LR"({"code":0,"data":{}})",
        LR"({"code":0,"data":{"Packages":null}})",
        LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"credits","CycleTotalCapacity":"500"}]}})",
        LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"credits","CycleTotalCapacity":"NaN","CycleRemainCapacity":0}]}})",
        LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"credits","CycleTotalCapacity":"100oops","CycleRemainCapacity":0}]}})",
        LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"credits","CycleTotalCapacity":100,"CycleRemainCapacity":-1}]}})",
        LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"tokens","CycleTotalCapacity":100,"CycleRemainCapacity":50}]}})" })
    {
        QoderSnapshot bad;
        Check(!WorkBuddyUsage::ParseSummary(malformed, bad) && !bad.has_data, "invalid response must not become a zero balance");
    }
    QoderSnapshot zero;
    Check(WorkBuddyUsage::ParseSummary(LR"({"code":0,"data":{"Packages":[]}})", zero) && zero.has_data, "known empty balance");
    QoderSnapshot rollover;
    Check(WorkBuddyUsage::ParseSummary(LR"({"code":0,"data":{"Packages":[{"CapacityUnit":"credits","CycleTotalCapacity":100,"CycleRemainCapacity":120}]}})", rollover)
        && rollover.usage.rows[0].quota.remaining == 120 && rollover.usage.total_usage_percentage == 0, "rollover credits remain visible without negative used percentage");
    if (argc > 1 && std::string(argv[1]) == "--live")
    {
        for (const auto edition : { WorkBuddyUsage::Edition::China, WorkBuddyUsage::Edition::International })
        {
            QoderSnapshot live;
            WorkBuddyUsage::Refresh(live, false, edition);
            Check(live.has_data, "installed WorkBuddy runtime and live billing query");
            double total = 0, remaining = 0;
            for (const auto& row : live.usage.rows) { total += row.quota.total; remaining += row.quota.remaining; }
            std::wcout << (edition == WorkBuddyUsage::Edition::China ? L"China" : L"International")
                << L" live status: " << live.status << L"; credits " << remaining << L"/" << total << L'\n';
        }
    }
    std::cout << (failures ? "FAILED" : "PASSED") << ": WorkBuddy billing parsing and credential transport\n";
    return failures ? 1 : 0;
}
