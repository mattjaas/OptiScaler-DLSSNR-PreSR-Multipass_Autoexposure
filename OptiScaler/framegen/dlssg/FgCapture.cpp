#include "pch.h"
#include "FgCapture.h"
#include "FgDiagnostics.h"
#include <tlhelp32.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <iomanip>
#include <memory>
#include <sstream>
#include <vector>

namespace FgCapture
{
namespace
{
struct Library
{
    HMODULE module;
    explicit Library(const wchar_t* name) : module(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~Library()
    {
        if (module)
            FreeLibrary(module);
    }
    template <typename T> T Get(const char* name) const
    {
        return module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
    }
};

struct Counters
{
    Library lib { L"pdh.dll" };
    auto static constexpr format = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;
    decltype(&PdhOpenQueryW) open = lib.Get<decltype(open)>("PdhOpenQueryW");
    decltype(&PdhAddEnglishCounterW) add = lib.Get<decltype(add)>("PdhAddEnglishCounterW");
    decltype(&PdhCollectQueryData) collect = lib.Get<decltype(collect)>("PdhCollectQueryData");
    decltype(&PdhGetFormattedCounterArrayW) read = lib.Get<decltype(read)>("PdhGetFormattedCounterArrayW");
    decltype(&PdhCloseQuery) close = lib.Get<decltype(close)>("PdhCloseQuery");
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> buffer;

