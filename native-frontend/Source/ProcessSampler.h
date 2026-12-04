#pragma once
#include "EngineFileHost.h"
#include <condition_variable>
#include <mutex>
#include <thread>
#include <map>
#include <set>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include "WindowsGpuCounter.h"
#endif
namespace syzygy {
// Only self/descendants are opened. Private commit is summed; working sets are
// per-process only because shared pages would otherwise be counted repeatedly.
class ProcessSampler {
    std::mutex mutex;std::condition_variable wake;std::thread worker;
    bool active=false,quit=false;uint64_t generation=0,samples=0;juce::var latest;
#if JUCE_WINDOWS
    struct Process {DWORD pid=0,parent=0;juce::String name;uint64_t birth=0,cpu=0;};
    struct Old {uint64_t birth=0,cpu=0;};std::map<DWORD,Old> previous;double lastAt=0;
    static uint64_t ticks(FILETIME t){return (static_cast<uint64_t>(t.dwHighDateTime)<<32)|t.dwLowDateTime;}
    juce::var sample(WindowsGpuCounter& gpuCounter){
        std::map<DWORD,Process> all;const HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);if(snapshot==INVALID_HANDLE_VALUE)return object({{"supported",true},{"error","Cannot enumerate application processes"}});
        PROCESSENTRY32W e{};e.dwSize=sizeof(e);if(Process32FirstW(snapshot,&e))do{all.emplace(e.th32ProcessID,Process{e.th32ProcessID,e.th32ParentProcessID,juce::String(e.szExeFile)});}while(Process32NextW(snapshot,&e));CloseHandle(snapshot);
        const auto root=GetCurrentProcessId();std::set<DWORD> owned{root};bool changed=true;for(int depth=0;changed&&depth<16;++depth){changed=false;for(const auto& [id,p]:all)if(!owned.count(id)&&owned.count(p.parent)&&owned.size()<64){owned.insert(id);changed=true;}}
        const double now=juce::Time::getMillisecondCounterHiRes(),elapsed=now-lastAt;const unsigned cores=std::max(1UL,GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));juce::Array<juce::var> rows;std::map<DWORD,Old> next;uint64_t memory=0;double cpu=0;bool cpuComplete=lastAt>0,complete=true;bool truncated=false;for(const auto& [id,p]:all)if(!owned.count(id)&&owned.count(p.parent))truncated=true;complete=!truncated;int missing=0;
        for(const auto id:owned){const HANDLE h=OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ,FALSE,id);if(!h){complete=false;cpuComplete=false;++missing;continue;}FILETIME birth{},exit{},kernel{},user{};PROCESS_MEMORY_COUNTERS_EX m{};m.cb=sizeof(m);const bool times=GetProcessTimes(h,&birth,&exit,&kernel,&user)!=FALSE;const bool mem=GetProcessMemoryInfo(h,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m))!=FALSE;CloseHandle(h);
            if(!times||!mem){complete=false;cpuComplete=false;++missing;continue;}const auto born=ticks(birth),spent=ticks(kernel)+ticks(user);double usage=-1;const auto old=previous.find(id);if(old!=previous.end()&&old->second.birth==born&&spent>=old->second.cpu&&elapsed>0)usage=(spent-old->second.cpu)/10000./elapsed*100/cores;else cpuComplete=false;next[id]={born,spent};memory+=m.PrivateUsage;if(usage>=0)cpu+=usage;
            const auto found=all.find(id);rows.add(object({{"pid",static_cast<int>(id)},{"parentPid",found==all.end()?0:static_cast<int>(found->second.parent)},{"image",found==all.end()?juce::String{}:found->second.name},{"privateCommittedBytes",static_cast<juce::int64>(m.PrivateUsage)},{"workingSetBytes",static_cast<juce::int64>(m.WorkingSetSize)},{"cpuPercentHostCapacity",usage>=0?juce::var(usage):juce::var{}}}));
        }previous=std::move(next);lastAt=now;
        const auto gpu=gpuCounter.sample();
        return object({{"supported",true},{"processes",rows},{"privateCommittedBytes",static_cast<juce::int64>(memory)},{"cpuPercentHostCapacity",cpuComplete?juce::var(cpu):juce::var{}},{"logicalProcessors",static_cast<int>(cores)},{"complete",complete},{"unavailableProcesses",missing},{"processLimit",64},{"truncated",truncated},{"cpuScope","Live sampled descendants; short-lived helpers between samples may be absent"},{"workingSetScope","Per process only; shared pages are not summed"},{"gpuUtilizationPercent",gpu?juce::var(*gpu):juce::var{}},{"gpuStatus",gpu?"Windows GPU Engine counters, busiest engine of the app process":"No current Windows GPU engine sample for the app"}});
    }
#else
    juce::var sample(){return object({{"supported",false},{"privateCommittedBytes",juce::var{}},{"cpuPercentHostCapacity",juce::var{}},{"gpuUtilizationPercent",juce::var{}},{"gpuStatus","Platform counters are not implemented"}});}
#endif
    void loop(){
#if JUCE_WINDOWS
        uint64_t sampleGeneration=std::numeric_limits<uint64_t>::max();
        std::optional<WindowsGpuCounter> gpuCounter;
#endif
        std::unique_lock lock(mutex);while(!quit){wake.wait(lock,[this]{return quit||active;});if(quit)break;const auto token=generation;lock.unlock();
#if JUCE_WINDOWS
            if(sampleGeneration!=token){previous.clear();lastAt=0;sampleGeneration=token;}
            if(!gpuCounter)gpuCounter.emplace();
            auto report=sample(*gpuCounter);
#else
            auto report=sample();
#endif
            lock.lock();if(active&&token==generation){report.getDynamicObject()->setProperty("capturedMonotonicMs",juce::Time::getMillisecondCounterHiRes());latest=std::move(report);++samples;}wake.wait_for(lock,std::chrono::seconds(1),[this,token]{return quit||!active||token!=generation;});
#if JUCE_WINDOWS
            if(!active||token!=generation||quit){lock.unlock();gpuCounter.reset();lock.lock();}
#endif
        }}
public:
    ProcessSampler(){worker=std::thread([this]{loop();});}
    ~ProcessSampler(){{std::scoped_lock lock(mutex);quit=true;active=false;}wake.notify_all();if(worker.joinable())worker.join();}
    void setActive(bool on){{std::scoped_lock lock(mutex);if(active==on)return;active=on;if(on)latest=juce::var{};++generation;}wake.notify_all();}
    juce::var report(){std::scoped_lock lock(mutex);auto r=latest.isObject()?latest.clone():object({{"supported",true},{"status","Collecting first sample"}});r.getDynamicObject()->setProperty("sampling",active);r.getDynamicObject()->setProperty("samples",static_cast<juce::int64>(samples));return r;}
};
}
