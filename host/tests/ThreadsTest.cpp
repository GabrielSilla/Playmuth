#include "../src/Teb.h"
#include "../src/GuestThreads.h"
#include "../src/win32/Win32.h"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <atomic>
#include <vector>
#include <unistd.h>
#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "../src/win32/exports.inc"
#undef EXPORT
namespace azimuth::win32 {
void log(const std::string& text){std::printf("%s\n",text.c_str());}
void stopGuest(const std::string&){std::exit(2);}
}
#define CHECK(x) do {if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
static __attribute__((ms_abi)) void countWork(void*,void* context,void*) {
    ++*static_cast<std::atomic<unsigned>*>(context);
}
int main(){
    alarm(40);
    azimuth::ProcessBlock process(0);
    azimuth::ThreadBlock thread(process,nullptr,nullptr,256);
    CHECK(!thread.enter());
    auto automatic=win_CreateEventW(nullptr,0,1,nullptr);
    CHECK(win_WaitForSingleObject(automatic,0)==0);
    CHECK(win_WaitForSingleObjectEx(automatic,0,0)==258);
    auto manual=win_CreateEventW(nullptr,1,1,nullptr);
    CHECK(win_WaitForSingleObject(manual,0)==0);
    CHECK(win_WaitForSingleObject(manual,0)==0);
    CHECK(win_WaitForSingleObject(nullptr,0)==0xffffffff);
    std::thread signal([&]{std::this_thread::sleep_for(std::chrono::milliseconds(10));win_SetEvent(automatic);});
    auto result=win_WaitForSingleObject(automatic,1000);
    signal.join();CHECK(result==0);
    CHECK(win_WaitForSingleObject(automatic,0)==258);
    // Exercise both sides of the registration/wake race, including buckets
    // with no sleeper. Finite deadline exposes a lost notification.
    for(unsigned i=0;i<200;++i){
        uint64_t value=0,expected=0;
        std::thread writer([&]{
            if(i%2)std::this_thread::sleep_for(std::chrono::milliseconds(1));
            __atomic_store_n(&value,1,__ATOMIC_SEQ_CST);
            if(i%2)win_WakeByAddressSingle(&value);else win_WakeByAddressAll(&value);
        });
        auto ready=win_WaitOnAddress(&value,&expected,8,1000);
        writer.join();CHECK(ready);
    }
    // Repeated event handoff covers registration before/after signaling.
    auto reply=win_CreateEventW(nullptr,0,0,nullptr);std::atomic<bool> failed{false};
    std::thread partner([&]{for(unsigned i=0;i<2000;++i){if(win_WaitForSingleObject(automatic,2000)!=0){failed=true;return;}if(!win_SetEvent(reply)){failed=true;return;}}});
    for(unsigned i=0;i<2000;++i){CHECK(win_SetEvent(automatic));CHECK(win_WaitForSingleObject(reply,2000)==0);}
    partner.join();CHECK(!failed);CHECK(win_CloseHandle(reply));
    // wait-all must not consume an auto event until every object is ready.
    auto second=win_CreateEventW(nullptr,0,0,nullptr);void* pair[]={automatic,second};
    CHECK(win_SetEvent(automatic));CHECK(win_WaitForMultipleObjects(2,pair,1,0)==258);
    CHECK(win_SetEvent(second));CHECK(win_WaitForMultipleObjects(2,pair,1,1000)==0);
    CHECK(win_WaitForSingleObject(automatic,0)==258&&win_WaitForSingleObject(second,0)==258);
    CHECK(win_CloseHandle(second));
    // A sleeping wait for any of several objects (several lock stripes) wakes on each one.
    void* many[8];for(auto& h:many)h=win_CreateEventW(nullptr,0,0,nullptr);
    for(unsigned k=0;k<8;++k) {
        std::thread setter([&]{std::this_thread::sleep_for(std::chrono::milliseconds(5));win_SetEvent(many[k]);});
        CHECK(win_WaitForMultipleObjects(8,many,0,2000)==k);setter.join();
    }
    std::thread both([&]{std::this_thread::sleep_for(std::chrono::milliseconds(5));win_SetEvent(many[1]);std::this_thread::sleep_for(std::chrono::milliseconds(5));win_SetEvent(many[6]);});
    void* far[]={many[1],many[6]};CHECK(win_WaitForMultipleObjects(2,far,1,2000)==0);both.join();
    for(auto h:many)CHECK(win_CloseHandle(h));
    // A contended critical section: every increment counted, no waiter left asleep.
    {
        alignas(16) uint8_t section[40];win_InitializeCriticalSection(section);
        uint64_t total=0;std::vector<std::thread> workers;
        for(int n=0;n<6;++n) {
            workers.emplace_back([&,n]{
                azimuth::ThreadBlock worker(process,nullptr,nullptr,uint32_t(3000+n));(void)worker.enter();
                for(int i=0;i<20000;++i){win_EnterCriticalSection(section);++total;if(i%64==0)std::this_thread::yield();win_LeaveCriticalSection(section);}
            });
        }
        for(auto& w:workers)w.join();
        CHECK(total==6*20000);
    }
    // WakeConditionVariable wakes one sleeper, WakeAllConditionVariable the rest; a timeout reports 0.
    {
        uint64_t srw=0,variable=0;std::atomic<unsigned> woken{0},asleep{0};std::vector<std::thread> sleepers;
        for(int n=0;n<3;++n) {
            sleepers.emplace_back([&]{
                win_AcquireSRWLockExclusive(&srw);++asleep;
                if(win_SleepConditionVariableSRW(&variable,&srw,5000,0))++woken;
                win_ReleaseSRWLockExclusive(&srw);
            });
        }
        while(asleep<3)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        win_AcquireSRWLockExclusive(&srw);win_ReleaseSRWLockExclusive(&srw);   // the last one is asleep
        win_WakeConditionVariable(&variable);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));CHECK(woken==1);
        win_WakeAllConditionVariable(&variable);
        for(auto& t:sleepers)t.join();
        CHECK(woken==3);
        win_AcquireSRWLockExclusive(&srw);CHECK(!win_SleepConditionVariableSRW(&variable,&srw,10,0));win_ReleaseSRWLockExclusive(&srw);
    }
    auto semaphore=win_CreateSemaphoreA(nullptr,0,1000,nullptr);CHECK(semaphore);
    std::atomic<unsigned> ready{0},taken{0};std::vector<std::thread> consumers;
    for(unsigned n=0;n<8;++n)consumers.emplace_back([&]{++ready;for(unsigned i=0;i<125;++i){if(win_WaitForSingleObject(semaphore,2000)!=0){failed=true;return;}++taken;}});
    while(ready!=8)std::this_thread::yield();
    int32_t oldCount=-1;CHECK(win_ReleaseSemaphore(semaphore,1000,&oldCount)&&oldCount==0);
    for(auto& consumer:consumers)consumer.join();
    CHECK(!failed&&taken==1000&&win_WaitForSingleObject(semaphore,0)==258);
    CHECK(!win_ReleaseSemaphore(semaphore,1001,nullptr));CHECK(win_CloseHandle(semaphore));
    // Releasing one recursion level must not make a mutex available.
    auto mutex=win_CreateMutexW(nullptr,1,nullptr);CHECK(mutex);
    CHECK(win_WaitForSingleObject(mutex,0)==0);
    auto acquired=win_CreateEventW(nullptr,0,0,nullptr);
    std::thread owner([&]{
        azimuth::ThreadBlock other(process,nullptr,nullptr,2001);
        if(other.enter()||win_WaitForSingleObject(mutex,2000)!=0){failed=true;return;}
        if(!win_SetEvent(acquired)||!win_ReleaseMutex(mutex))failed=true;
    });
    CHECK(win_WaitForSingleObject(acquired,20)==258);CHECK(win_ReleaseMutex(mutex));
    CHECK(win_WaitForSingleObject(acquired,20)==258);CHECK(win_ReleaseMutex(mutex));
    CHECK(win_WaitForSingleObject(acquired,2000)==0);owner.join();CHECK(!failed);
    CHECK(win_CloseHandle(acquired)&&win_CloseHandle(mutex));
    auto host=azimuth::win32::hostEvent();CHECK(host);
    azimuth::win32::setHostEvent(host,true);CHECK(win_WaitForSingleObject(host,0)==0);
    azimuth::win32::setHostEvent(host,false);CHECK(win_WaitForSingleObject(host,0)==258);CHECK(win_CloseHandle(host));
    auto timer=win_CreateWaitableTimerExW(nullptr,nullptr,1,0);CHECK(timer);int64_t due=-20000;
    CHECK(win_SetWaitableTimer(timer,&due,0,nullptr,nullptr,0));CHECK(win_WaitForSingleObject(timer,1000)==0);CHECK(win_CloseHandle(timer));
    auto port=win_CreateIoCompletionPort(reinterpret_cast<void*>(~uintptr_t(0)),nullptr,0,0);CHECK(port);
    CHECK(win_PostQueuedCompletionStatus(port,42,123,reinterpret_cast<void*>(456)));
    uint32_t bytes=0;uint64_t key=0;void* overlapped=nullptr;
    CHECK(win_GetQueuedCompletionStatus(port,&bytes,&key,&overlapped,1000));CHECK(bytes==42&&key==123&&overlapped==reinterpret_cast<void*>(456));CHECK(win_CloseHandle(port));
    CHECK(win_CloseHandle(automatic));CHECK(win_CloseHandle(manual));
    azimuth::setupGuest({nullptr,&process,{}});
    std::atomic<unsigned> completed{0};
    // Short-lived render batches must reuse the workers across handles.
    for(unsigned batch=0;batch<1000;++batch){
        auto work=win_CreateThreadpoolWork(reinterpret_cast<void*>(countWork),&completed,nullptr);
        CHECK(work);
        for(unsigned i=0;i<16;++i)win_SubmitThreadpoolWork(work);
        win_WaitForThreadpoolWorkCallbacks(work,0);
        CHECK(completed==16*(batch+1));
        win_CloseThreadpoolWork(work);
    }
    CHECK(azimuth::liveGuestThreads()<=8);
    azimuth::runAsGuest(256,true,1<<20,[]()->uint32_t{
        azimuth::stopRun({});
    });
    CHECK(azimuth::waitForGuestThreads(2000));
    std::puts("OK: events, 2000 handoffs, wait-all, sleeping wait-any/all across stripes, condition wake-one/all, contended section, 1000 semaphore permits, recursive mutex, timer, completion port and 200 address races");
}
