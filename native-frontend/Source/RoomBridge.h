#pragma once
#include "EngineFileHost.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace syzygy {
// Supervised networking helper. Neither network I/O nor pipe writes run on the
// message/audio thread. Ingress uses one coalesced message-loop notification.
class RoomBridge final : private juce::AsyncUpdater {
    static constexpr size_t maxBytes=8*1024*1024;
    std::atomic_bool active=false,stopping=false;
    std::mutex sendMutex,receiveMutex;
    std::condition_variable wake;
    std::deque<std::string> outgoing;
    std::deque<juce::var> incoming;
    size_t outgoingBytes=0,incomingBytes=0;
    std::thread writer,reader;
   #if JUCE_WINDOWS
    HANDLE process=nullptr,job=nullptr,inputWrite=nullptr,outputRead=nullptr;
    static void close(HANDLE& h){if(h){CloseHandle(h);h=nullptr;}}
   #endif
public:
    std::function<void(const juce::var&)> onMessage;
    ~RoomBridge()override{stop();}
    bool running()const{return active;}
    void start(const juce::File& node,const juce::File& script){
        stop();stopping=false;
       #if JUCE_WINDOWS
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};HANDLE inputRead=nullptr,outputWrite=nullptr;
        if(!CreatePipe(&inputRead,&inputWrite,&security,0)||!CreatePipe(&outputRead,&outputWrite,&security,0)){
            close(inputRead);close(inputWrite);close(outputRead);close(outputWrite);throw std::runtime_error("Cannot create room helper pipes");}
        SetHandleInformation(inputWrite,HANDLE_FLAG_INHERIT,0);SetHandleInformation(outputRead,HANDLE_FLAG_INHERIT,0);
        STARTUPINFOW startup{};startup.cb=sizeof(startup);startup.dwFlags=STARTF_USESTDHANDLES;startup.hStdInput=inputRead;startup.hStdOutput=outputWrite;startup.hStdError=outputWrite;
        PROCESS_INFORMATION info{};const auto command=node.getFullPathName().quoted()+" "+script.getFullPathName().quoted();auto wide=command.toWideCharPointer();std::vector<wchar_t> line(wide,wide+std::wcslen(wide)+1);
        const bool created=CreateProcessW(node.getFullPathName().toWideCharPointer(),line.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&startup,&info)!=FALSE;
        close(inputRead);close(outputWrite);
        if(!created){close(inputWrite);close(outputRead);throw std::runtime_error("Cannot launch room helper");}
        process=info.hProcess;job=CreateJobObjectW(nullptr,nullptr);JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(!job||!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits))||!AssignProcessToJobObject(job,process)){
            TerminateProcess(process,1);CloseHandle(info.hThread);close(process);close(job);close(inputWrite);close(outputRead);throw std::runtime_error("Cannot supervise room helper");}
        ResumeThread(info.hThread);CloseHandle(info.hThread);active=true;
        try{writer=std::thread([this]{writeLoop();});reader=std::thread([this]{readLoop();});}catch(...){stop();throw;}
       #else
        juce::ignoreUnused(node,script);throw std::runtime_error("Room helper process adapter currently requires Windows");
       #endif
    }
    bool send(const juce::var& message){
        const auto text=juce::JSON::toString(message,true)+"\n";const auto bytes=static_cast<size_t>(text.getNumBytesAsUTF8());
        if(!active||bytes>maxBytes)return false;
        {std::scoped_lock lock(sendMutex);if(outgoing.size()>=256||outgoingBytes+bytes>maxBytes)return false;outgoing.emplace_back(text.toRawUTF8(),bytes);outgoingBytes+=bytes;}
        wake.notify_one();return true;
    }
    void stop(){
        stopping=true;
       #if JUCE_WINDOWS
        if(active){send(object({{"t","quit"}}));if(process)WaitForSingleObject(process,300);}
        active=false;wake.notify_all();if(process&&WaitForSingleObject(process,0)==WAIT_TIMEOUT)TerminateProcess(process,1);
       #else
        active=false;wake.notify_all();
       #endif
        if(writer.joinable())writer.join();if(reader.joinable())reader.join();
       #if JUCE_WINDOWS
        close(inputWrite);close(outputRead);close(process);close(job);
       #endif
        cancelPendingUpdate();{std::scoped_lock lock(sendMutex);outgoing.clear();outgoingBytes=0;}{std::scoped_lock lock(receiveMutex);incoming.clear();incomingBytes=0;}
    }
private:
    void failure(const juce::String& message){if(stopping)return;active=false;wake.notify_all();{
            std::scoped_lock lock(receiveMutex);incoming.clear();incoming.push_back(object({{"t","error"},{"message",message}}));incomingBytes=message.getNumBytesAsUTF8()+64;}
       #if JUCE_WINDOWS
        if(process)TerminateProcess(process,1);
       #endif
        triggerAsyncUpdate();
    }
    bool receive(const juce::var& message,size_t bytes){
        {std::scoped_lock lock(receiveMutex);if(incoming.size()>=256||incomingBytes+bytes>maxBytes)return false;incoming.push_back(message);incomingBytes+=bytes;}
        triggerAsyncUpdate();return true;
    }
    void handleAsyncUpdate()override{
        std::deque<juce::var> messages;{std::scoped_lock lock(receiveMutex);messages.swap(incoming);incomingBytes=0;}
        for(const auto& message:messages)if(onMessage)onMessage(message);
    }
    void writeLoop(){
       #if JUCE_WINDOWS
        while(active){std::string packet;{
            std::unique_lock lock(sendMutex);wake.wait(lock,[this]{return !active||!outgoing.empty();});if(!active)break;packet=std::move(outgoing.front());outgoing.pop_front();}
            const char* bytes=packet.data();size_t left=packet.size();while(left&&active){DWORD count=0;if(!WriteFile(inputWrite,bytes,static_cast<DWORD>(std::min<size_t>(left,65536)),&count,nullptr)||!count){failure("Room helper input closed");return;}left-=count;bytes+=count;}
            {std::scoped_lock lock(sendMutex);outgoingBytes-=packet.size();}
        }
       #endif
    }
    void readLoop(){
       #if JUCE_WINDOWS
        std::string pending;char block[32768];
        while(active){DWORD count=0;if(!ReadFile(outputRead,block,sizeof(block),&count,nullptr)||!count){failure("Room helper stopped");return;}pending.append(block,count);
            if(pending.size()>maxBytes){failure("Room helper response exceeds limit");return;}size_t at;
            while((at=pending.find('\n'))!=std::string::npos){juce::var message;const auto parsed=juce::JSON::parse(juce::String::fromUTF8(pending.data(),static_cast<int>(at)),message);
                if(parsed.failed()||!message.isObject()){failure("Invalid room helper response");return;}
                if(!receive(message,at+1)){failure("Room receive queue is full");return;}pending.erase(0,at+1);
            }
        }
       #endif
    }
};
}
