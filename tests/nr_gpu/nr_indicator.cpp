#include "pch.h"
#include <dlssnr/DlssNr_Indicator.h>
#include <thread>

static bool hide = false;
bool NrIndicator::HideRequested() { return hide; }

static DWORD Read(const wchar_t* name = L"ShowDlssIndicator", DWORD type = REG_DWORD, DWORD bytes = 4,
                  LSTATUS status = ERROR_SUCCESS)
{
    DWORD data = 1024;
    NrIndicator::Filter(status, name, &type, reinterpret_cast<LPBYTE>(&data), &bytes);
    return data;
}

int main()
{
    using namespace NrIndicator;
    const auto read = [] { return Read(); };
    if (Call<Owner::Model>(read) != 1024 || Call<Owner::PrivateSr>(read) != 1024 || observed.load())
        return 1;
    hide = true;
    if (Read() != 1024 || Call<Owner::Model>(read) != 0 || Read() != 1024)
        return 2;
    DWORD game = 0;
    {
        Scope outer(Owner::Model);
        std::thread worker([&] { game = Read(); });
        worker.join();
        if (game != 1024 || Call<Owner::PrivateSr>(read) != 0 || active != Owner::Model ||
            Read(L"ShowDlssWeights") != 1024 || Read(nullptr) != 1024 ||
            Read(L"ShowDlssIndicator", REG_BINARY) != 1024 || Read(L"ShowDlssIndicator", REG_DWORD, 2) != 1024 ||
            Read(L"ShowDlssIndicator", REG_DWORD, 4, ERROR_MORE_DATA) != 1024)
            return 3;
        DWORD bytes = 4;
        Filter(ERROR_SUCCESS, L"ShowDlssIndicator", nullptr, nullptr, &bytes);
        if (bytes != 4)
            return 4;
    }
    if (Read() != 1024 || observed.load() != 3)
        return 5;
    hide = false;
    if (Call<Owner::PrivateSr>(read) != 1024)
        return 6;
    std::cout << "PASS: NR indicator isolation, nested calls, concurrent game reads, toggles, type and size guards\n";
}
