#pragma once
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace syzygy {
class WindowsGpuCounter {
    PDH_HQUERY query=nullptr;
    PDH_HCOUNTER counter=nullptr;
    const std::wstring processPrefix=L"pid_"+std::to_wstring(GetCurrentProcessId())+L"_";
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> storage;
public:
    WindowsGpuCounter() {
        if (PdhOpenQueryW(nullptr,0,&query)!=ERROR_SUCCESS) return;
        if (PdhAddEnglishCounterW(query,L"\\GPU Engine(*)\\Utilization Percentage",0,&counter)!=ERROR_SUCCESS)
            counter=nullptr;
    }
    WindowsGpuCounter(const WindowsGpuCounter&)=delete;
    WindowsGpuCounter& operator=(const WindowsGpuCounter&)=delete;
    ~WindowsGpuCounter() {
        if (query) PdhCloseQuery(query);
    }

    std::optional<double> sample() {
        if (!counter || PdhCollectQueryData(query)!=ERROR_SUCCESS) return {};
        DWORD bytes=0,count=0;
        constexpr DWORD limit=4*1024*1024;
        if (PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&count,nullptr)!=PDH_MORE_DATA
            || bytes==0 || bytes>limit) return {};
        storage.resize((bytes+sizeof(storage.front())-1)/sizeof(storage.front()));
        if (PdhGetFormattedCounterArrayW(counter,PDH_FMT_DOUBLE,&bytes,&count,storage.data())!=ERROR_SUCCESS
            || count>storage.size()) return {};
        std::optional<double> busiest;
        for (DWORD i=0;i<count;++i) {
            const auto& entry=storage[i];
            const auto status=entry.FmtValue.CStatus;
            const double value=entry.FmtValue.doubleValue;
            if (!entry.szName || !std::wstring_view(entry.szName).starts_with(processPrefix)
                || (status!=PDH_CSTATUS_VALID_DATA && status!=PDH_CSTATUS_NEW_DATA)
                || !std::isfinite(value) || value<0 || value>100) continue;
            if (!busiest || value>*busiest) busiest=value;
        }
        return busiest;
    }
};
}
