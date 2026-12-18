// Standalone GDI regression/preview runner. Only the reported device DPI is
// substituted, exercising the real renderer without changing Windows settings.
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <cassert>
#include <iostream>

namespace {
    int test_dpi = 96;
    int DrawingDeviceCaps(HDC dc, int index)
    {
        return index == LOGPIXELSX || index == LOGPIXELSY ? test_dpi : ::GetDeviceCaps(dc, index);
    }
}
#define GetDeviceCaps DrawingDeviceCaps
#include "AIUsagePlugin.cpp"
#undef GetDeviceCaps

namespace {
    constexpr COLORREF background = RGB(246, 247, 249);
    struct Surface
    {
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap{};
        HGDIOBJ previous{};
        void* pixels{};
        int width, height;
        Surface(int w, int h) : width(w), height(h)
        {
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
            bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            assert(bitmap);
            previous = SelectObject(dc, bitmap);
            Clear();
        }
        void Clear() const
        {
            RECT bounds{0, 0, width, height};
            HBRUSH brush = CreateSolidBrush(background);
            FillRect(dc, &bounds, brush);
            DeleteObject(brush);
        }
        void Save(const std::filesystem::path& path) const
        {
            GdiFlush();
            BITMAPFILEHEADER file{};
            file.bfType = 0x4d42;
            file.bfOffBits = sizeof(file) + sizeof(BITMAPINFOHEADER);
            file.bfSize = file.bfOffBits + width * height * 4;
            BITMAPINFOHEADER info{sizeof(info), width, -height, 1, 32, BI_RGB};
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(&file), sizeof(file));
            out.write(reinterpret_cast<const char*>(&info), sizeof(info));
            out.write(static_cast<const char*>(pixels), width * height * 4);
            assert(out);
        }
        ~Surface()
        {
            SelectObject(dc, previous);
            DeleteObject(bitmap);
            DeleteDC(dc);
        }
    };

    void Publish(QuotaProvider provider, double remaining, double total = 100, bool available = true)
    {
        QoderSnapshot snapshot;
        snapshot.has_data = available;
        snapshot.fetched_at = 1;
        QoderQuotaRow row;
        row.quota.total = total;
        row.quota.remaining = remaining;
        snapshot.usage.rows.push_back(row);
        CAIUsagePlugin::Instance().PublishSnapshot(std::move(snapshot), provider);
    }
}

