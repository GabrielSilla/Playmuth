// File handle check (title 1.06): more files open than the descriptor cache
// holds, each with its own position, read again after the cache closed its
// descriptor; written, extended, truncated and mapped through the same path.
#include "../src/Teb.h"
#include "../src/win32/Win32.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/resource.h>
#include <vector>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "../src/win32/exports.inc"
#undef EXPORT
namespace azimuth::win32 {
void log(const std::string& text){std::printf("log: %s\n",text.c_str());}
void stopGuest(const std::string& reason){std::printf("STOP: %s\n",reason.c_str());std::exit(2);}
}

namespace {
int failures=0;
void check(bool ok,const std::string& what){std::printf("%s %s\n",ok?"ok  ":"FALHOU",what.c_str());if(!ok)++failures;}
std::u16string guest(int i){std::string n="T:\f"+std::to_string(i)+".bin";return std::u16string(n.begin(),n.end());}
const uint16_t* w(const std::u16string& s){return reinterpret_cast<const uint16_t*>(s.c_str());}
}

int main() {
    azimuth::ProcessBlock processBlock(0);
    azimuth::ThreadBlock thread(processBlock,nullptr,nullptr,256);
    if(thread.enter()){std::fprintf(stderr,"gs nao configurado\n");return 1;}
    // Like the console: about 256 descriptors in all.
    rlimit limit{200,200};setrlimit(RLIMIT_NOFILE,&limit);
    system("rm -rf /tmp/azimuth-files-test && mkdir -p /tmp/azimuth-files-test");
    azimuth::win32::Process process;process.mounts.push_back({u"T:","/tmp/azimuth-files-test"});azimuth::win32::configure(process);
    {
        win_CreateDirectoryW(w(u"T:\\Mount"),nullptr);
        win_CreateDirectoryW(w(u"T:\\Mount\\mediaoverride"),nullptr);
        auto page=u"T:\\Mount\\mediaoverride\\menu.xaml";
        auto temp=u"T:\\Mount\\mediaoverride\\menu.xaml.platform-tmp";
        auto publish=[&](const char* text) {
            // The platform writes through CRT streams, then uses MoveFileExW.
            auto file=std::fopen("/tmp/azimuth-files-test/Mount/mediaoverride/menu.xaml.platform-tmp","wb");
            if(!file)return false;
            bool ok=std::fputs(text,file)>=0;
            return !std::fclose(file)&&ok&&win_MoveFileExW(w(temp),w(page),9);
        };
        auto matches=[&](const char* text) {
            auto file=win_CreateFileW(w(page),0x80000000,1,nullptr,3,0,nullptr);
            char data[32]={};
            uint32_t done=0;
            bool ok=win_ReadFile(file,data,sizeof data,&done,nullptr)&&done==std::strlen(text)&&!std::memcmp(data,text,done);
            win_CloseHandle(file);
            return ok;
        };
        check(publish("old")&&matches("old")&&publish("new UI")&&matches("new UI")&&matches("new UI"),
              "menu de mod atualizado por troca de arquivo");
        check(publish("")&&matches("")&&matches(""),"leitura repetida de arquivo vazio em Mount");
        std::string content((128u<<10)+4096,'x');
        content.replace(128u<<10,4,"tail");
        auto readBack=[&]{
            auto file=win_CreateFileW(w(page),0x80000000,1,nullptr,3,0,nullptr);
            std::vector<char> buffer(content.size()+1);
            uint32_t done=0;
            bool ok=win_ReadFile(file,buffer.data(),buffer.size(),&done,nullptr)&&
                    done==content.size()&&!std::memcmp(buffer.data(),content.data(),done);
            win_CloseHandle(file);
            return ok;
        };
        check(publish(content.c_str())&&readBack()&&readBack(),"bloco completo seguido de bloco parcial e fim de arquivo");
        check(win_DeleteFileW(w(page))&&win_GetFileAttributesW(w(page))==0xffffffff,
              "menu de mod removido");
    }
    constexpr int Count=300;
    std::vector<void*> handles;
    bool created=true;
    for(int i=0;i<Count;++i) {
        auto h=win_CreateFileW(w(guest(i)),0xC0000000,1,nullptr,2,0,nullptr);
        if(h==reinterpret_cast<void*>(-1)){created=false;break;}
        uint32_t done=0;uint32_t v[4]={uint32_t(i),uint32_t(i*7),uint32_t(i*13),0xabcd};
        created&=win_WriteFile(h,v,sizeof v,&done,nullptr)&&done==sizeof v;
        handles.push_back(h);
    }
    check(created&&handles.size()==Count,std::to_string(Count)+" arquivos criados e abertos com limite de 200 descritores");
    bool positions=true;
    for(int i=0;i<Count;++i) {
        int64_t at=-1;positions&=win_SetFilePointerEx(handles[i],4,&at,0)&&at==4;
    }
    for(int i=Count-1;i>=0;--i) {
        uint32_t v=0,done=0;positions&=win_ReadFile(handles[i],&v,4,&done,nullptr)&&done==4&&v==uint32_t(i*7);
        int64_t at=-1;positions&=win_SetFilePointerEx(handles[i],0,&at,1)&&at==8;
    }
    check(positions,"cada handle mantém a própria posição depois de reaberto");
    {
        uint8_t info[52]={};int64_t creation=0,access=0,write=0,expected[3]={};
        bool ok=win_GetFileInformationByHandle(handles[0],info)&&win_GetFileTime(handles[0],&creation,&access,&write);
        std::memcpy(expected,info+4,24);
        check(ok&&creation==expected[0]&&access==expected[1]&&write==expected[2],"GetFileTime retorna datas reais mesmo depois da expulsao do descritor do cache");
        check(win_GetFileTime(handles[0],nullptr,nullptr,&write)&&write==expected[2]&&win_GetFileTime(handles[0],nullptr,nullptr,nullptr),"GetFileTime aceita saidas opcionais");
        win_SetLastError(0);
        check(!win_GetFileTime(reinterpret_cast<void*>(-1),&creation,nullptr,nullptr)&&win_GetLastError()==6,"GetFileTime recusa handle invalido");
    }
    int64_t size=0;
    check(win_SetFilePointerEx(handles[5],-4,nullptr,2)&&win_SetEndOfFile(handles[5])&&win_GetFileSizeEx(handles[5],&size)&&size==12,"SetEndOfFile na posição do handle");
    auto again=win_CreateFileW(w(guest(9)),0x80000000,3,nullptr,3,0,nullptr);
    uint32_t v[4]={},done=0;
    check(again!=reinterpret_cast<void*>(-1)&&win_ReadFile(again,v,16,&done,nullptr)&&done==16&&v[3]==0xabcd,"arquivo reaberto sem truncar (CREATE_ALWAYS não se repete)");
    auto mapping=win_CreateFileMappingW(handles[200],nullptr,2,0,0,nullptr);
    auto view=mapping?static_cast<uint32_t*>(win_MapViewOfFile(mapping,4,0,0,0)):nullptr;
    check(view&&view[0]==200&&view[2]==200*13,"mapeamento lê pelo cache");
    // Event-only asynchronous reads, including a request crossing EOF.
    {
        auto file=win_CreateFileW(w(guest(7)),0x80000000,1,nullptr,3,0x40000000,nullptr);
        auto event=win_CreateEventW(nullptr,1,0,nullptr);
        uint64_t request[4]={0,0,12,reinterpret_cast<uint64_t>(event)};
        uint32_t values[2]={},bytes=0;
        bool pending=!win_ReadFile(file,values,sizeof values,nullptr,request)&&win_GetLastError()==997;
        check(pending&&win_WaitForSingleObject(event,0)==0&&
              win_GetOverlappedResultEx(file,request,&bytes,0,0)&&bytes==4&&values[0]==0xabcd,
              "leitura assincrona parcial: evento e numero de bytes");
        win_ResetEvent(event);
        request[2]=0;
        pending=!win_ReadFile(file,values,sizeof values,nullptr,request)&&win_GetLastError()==997;
        check(pending&&win_WaitForSingleObject(event,0)==0&&
              win_GetOverlappedResultEx(file,request,&bytes,0,0)&&bytes==8&&values[1]==49,
              "leitura assincrona completa com evento");
        win_CloseHandle(event);
        win_CloseHandle(file);
    }
    // An I/O completion port (title 1.16): a read on a bound handle answers
    // ERROR_IO_PENDING and its completion arrives on the port with the key.
    {
        auto port=win_CreateIoCompletionPort(reinterpret_cast<void*>(-1),nullptr,0,0);
        auto file=win_CreateFileW(w(guest(7)),0x80000000,1,nullptr,3,0x40000000,nullptr);   // FILE_FLAG_OVERLAPPED
        bool bound=port&&win_CreateIoCompletionPort(file,port,0x77,0)==port;
        uint8_t overlapped[32]={};uint32_t offset=4;std::memcpy(overlapped+16,&offset,4);
        uint32_t value=0,done=0;
        bool pending=win_ReadFile(file,&value,4,&done,overlapped)==0&&win_GetLastError()==997;
        uint32_t bytes=0;uint64_t key=0;void* which=nullptr;
        bool packet=win_GetQueuedCompletionStatus(port,&bytes,&key,&which,1000)&&bytes==4&&key==0x77&&which==overlapped&&value==7*7;
        bool empty=!win_GetQueuedCompletionStatus(port,&bytes,&key,&which,0);
        // FILE_SKIP_COMPLETION_PORT_ON_SUCCESS: done at once, no packet.
        win_SetFileCompletionNotificationModes(file,1);
        bool skipped=win_ReadFile(file,&value,4,&done,overlapped)==1&&!win_GetQueuedCompletionStatus(port,&bytes,&key,&which,0);
        check(bound&&pending&&packet&&empty&&skipped,"porta de conclusao: leitura pendente, pacote com chave e tamanho, modo sem pacote");
        win_CloseHandle(file);win_CloseHandle(port);
    }
    for(auto h:handles)win_CloseHandle(h);
    win_CloseHandle(again);
    {
        auto path=guest(Count);
        uint32_t done=0;
        for(auto line:{"first","later"}) {
            auto file=win_CreateFileW(w(path),4,3,nullptr,4,0,nullptr);
            check(win_WriteFile(file,line,5,&done,nullptr)&&done==5,"FILE_APPEND_DATA com OPEN_ALWAYS");
            win_CloseHandle(file);
        }
        auto file=win_CreateFileW(w(path),0x80000000,3,nullptr,3,0,nullptr);
        char contents[10]={};
        check(win_ReadFile(file,contents,10,&done,nullptr)&&done==10&&!std::memcmp(contents,"firstlater",10),
              "reabrir o log preserva as mensagens anteriores");
        win_CloseHandle(file);
    }
    {
        uint16_t name[260]={},copy[260]={};
        auto id=win_GetTempFileNameW(w(u"T:\\"),w(u"test"),0,name);
        check(id&&win_GetFileAttributesW(name)!=0xffffffff,"GetTempFileNameW cria arquivo");
        check(win_lstrcpyW(copy,name)==copy&&win_lstrcmpW(copy,name)==0&&win_lstrlenW(copy)>0&&
              win_lstrcmpiW(w(u"Azimuth.exe"),w(u"azimuth.exe"))==0,"nomes UTF-16 do adaptador");
        check(win_WritePrivateProfileStringW(w(u"Mods"),w(u"Enabled"),w(u"0x10"),name)&&
              win_GetPrivateProfileIntW(w(u"Mods"),w(u"Enabled"),0,name)==16&&
              win_GetPrivateProfileIntW(w(u"Mods"),w(u"Missing"),7,name)==7,"GetPrivateProfileIntW e valor padrao");
        win_DeleteFileW(name);
    }
    std::printf("%s\n",failures?"FALHOU":"tudo certo");
    return failures?1:0;
}