    Counters()
    {
        if (open && add && collect && read && close && !open(nullptr, 0, &query) &&
            !add(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter))
            collect(query);
        else
            counter = nullptr;
    }
    ~Counters()
    {
        if (query)
            close(query);
    }
    Sample Measure(LUID adapter)
    {
        Sample sample;
        if (!counter || collect(query))
            return sample;
        DWORD bytes = 0, count = 0;
        if (read(counter, format, &bytes, &count, nullptr) != PDH_MORE_DATA || !bytes || bytes > 64 * 1024 * 1024)
            return sample;
        buffer.resize((bytes + sizeof(buffer[0]) - 1) / sizeof(buffer[0]));
        if (!read(counter, format, &bytes, &count, buffer.data()))
        {
            for (DWORD i = 0; i < count; ++i)
            {
                const auto& item = buffer[i];
                const auto& value = item.FmtValue;
                if (value.CStatus == PDH_CSTATUS_VALID_DATA || value.CStatus == PDH_CSTATUS_NEW_DATA)
                    sample.Read(adapter, item.szName, value.doubleValue);
            }
        }
        return sample;
    }
};

using Apps = std::map<unsigned, std::string>;
std::string Client(const Apps& apps, unsigned pid)
{
    auto it = apps.find(pid);
    return (pid == GetCurrentProcessId() ? "game" : it == apps.end() ? "PID" : it->second) +
           std::string("#") + std::to_string(pid);
}

void Describe(std::ostream& out, const Engines& engines, const Apps& apps)
{
    if (engines.totals.empty())
    {
        out << "n/a";
        return;
    }
    out << engines.Peak() << "%";
    for (auto [pid, usage] : engines.clients)
        if (pid == GetCurrentProcessId() || apps.count(pid) || usage >= 1)
            out << " " << Client(apps, pid) << "=" << usage << "%";
}

void DescribeClients(std::ostream& out, const char* type, const ClientGroups& groups, const Apps& apps)
{
    const unsigned game = GetCurrentProcessId();
    if (groups.empty())
        out << " | " << type << "=n/a";
    for (const auto& [key, engine] : groups)
    {
        out << " | " << type << "[" << key.first << "." << key.second << "] game=" << engine.Usage(game)
            << "% others=" << engine.Others(game) << "%";
        for (auto [pid, value] : engine.busy)
            if (pid != game && value >= 0.5)
                out << " " << Client(apps, pid) << "=" << value << "%";
    }
}

struct Nvidia
{
    // NVML nvmlEncoderSessionInfo_t ABI. Keep NVML optional on non-NVIDIA systems.
    struct Session
    {
        unsigned id, pid, vgpu, codec, width, height, fps, latency;
    };
    struct Rates { unsigned gpu, memory; };
    Library lib { L"nvml.dll" };
    using Lifecycle = int (*)();
    Lifecycle init = lib.Get<Lifecycle>("nvmlInit_v2");
    Lifecycle shutdown = lib.Get<Lifecycle>("nvmlShutdown");
    using Count = int (*)(unsigned*);
    using Device = int (*)(unsigned, void**);
    using Encoder = int (*)(void*, unsigned*, unsigned*);
    using Sessions = int (*)(void*, unsigned*, Session*);
    using Utilization = int (*)(void*, Rates*);
    Count count = lib.Get<Count>("nvmlDeviceGetCount_v2");
    Device device = lib.Get<Device>("nvmlDeviceGetHandleByIndex_v2");
    Encoder encoder = lib.Get<Encoder>("nvmlDeviceGetEncoderUtilization");
    Sessions sessions = lib.Get<Sessions>("nvmlDeviceGetEncoderSessions");
    Utilization utilization = lib.Get<Utilization>("nvmlDeviceGetUtilizationRates");
    bool active = init && shutdown && count && device && !init();
    ~Nvidia()
    {
        if (active)
            shutdown();
    }
    void Report(std::ostream& out, const Apps& apps)
    {
        unsigned n = 0;
        if (!active || count(&n) || !n)
        {
            out << " NVENC=n/a";
            return;
        }
        for (unsigned i = 0; i < n; ++i)
        {
            out << " NVIDIA[" << i << "]";
            void* handle = nullptr;
            if (device(i, &handle))
            {
                out << " n/a";
                continue;
            }
            Rates rates {};
            if (utilization && !utilization(handle, &rates))
                out << " NVML GPU=" << rates.gpu << "% (device)";
            unsigned busy = 0, period = 0;
            if (encoder && !encoder(handle, &busy, &period))
                out << " NVENC=" << busy << "%";
            else
                out << " NVENC=n/a";
            Session entries[64] {};
            unsigned size = _countof(entries);
            if (!sessions || sessions(handle, &size, entries) || size > _countof(entries))
            {
                out << " sessions=n/a";
                continue;
            }
            out << " sessions=" << size;
            for (unsigned j = 0; j < size; ++j)
            {
                auto& s = entries[j];
                out << " " << Client(apps, s.pid) << " " << s.width << "x" << s.height << "@" << s.fps;
            }
        }
    }
};

Apps Processes(std::ostream& out, const Sample& sample)
{
    Apps apps;
    auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        out << "n/a";
        return apps;
    }
    std::unique_ptr<void, decltype(&CloseHandle)> guard(snapshot, CloseHandle);
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot, &entry))
    {
        out << "n/a";
        return apps;
    }
    bool found = false;
    do
    {
        if (auto match = KnownProcess(entry.szExeFile))
        {
            std::string name;
            while (*match)
                name += static_cast<char>(*match++);
            out << (found ? "," : "") << name << "#" << entry.th32ProcessID;
            found = true;
            apps.emplace(entry.th32ProcessID, name);
        }
        else if (sample.busiest.count(entry.th32ProcessID))
        {
            char name[MAX_PATH * 4] {};
            if (WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, name, sizeof(name), nullptr, nullptr))
                apps.emplace(entry.th32ProcessID, name);
        }
    } while (Process32NextW(snapshot, &entry));
    if (!found)
        out << "none";
    return apps;
}

void DescribeProcesses(std::ostream& out, const Sample& sample, const Apps& apps)
{
    using Item = std::pair<unsigned, Sample::Activity>;
    std::vector<Item> ranked(sample.busiest.begin(), sample.busiest.end());
    std::sort(ranked.begin(), ranked.end(), [](const Item& a, const Item& b) {
        return a.second.value > b.second.value;
    });
    out << " | GPU processes (busiest engine)";
    unsigned shown = 0;
    for (const auto& [pid, activity] : ranked)
    {
        if (activity.value < 0.1 || shown == 10)
            break;
        out << " " << Client(apps, pid) << "/" << activity.type << "=" << activity.value << "%";
        ++shown;
    }
    if (!shown)
        out << " n/a or below 0.1%";
}

