#pragma once
#include "EngineFileHost.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <thread>
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #ifdef min
  #undef min
 #endif
 #ifdef max
  #undef max
 #endif
#else
 #include <fcntl.h>
#endif

namespace syzygy {
// Optional loopback-only programme feed. One IPC producer and one network
// consumer; neither the audio renderer nor the producer waits for a receiver.
class ProgrammeOutput {
    static constexpr int capacity=65536;
    juce::AbstractFifo fifo{capacity};
    juce::AudioBuffer<float> samples;
    juce::WaitableEvent wake;
    std::thread network;
    std::unique_ptr<juce::StreamingSocket> listener;
    std::atomic<bool> enabled{false},accepting{false};
    std::atomic<unsigned> producers{0};
    std::atomic<uint64_t> epoch{0};
    std::atomic<juce::int64> accepted{0},sent{0},discarded{0},connections{0};
    std::atomic<int> fault{0};
    juce::String link,path;
    int port=0,rate=0;

    static bool nonblocking(juce::StreamingSocket& socket){
       #if JUCE_WINDOWS
        u_long value=1;return ioctlsocket(static_cast<SOCKET>(socket.getRawSocketHandle()),FIONBIO,&value)==0;
       #else
        const int fd=socket.getRawSocketHandle(),flags=fcntl(fd,F_GETFL,0);
        return flags>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0;
       #endif
    }
    static bool wouldBlock(){
       #if JUCE_WINDOWS
        return WSAGetLastError()==WSAEWOULDBLOCK;
       #else
        return errno==EAGAIN||errno==EWOULDBLOCK;
       #endif
    }
    bool sendAll(juce::StreamingSocket& socket,const void* data,size_t size){
        const auto* bytes=static_cast<const char*>(data);size_t offset=0;
        const auto until=juce::Time::getMillisecondCounterHiRes()+500;
        while(enabled&&offset<size&&juce::Time::getMillisecondCounterHiRes()<until){
            const int ready=socket.waitUntilReady(false,10);if(ready<0)return false;if(!ready)continue;
            const int n=socket.write(bytes+offset,static_cast<int>(std::min<size_t>(size-offset,16384)));
            if(n<0){
               #if JUCE_WINDOWS
                if(WSAGetLastError()==WSAEWOULDBLOCK)continue;
               #else
                if(errno==EAGAIN||errno==EWOULDBLOCK)continue;
               #endif
                return false;
            }if(n==0)return false;offset+=static_cast<size_t>(n);
        }return offset==size;
    }
    std::array<unsigned char,44> wavHeader()const{
        std::array<unsigned char,44> h{};
        const auto word=[&](size_t at,uint32_t n,int count){for(int i=0;i<count;++i)h[at+static_cast<size_t>(i)]=static_cast<unsigned char>(n>>(i*8));};
        std::memcpy(h.data(),"RIFF",4);word(4,0xffffffff,4);std::memcpy(h.data()+8,"WAVEfmt ",8);
        word(16,16,4);word(20,3,2);word(22,2,2);word(24,static_cast<uint32_t>(rate),4);
        word(28,static_cast<uint32_t>(rate)*8,4);word(32,8,2);word(34,32,2);
        std::memcpy(h.data()+36,"data",4);word(40,0xffffffff,4);return h;
    }
    bool request(juce::StreamingSocket& socket,bool busy=false){
        juce::String text;const auto until=juce::Time::getMillisecondCounterHiRes()+(busy?20:1000);
        while(enabled&&text.length()<4096&&juce::Time::getMillisecondCounterHiRes()<until){
            const int ready=socket.waitUntilReady(true,10);if(ready<0)return false;if(!ready)continue;
            char bytes[512];const int n=socket.read(bytes,512,false);if(n<=0)return false;
            text+=juce::String::fromUTF8(bytes,n);if(text.contains("\r\n\r\n"))break;
        }
        const auto first=text.upToFirstOccurrenceOf("\r\n",false,false);
        const auto lower=text.toLowerCase();
        const bool valid=text.contains("\r\n\r\n")&&(first=="GET "+path+" HTTP/1.1"||first=="GET "+path+" HTTP/1.0")
            &&lower.contains("\r\nhost: 127.0.0.1:"+juce::String(port)+"\r\n");
        const juce::String response=busy?"HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n":valid?"HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\nCache-Control: no-store\r\nAccept-Ranges: none\r\nConnection: close\r\n\r\n"
            :"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        if(!sendAll(socket,response.toRawUTF8(),response.getNumBytesAsUTF8())||!valid||busy)return false;
        const auto h=wavHeader();return sendAll(socket,h.data(),h.size());
    }
    void closeAdmission(){accepting=false;++epoch;while(producers.load()!=0)std::this_thread::yield();}
    void run(){
        static_assert(std::endian::native==std::endian::little);
        std::array<float,4096> interleaved{};
        while(enabled){
            if(listener->waitUntilReady(true,10)<=0)continue;
            std::unique_ptr<juce::StreamingSocket> client(listener->waitForNextConnection());
            if(!client||!nonblocking(*client)||!request(*client))continue;
            closeAdmission();discarded+=fifo.getNumReady();fifo.reset();fault=0;++connections;accepting=true;
            while(enabled&&accepting){
                const int peerReady=client->waitUntilReady(true,0);
                if(peerReady!=0){char ignored;const int n=peerReady<0?0:client->read(&ignored,1,false);
                    if(n>=0||!wouldBlock()){int expected=0;fault.compare_exchange_strong(expected,4);break;}}

                if(listener->waitUntilReady(true,0)>0){
                    std::unique_ptr<juce::StreamingSocket> extra(listener->waitForNextConnection());
                    if(extra&&nonblocking(*extra))request(*extra,true);
                }
                int a=0,n=0,b=0,m=0;fifo.prepareToRead(2048,a,n,b,m);
                if(!n&&!m){wake.wait(10);continue;}
                int target=0;for(const auto [offset,count]:std::array<std::pair<int,int>,2>{{{a,n},{b,m}}})
                    for(int i=0;i<count;++i){interleaved[static_cast<size_t>(target++)]=samples.getSample(0,offset+i);interleaved[static_cast<size_t>(target++)]=samples.getSample(1,offset+i);}
                if(!sendAll(*client,interleaved.data(),static_cast<size_t>(n+m)*8)){
                    if(enabled){int expected=0;fault.compare_exchange_strong(expected,4);}break;
                }
                fifo.finishedRead(n+m);sent+=n+m;
            }
            closeAdmission();discarded+=fifo.getNumReady();fifo.reset();
        }
        closeAdmission();
    }
public:
    ~ProgrammeOutput(){stop();}
    bool running()const{return enabled.load();}
    bool consuming()const{return accepting.load();}
    juce::String url()const{return link;}
    juce::var report()const{
        const int code=fault.load();const char* why=code==1?"Invalid programme samples":code==2?"Streaming receiver too slow":code==3?"Programme source interrupted":code==4?"Receiver disconnected":"";
        return object({{"enabled",running()},{"connected",consuming()},{"status",code>0&&code<4?"FAIL":"PASS"},{"error",why},
            {"url",link},{"port",port},{"rate",rate},{"channels",2},{"capacityFrames",capacity},{"acceptedFrames",accepted.load()},
            {"sentFrames",sent.load()},{"discardedFrames",discarded.load()},{"connections",connections.load()},{"loopbackOnly",true}});
    }
    void start(double sampleRate){
        stop();if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>384000||std::floor(sampleRate)!=sampleRate)throw std::runtime_error("Invalid programme output rate");
        rate=static_cast<int>(sampleRate);listener=std::make_unique<juce::StreamingSocket>();
        if(!listener->createListener(0,"127.0.0.1")||!nonblocking(*listener))throw std::runtime_error("Cannot open local programme output");
        port=listener->getBoundPort();path="/"+juce::Uuid().toString()+"/programme.wav";link="http://127.0.0.1:"+juce::String(port)+path;
        samples.setSize(2,capacity);fifo.reset();accepted=sent=discarded=connections=0;fault=0;++epoch;enabled=true;
        try{network=std::thread([this]{run();});}catch(...){stop();throw;}
    }
    void push(const float* left,const float* right,int count,bool signalConsumer=true){
        if(count<=0)return;const auto generation=epoch.load();if(!accepting)return;++producers;
        struct Release{std::atomic<unsigned>& value;~Release(){--value;}} release{producers};
        if(!accepting||generation!=epoch.load())return;
        if(count>=capacity||fifo.getFreeSpace()<count){discarded+=count;fault=2;accepting=false;if(signalConsumer)wake.signal();return;}
        for(int i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){discarded+=count;fault=1;accepting=false;if(signalConsumer)wake.signal();return;}
        int a=0,n=0,b=0,m=0;fifo.prepareToWrite(count,a,n,b,m);
        for(int channel=0;channel<2;++channel){const auto* source=channel?right:left;
            if(n)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,a),source,n);
            if(m)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,b),source+n,m);}
        fifo.finishedWrite(n+m);accepted+=count;if(signalConsumer)wake.signal();
    }
    void sourceFailed(){if(enabled){fault=3;enabled=false;accepting=false;wake.signal();}}
    void stop(){enabled=false;accepting=false;++epoch;wake.signal();if(network.joinable())network.join();
        while(producers.load()!=0)std::this_thread::yield();listener.reset();discarded+=fifo.getNumReady();fifo.reset();samples.setSize(0,0);}
};
}