int wmain(int argc, wchar_t** argv)
{
    {
        JsonValue root;
        QoderUsage usage;
        assert(JsonParser(L"{\"displayMode\":\"qoder\",\"qoderUsage\":{\"userQuota\":{\"total\":0,\"used\":0,\"remaining\":0}}}").Parse(root));
        assert(ParseUsage(root, usage) && usage.rows.size() == 1);
        QoderSnapshot snapshot;
        snapshot.usage = usage;
        snapshot.has_data = true;
        assert(CompactSummary(snapshot, QuotaProvider::Qoder) == L"Qoder 0/0");
        snapshot.using_cached_data = true;
        assert(CompactValue(snapshot, QuotaProvider::Qoder) == L"0/0*");
        snapshot.using_cached_data = false;
        JsonValue missing;
        QoderUsage missing_usage;
        assert(JsonParser(L"{\"qoderUsage\":{\"userQuota\":{}}}").Parse(missing));
        assert(ParseUsage(missing, missing_usage) && missing_usage.rows.empty());
        snapshot.has_data = false;
        assert(CompactSummary(snapshot, QuotaProvider::Qoder) == L"Qoder --/--");
    }
    const std::filesystem::path output = argc > 1 ? argv[1] : L".";
    std::filesystem::create_directories(output);
    auto& plugin = CAIUsagePlugin::Instance();
    const wchar_t* ids[] = {L"QoderUsageQuota9", L"QoderCNUsageQuota", L"WorkBuddyInternationalCredits", L"WorkBuddyCredits",
        L"TraeCNCredits", L"MiniMaxCodeCNCredits"};
    for (int i = 0; i < static_cast<int>(QuotaProvider::Count); ++i)
    {
        assert(plugin.GetItem(i));
        assert(std::wstring(plugin.GetItem(i)->GetItemId()) == ids[i]);
        assert(plugin.GetItem(i)->IsDoubleLineExclusive() == 0);
        assert(plugin.GetItem(i)->OnItemInfo(IPluginItem::IIT_TASKBAR_SHARED_BORDER, nullptr, nullptr));
    }
    assert(!plugin.GetItem(6));
    assert(std::wstring(plugin.GetItem(5)->GetItemName()) == L"MiniMaxCodeCN");
    assert(plugin.GetCommandCount() == 8 && std::wstring(plugin.GetCommandName(7)).find(L"MiniMaxCodeCN") != std::wstring::npos);
    {
        constexpr auto provider = QuotaProvider::MiniMaxCodeChina;
        g_popup_provider = provider;
        MiniMaxCodeUsage::Credits credits;
        credits.expected = credits.received = 1;
        credits.free.total = credits.free.remaining = 400;
        credits.free.expires_at = 1800115200;
        QoderSnapshot live;
        live.history_identity = L"session-a";
        assert(credits.Finish(live, true));
        plugin.PublishSnapshot(live, provider);
        assert(CompactSummary(plugin.Snapshot(provider), provider) == L"MiniMaxCodeCN 400/400");
        const auto lines = BuildDetailLines();
        assert(std::find(lines.begin(), lines.end(), std::make_pair(std::wstring(L"赠送积分"), std::wstring(L"400/400"))) != lines.end());
        assert(std::wstring(plugin.GetTooltipInfo()).find(L"MiniMaxCodeCN: 已连接 | 400/400") != std::wstring::npos);
        QoderSnapshot failed;
        failed.history_identity = live.history_identity;
        plugin.PublishSnapshot(failed, provider);
        assert(CompactValue(plugin.Snapshot(provider), provider) == L"400/400*");
        failed.history_identity = L"session-b";
        plugin.PublishSnapshot(failed, provider);
        assert(CompactValue(plugin.Snapshot(provider), provider) == L"--/--");
        plugin.PublishSnapshot(live, provider);
        plugin.PublishSnapshot({}, provider);
        assert(!plugin.Snapshot(provider).has_data);
    }
    for (int dpi : {96, 120, 144, 192})
    {
        test_dpi = dpi;
        // Match the original host: 32-DIP total height, 16-DIP rows.
        const int row_height = MulDiv(32, dpi, 96) / 2;
        const int track_height = MulDiv(2, dpi, 96);
        const int text_height = row_height - 4 - track_height - 1;
        Surface surface(MulDiv(480, dpi, 96), row_height * 8);
        HFONT font = CreateFontW(-MulDiv(12, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        const HGDIOBJ previous = SelectObject(surface.dc, font);
        const int x = 8;
        Publish(QuotaProvider::WorkBuddyChina, 2200, 2200);
        const int width = plugin.GetItem(3)->GetItemWidthEx(surface.dc);
        const double balances[] = {100, 80.74, 50, 20, 0, 125, 0, 0};
        for (int row = 0; row < 8; ++row)
        {
            const int provider_index = row == 5 ? 2 : row % 4;
            const auto provider = static_cast<QuotaProvider>(provider_index);
            const bool has_data = row != 7;
            Publish(provider, balances[row], row == 6 ? 0 : 100, has_data);
            auto* item = plugin.GetItem(provider_index);
            const int y = row * row_height;
            const COLORREF text_before = GetTextColor(surface.dc);
            RECT clip_bounds{};
            const int clip_before = GetClipBox(surface.dc, &clip_bounds);
            item->DrawItem(surface.dc, x, y, width, row_height, row % 2 != 0);
            assert(GetCurrentObject(surface.dc, OBJ_FONT) == font);
            assert(GetTextColor(surface.dc) == text_before);
            RECT clip{};
            assert(GetClipBox(surface.dc, &clip) == clip_before);
            const int top = y;
            // The outline and text background leave the host background untouched.
            assert(GetPixel(surface.dc, x, top) == background);
            assert(GetPixel(surface.dc, x + 1, top + 1) == background);
            assert(GetPixel(surface.dc, x - 1, top) == background);
            assert(GetPixel(surface.dc, x + width, top) == background);
            const COLORREF first_fill = GetPixel(surface.dc, x + 2, top + 2);
            const COLORREF expected = row == 0 || row == 1 || row == 5 ? RGB(116, 170, 132)
                : row == 2 ? RGB(213, 174, 75)
                : row == 3 ? RGB(207, 128, 123) : RGB(194, 202, 211);
            assert(first_fill == background);
            assert(GetPixel(surface.dc, x + width - 2, top + 1) == background);
            assert(GetPixel(surface.dc, x + 2, top + row_height - 3) == expected);
            int first_ink = row_height, last_ink = -1;
            for (int scan_y = top + 3; scan_y < top + row_height - 2 - track_height; ++scan_y)
                for (int pixel = x + 3; pixel < x + width - 3; ++pixel)
                    if (GetPixel(surface.dc, pixel, scan_y) != background)
                    {
                        first_ink = (std::min)(first_ink, scan_y - top);
                        last_ink = (std::max)(last_ink, scan_y - top);
                    }
            assert(last_ink >= first_ink);
            const int top_space = first_ink - 3;
            const int bottom_space = row_height - 3 - track_height - last_ink;
            if (std::abs(top_space - bottom_space) > 1)
            {
                std::cerr << "Centering failure: dpi=" << dpi << " row=" << row << " top=" << top_space << " bottom=" << bottom_space << "\n";
                surface.Save(output / L"centering-debug.bmp");
            }
            assert(std::abs(top_space - bottom_space) <= 1);
            HFONT compact_font = QuotaFont(surface.dc, text_height);
            const HGDIOBJ host_font = SelectObject(surface.dc, compact_font);
            const auto summary = CompactSummary(plugin.Snapshot(provider), provider);
            SIZE text{};
            GetTextExtentPoint32W(surface.dc, summary.c_str(), static_cast<int>(summary.size()), &text);
            assert(text.cx <= width - 2 * QuotaScale(surface.dc, 4));
            const auto ink = QuotaInkBounds(surface.dc, summary);
            assert(ink.second - ink.first <= text_height);
            SelectObject(surface.dc, host_font);
            DeleteObject(compact_font);
        }
        // The taskbar renderer draws the same partially filled 100-credit cell
        // horizontally for all providers, including MiniMaxCodeCN.
        for (int provider_index = 0; provider_index < static_cast<int>(QuotaProvider::Count); ++provider_index)
        {
            const auto provider = static_cast<QuotaProvider>(provider_index);
            Publish(provider, 3071.5, 3400);
            auto* item = plugin.GetItem(provider_index);
            Surface segmented(MulDiv(480, dpi, 96), row_height + 8);
            const HGDIOBJ segmented_font = SelectObject(segmented.dc, font);
            const int item_width = segmented.width - 8;
            const int item_x = 4, item_y = 4;
            item->DrawItem(segmented.dc, item_x, item_y, item_width, row_height, false);

            const int track_height = (std::min)((std::max)(1, QuotaScale(segmented.dc, 2)),
                (std::max)(1, (row_height - 4) / 3));
            const int track_left = item_x + 2;
            const int track_top = item_y + row_height - 2 - track_height;
            const int inner_width = item_width - 4;
            const int cell_width = (inner_width - 33) / 34;
            const int partial_cell_left = track_left + 30 * (cell_width + 1);
            const int partial_fill_width = static_cast<int>(std::lround(cell_width * 0.715));
            assert(partial_fill_width > 0 && partial_fill_width < cell_width);
            for (int pixel = 0; pixel < cell_width; ++pixel)
            {
                const COLORREF expected_pixel = pixel < partial_fill_width
                    ? RGB(116, 170, 132) : RGB(194, 202, 211);
                assert(GetPixel(segmented.dc, partial_cell_left + pixel, track_top) == expected_pixel);
                assert(GetPixel(segmented.dc, partial_cell_left + pixel, track_top + track_height - 1) == expected_pixel);
            }
            SelectObject(segmented.dc, segmented_font);
        }
        // Names stay at the left inset while values of different lengths share
        // the right inset, even when the host gives the item extra width.
        {
            const int alignment_width = MulDiv(300, dpi, 96);
            Surface aligned(alignment_width + 16, 2 * row_height + 8);
            const HGDIOBJ aligned_font = SelectObject(aligned.dc, font);
            Publish(QuotaProvider::WorkBuddyChina, 3400, 3400);
            plugin.GetItem(3)->DrawItem(aligned.dc, 8, 4, alignment_width, row_height, false);
            Publish(QuotaProvider::WorkBuddyChina, 593.2, 600);
            plugin.GetItem(3)->DrawItem(aligned.dc, 8, 4 + row_height, alignment_width, row_height, false);
            const int padding = (std::max)(3, QuotaScale(aligned.dc, 4));
            const int name_end = 8 + padding + MulDiv(70, dpi, 96);
            int last_ink[2] = {-1, -1};
            for (int dy = 0; dy < row_height - track_height - 5; ++dy)
            {
                const int top = 4 + 3 + dy;
                for (int px = 8 + padding; px < name_end; ++px)
                    assert(GetPixel(aligned.dc, px, top) == GetPixel(aligned.dc, px, top + row_height));
                for (int row = 0; row < 2; ++row)
                    for (int px = name_end; px < 8 + alignment_width - 2; ++px)
                        if (GetPixel(aligned.dc, px, top + row * row_height) != background)
                            last_ink[row] = (std::max)(last_ink[row], px);
            }
            assert(last_ink[0] > name_end && last_ink[1] > name_end);
            assert(std::abs(last_ink[0] - last_ink[1]) <= 1);
            assert(last_ink[0] < 8 + alignment_width - padding + 1);
            SelectObject(aligned.dc, aligned_font);
        }
        Publish(QuotaProvider::Qoder, 2180, 2700);
        Publish(QuotaProvider::WorkBuddyChina, 2200, 2200);
        const int column_width = (std::max)(plugin.GetItem(0)->GetItemWidthEx(surface.dc),
            plugin.GetItem(3)->GetItemWidthEx(surface.dc));
        Surface column(column_width + 16, 2 * row_height + 8);
        const HGDIOBJ column_font = SelectObject(column.dc, font);
        plugin.GetItem(0)->DrawItem(column.dc, 8, 4, column_width, row_height + 1, false);
        plugin.GetItem(3)->DrawItem(column.dc, 8, 4 + row_height, column_width, row_height, false);
        const int separator = 4 + row_height;
        for (int pixel = 8; pixel < 8 + column_width; ++pixel)
            assert(GetPixel(column.dc, pixel, separator) == background);
        for (int pixel = 9; pixel < 7 + column_width; ++pixel)
        {
            assert(GetPixel(column.dc, pixel, separator - 1) == background);
            assert(GetPixel(column.dc, pixel, separator + 1) == background);
        }
        const auto color_runs = [&](int scan_y, int expected) {
            int runs = 0;
            bool colored = false;
            int previous_end = -1;
            for (int pixel = 10; pixel < column_width + 6; ++pixel)
            {
                const bool next = GetPixel(column.dc, pixel, scan_y) == RGB(116, 170, 132);
                if (next && !colored)
                {
                    if (previous_end >= 0) assert(pixel - previous_end == 1);
                    ++runs;
                }
                if (!next && colored) previous_end = pixel;
                colored = next;
            }
            assert(runs == expected);
        };
        color_runs(separator - 1 - track_height, 22);
        color_runs(separator - 2, 22); // the partial cell fills left-to-right
        color_runs(2 * row_height + 2 - track_height, 22);
        color_runs(2 * row_height + 1, 22);
        const int full_grid_width = ((column_width - 4 - 21) / 22) * 22 + 21;
        for (int pixel = 10 + full_grid_width; pixel < column_width + 6; ++pixel)
            assert(GetPixel(column.dc, pixel, 2 * row_height + 1) == RGB(194, 202, 211));
        const auto equal_widths = [&](int scan_y, int expected_count, double partial_fraction = 1.0) {
            std::vector<int> widths;
            int start = -1;
            int previous_end = -1;
            for (int pixel = 10; pixel <= column_width + 6; ++pixel)
            {
                const bool colored = pixel < column_width + 6 && GetPixel(column.dc, pixel, scan_y) == RGB(116, 170, 132);
                if (colored && start < 0)
                {
                    if (previous_end >= 0) assert(pixel - previous_end == 1);
                    start = pixel;
                }
                if (!colored && start >= 0)
                {
                    widths.push_back(pixel - start);
                    previous_end = pixel;
                    start = -1;
                }
            }
            assert(static_cast<int>(widths.size()) == expected_count);
            for (int i = 0; i < expected_count - 1; ++i) assert(widths[i] == widths.front());
            if (partial_fraction < 1.0) assert(widths.back() > 0 && widths.back() < widths.front());
            else assert(widths.back() == widths.front());
        };
        equal_widths(separator - 2, 22, 0.8);
        equal_widths(2 * row_height + 1, 22);
        // The entire text panel stays free of progress colors and gray grid gaps.
        for (int scan_y = 6; scan_y < separator - 1 - track_height; ++scan_y)
            for (int pixel = 10; pixel < column_width + 6; ++pixel)
            {
                const COLORREF color = GetPixel(column.dc, pixel, scan_y);
                assert(color != RGB(116, 170, 132));
                assert(color != RGB(194, 202, 211));
            }
        column.Save(output / (L"column-" + std::to_wstring(dpi) + L"dpi.bmp"));
        Publish(QuotaProvider::Qoder, 2700, 2700);
        plugin.GetItem(0)->DrawItem(column.dc, 8, 4, column_width, row_height + 1, false);
        color_runs(separator - 1 - track_height, 27);
        equal_widths(separator - 2, 27);
        SelectObject(column.dc, column_font);
        surface.Save(output / (L"quota-" + std::to_wstring(dpi) + L"dpi.bmp"));
        const DWORD handles = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        for (int i = 0; i < 1000; ++i)
            plugin.GetItem(0)->DrawItem(surface.dc, 0, 0, width, row_height, false);
        assert(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == handles);
        // Short/narrow rectangles must clip safely and restore all DC state.
        plugin.GetItem(0)->DrawItem(surface.dc, 0, 0, 3, 3, false);
        SelectObject(surface.dc, previous);
        DeleteObject(font);
        std::wcout << dpi << L" DPI: original 16-DIP rows, optically centered text, equal-width cells / 1px gaps, depletion and GDI state passed\n";
    }
    return 0;
}
