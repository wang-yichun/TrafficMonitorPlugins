#pragma once

#include "AIUsagePlugin.h"
#include "JsonValue.h"

// Only a valid, successful status response can enable the taskbar marker.
namespace DailyCheckin
{
    inline bool ParseTrae(const std::wstring& body, QoderSnapshot& snapshot)
    {
        JsonValue root;
        if (!ParseJson(body, root)) return false;
        if (const auto code = root.Get(L"code"); code &&
            (code->type != JsonValue::Type::Number || code->number != 0)) return false;
        const auto enabled = root.Get(L"enable"), checked = root.Get(L"checked_in");
        if (!enabled || !checked || enabled->type != JsonValue::Type::Boolean ||
            checked->type != JsonValue::Type::Boolean) return false;
        snapshot.checkin_known = true;
        snapshot.checkin_active = enabled->boolean;
        snapshot.checkin_done = checked->boolean;
        if (const auto credits = root.Get(L"credits"); credits && credits->type == JsonValue::Type::Number && credits->number > 0)
            snapshot.checkin_today = credits->number;
        return true;
    }

    inline bool ParseMiniMax(const std::wstring& body, QoderSnapshot& snapshot)
    {
        JsonValue root;
        if (!ParseJson(body, root)) return false;
        const auto base = root.Get(L"base_resp"), data = root.Get(L"data");
        const auto code = base ? base->Get(L"status_code") : nullptr;
        const auto days = data ? data->Get(L"days") : nullptr;
        if (!code || code->Number(-1) != 0 || !days || days->type != JsonValue::Type::Array || days->array.size() != 7)
            return false;
        bool claimable = false, done = false;
        double points = 0;
        unsigned mask = 0, claims = 0, today_count = 0;
        for (const auto& day : days->array)
        {
            const auto no = day.Get(L"day_no"), status = day.Get(L"status"), today = day.Get(L"is_today"), amount = day.Get(L"points");
            if (!no || no->Number(-1) < 1 || no->Number(-1) > 7 || std::floor(no->number) != no->number ||
                !status || status->Number(-1) < 1 || status->Number(-1) > 4 || std::floor(status->number) != status->number ||
                !today || today->type != JsonValue::Type::Boolean || !amount || amount->Number(-1) < 0)
                return false;
            const unsigned bit = 1u << static_cast<unsigned>(no->number);
            if (mask & bit) return false;
            mask |= bit;
            if (today->boolean && ++today_count > 1) return false;
            if (status->number == 2)
            {
                if (++claims > 1) return false;
                claimable = true;
                points = amount->number;
                if (const auto bonus = day.Get(L"bonus_points"); bonus && bonus->Number(-1) >= 0) points += bonus->number;
            }
            if (today->boolean && status->number == 3) done = true;
        }
        snapshot.checkin_known = true;
        snapshot.checkin_active = claimable || done;
        snapshot.checkin_done = !claimable && done;
        snapshot.checkin_today = points;
        return true;
    }
}