void Modules(std::ostream& out)
{
    bool found = false;
    for (auto name : { "graphics-hook64.dll", "graphics-hook32.dll", "nvspcap64.dll", "NvCamera64.dll",
                       "nvcapture64.dll", "GameOverlayRenderer64.dll", "DiscordHook64.dll", "RTSSHooks64.dll",
                       "medal-hook64.dll", "ow-graphics-hook64.dll", "EOSOVH-Win64-Shipping.dll",
                       "amdihk64.dll", "nvEncodeAPI64.dll" })
    {
        if (GetModuleHandleA(name))
        {
            out << (found ? "," : "") << name;
            found = true;
        }
    }
    if (!found)
        out << "none";
}

struct Job
{
    uint64_t session;
    LUID adapter;
    HANDLE stop;
    HMODULE module;
    bool Current() const { return session == FgDiagnostics::generation.load(); }
};

struct Monitor
{
    std::mutex mutex;
    HANDLE stop = nullptr;
    std::string text;
};

Monitor& Access()
{
    static Monitor monitor;
    return monitor;
}

void Publish(const Job& job, const std::string& line)
{
    auto& monitor = Access();
    {
        std::lock_guard lock(monitor.mutex);
        if (!job.Current())
            return;
        monitor.text = line;
    }
    LOG_INFO("[FG capture] {}", line);
}

void Run(const Job& job)
{
    if (!job.Current())
        return;
    Counters counters;
    if (!job.Current())
        return;
    Nvidia nv;
    while (job.Current() && WaitForSingleObject(job.stop, 2000) == WAIT_TIMEOUT && job.Current())
    {
        auto sample = counters.Measure(job.adapter);
        if (!job.Current())
            break;
        std::ostringstream out;
        out << std::fixed << std::setprecision(1) << "Apps=";
        auto apps = Processes(out, sample);
        out << " | Modules=";
        Modules(out);
        if (!job.Current())
            break;
        out << " | Copy=";
        Describe(out, sample.copy, apps);
        out << " | VideoEncode=";
        Describe(out, sample.encode, apps);
        out << " |";
        nv.Report(out, apps);
        DescribeProcesses(out, sample, apps);
        DescribeClients(out, "3D", sample.graphics, apps);
        DescribeClients(out, "Compute", sample.compute, apps);
        Publish(job, out.str());
    }
}

DWORD WINAPI Worker(void* arg)
{
    const Job job = *static_cast<Job*>(arg);
    delete static_cast<Job*>(arg);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    try
    {
        Run(job);
    }
    catch (...)
    {
        // Never propagate diagnostic failures to the game.
    }
    {
        auto& monitor = Access();
        std::lock_guard lock(monitor.mutex);
        if (monitor.stop == job.stop)
        {
            monitor.stop = nullptr;
            monitor.text = "Capture monitoring stopped unexpectedly.";
        }
        CloseHandle(job.stop);
    }
    FreeLibraryAndExitThread(job.module, 0);
}
}

std::string Status()
{
    auto& monitor = Access();
    std::lock_guard lock(monitor.mutex);
    return monitor.text;
}

void Switch(uint64_t session, LUID adapter)
{
    auto& monitor = Access();
    std::lock_guard lock(monitor.mutex);
    // Worker owns the event and keeps this DLL alive until cleanup. Never join on Present.
    if (monitor.stop)
    {
        SetEvent(monitor.stop);
        monitor.stop = nullptr;
    }
    monitor.text.clear();
    if (!(session & 1))
        return;

    monitor.text = "Capture monitoring unavailable.";
    auto job = std::make_unique<Job>();
    job->session = session;
    job->adapter = adapter;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Worker), &job->module))
        return;
    job->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (job->stop)
    {
        monitor.stop = job->stop;
        auto raw = job.release();
        if (auto thread = CreateThread(nullptr, 0, Worker, raw, 0, nullptr))
        {
            CloseHandle(thread);
            monitor.text = "Waiting for GPU counters and capture apps...";
            return;
        }
        job.reset(raw);
        CloseHandle(job->stop);
        monitor.stop = nullptr;
    }
    FreeLibrary(job->module);
}
}
