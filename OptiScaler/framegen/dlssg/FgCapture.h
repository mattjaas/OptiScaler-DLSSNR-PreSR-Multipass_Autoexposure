#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <map>
#include <string>

namespace FgCapture
{
void Switch(uint64_t session, LUID adapter);
std::string Status();

inline const wchar_t* KnownProcess(const wchar_t* name)
{
    static constexpr const wchar_t* names[] = {
        L"SteelSeriesGG.exe", L"SteelSeriesGGClient.exe", L"SteelSeriesEngine.exe", L"SteelSeriesMoments.exe",
        L"SteelSeriesCapture.exe", L"obs64.exe", L"obs32.exe", L"Streamlabs OBS.exe", L"NVIDIA Overlay.exe",
        L"NVIDIA Share.exe", L"GameBar.exe", L"GameBarFTServer.exe", L"GameBarPresenceWriter.exe",
        L"bcastdvr.exe", L"gameoverlayui.exe", L"Discord.exe", L"DiscordPTB.exe", L"DiscordCanary.exe",
        L"Medal.exe", L"MedalEncoder.exe", L"Overwolf.exe", L"Outplayed.exe", L"InsightsCapture.exe",
        L"bdcam.exe", L"Action.exe", L"RadeonSoftware.exe", L"AMDRSServ.exe", L"RTSS.exe", L"MSIAfterburner.exe"
    };
    for (auto candidate : names)
        if (!_wcsicmp(candidate, name))
            return candidate;
    return nullptr;
}

struct Engines
{
    std::map<std::pair<unsigned, unsigned>, double> totals;
    std::map<unsigned, double> clients;

    void Add(unsigned physical, unsigned index, unsigned pid, double value)
    {
        totals[{ physical, index }] += value;
        if (value > 0)
            clients[pid] += value;
    }

    double Peak() const
    {
        double peak = -1;
        for (auto& entry : totals)
            peak = std::max(peak, entry.second);
        return std::min(100.0, peak);
    }
};

// Keep clients on separate physical engines. Parallel engines do not share
// a percentage denominator, so never sum them into an adapter utilisation.
struct EngineClients
{
    std::map<unsigned, double> busy;
    double Usage(unsigned pid) const
    {
        auto it = busy.find(pid);
        return it == busy.end() ? 0 : it->second;
    }
    double Others(unsigned game) const
    {
        double result = 0;
        for (auto [pid, value] : busy)
            if (pid != game)
                result += value;
        return result;
    }
};
using ClientGroups = std::map<std::pair<unsigned, unsigned>, EngineClients>;

struct Sample
{
    struct Activity
    {
        double value = 0;
        std::string type;
    };
    std::map<unsigned, Activity> busiest;
    Engines copy, encode;
    ClientGroups graphics, compute;
    void Read(LUID adapter, const wchar_t* instance, double value)
    {
        if (!instance || !std::isfinite(value) || value < 0 || (!adapter.HighPart && !adapter.LowPart))
            return;
        unsigned pid, high, low, physical, index;
        wchar_t type[40] {};
        if (swscanf_s(instance, L"pid_%u_luid_%x_%x_phys_%u_eng_%u_engtype_%39[^#]", &pid, &high, &low,
                      &physical, &index, type, static_cast<unsigned>(_countof(type))) != 6 ||
            high != static_cast<unsigned>(adapter.HighPart) || low != adapter.LowPart)
            return;
        if (value > 0 && value > busiest[pid].value)
        {
            std::string label;
            for (auto c : type)
            {
                if (!c)
                    break;
                label += c >= 32 && c < 127 ? static_cast<char>(c) : '?';
            }
            busiest[pid] = { value, label };
        }
        if (!_wcsicmp(type, L"Copy"))
            copy.Add(physical, index, pid, value);
        if (!_wcsicmp(type, L"VideoEncode"))
            encode.Add(physical, index, pid, value);
        const bool is3D = !_wcsicmp(type, L"3D");
        if (is3D || !_wcsnicmp(type, L"Compute", 7) || !_wcsicmp(type, L"CUDA"))
        {
            auto& engine = (is3D ? graphics : compute)[{ physical, index }];
            if (value > 0)
                engine.busy[pid] += value;
        }
    }
};
}
