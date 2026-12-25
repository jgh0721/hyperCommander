#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <Shellapi.h>
#include "commonLibs/document/documentHostProtocol.hpp"
#include <memory>
#include <string>
#include <thread>
#include <vector>
using namespace hc::document;
namespace
{
    bool Transfer(HANDLE Pipe,void* Data,DWORD Size,bool Write)
    {
        DWORD Offset=0;
        while(Offset<Size)
        {
            DWORD Count=0;
            if(!(Write?WriteFile(Pipe,static_cast<char*>(Data)+Offset,Size-Offset,&Count,nullptr)
                :ReadFile(Pipe,static_cast<char*>(Data)+Offset,Size-Offset,&Count,nullptr)) || !Count) return false;
            Offset+=Count;
        }
        return true;
    }
    // Control files sit in the runtime root beside this exe; the owner starts it in another working directory.
    std::wstring Beside(const wchar_t* Name)
    {
        wchar_t Program[32768]{}; const auto Length=GetModuleFileNameW(nullptr,Program,32768);
        std::wstring Path(Program,Length); return Path.substr(0,Path.find_last_of(L"\\/")+1)+Name;
    }
    // The document commands of HyperEditorWeb without a browser: enough of the protocol to open, close
    // and recycle documents. Requests are compact Qt JSON; every one is written to observed.txt.
    class DocumentFixture final
    {
    public:
        DocumentFixture(std::string Mode,HWND Parent,std::wstring Engine):mode_(std::move(Mode))
        {
            HANDLE Created=CreateEventW(nullptr,TRUE,FALSE,nullptr);
            std::thread([this,Parent,Created] {
                window_=CreateWindowExW(WS_EX_NOPARENTNOTIFY,L"STATIC",L"",WS_CHILD,0,0,10,10,Parent,nullptr,GetModuleHandleW(nullptr),nullptr);
                SetEvent(Created); MSG Message{};
                while(GetMessageW(&Message,nullptr,0,0)>0) DispatchMessageW(&Message);
            }).detach();
            WaitForSingleObject(Created,INFINITE); CloseHandle(Created);
            note("start "+std::string(Engine.begin(),Engine.end()));
        }
        HWND Window() const { return window_; }
        std::string Handle(const std::string& Request)
        {
            const auto Type=text(Request,"type");
            note(Type+(Type=="DocumentRecycle"?" "+text(Request,"engine"):""));
            const auto Result=[&](const std::string& Fields) { return "{\"version\":1,"+Fields+"}"; };
            const auto Input=[&](const char* Name) { return Result("\"type\":\""+std::string(Name)+"\",\"identity\":"+object(Request,"identity")+",\"received\":"+std::to_string(received_)); };
            const auto Status=[&](const char* State,const char* Error) { return Result("\"type\":\"DocumentStatus\",\"identity\":"+object(Request,"identity")+",\"state\":\""+State+"\",\"error\":\""+Error+"\""); };
            if(Type=="RuntimeStatus") return Result("\"type\":\"RuntimeStatus\",\"transportReady\":true,\"packageApproved\":true,\"packageError\":\"\",\"documentStarted\":"
                +std::string(started_?"true":"false")+",\"documentCommands\":true,\"inputTransfer\":true");
            if(Type=="InputBegin") { received_=0; return Input("InputAccepted"); }
            if(Type=="InputChunk") {
                const auto Data=text(Request,"data"); received_+=Data.size()/4*3-(Data.ends_with("==")?2:Data.ends_with("=")?1:0);
                return Input("InputChunkAccepted");
            }
            if(Type=="InputCommit") return Input("InputVerified");
            if(Type=="DocumentStart") { started_=true; return Status("loading",""); }
            if(Type=="DocumentStatus") return mode_=="document-fail"?Status("failed","rhwp-native-load"):mode_=="document-hang"?Status("loading",""):Status("ready","");
            if(Type=="DocumentRecycle") {
                if(mode_=="document-no-recycle") return Result("\"error\":\"rhwp-recycle-state\"");
                if(mode_=="document-dies-idle") std::thread([] { Sleep(300); ExitProcess(9); }).detach();
                started_=false; return Result("\"type\":\"DocumentRecycled\"");
            }
            return Result("\"printIdle\":true,\"printRetired\":true");
        }
    private:
        static std::string text(const std::string& Json,const std::string& Name)
        {
            const auto Key="\""+Name+"\":\""; const auto At=Json.find(Key); if(At==std::string::npos) return {};
            return Json.substr(At+Key.size(),Json.find('"',At+Key.size())-At-Key.size());
        }
        static std::string object(const std::string& Json,const std::string& Name)
        {
            const auto Key="\""+Name+"\":"; const auto At=Json.find(Key); if(At==std::string::npos) return "{}";
            return Json.substr(At+Key.size(),Json.find('}',At)-At-Key.size()+1);
        }
        static void note(const std::string& Text)
        {
            const auto Line=std::to_string(GetCurrentProcessId())+" "+Text+"\n"; DWORD Written=0;
            const auto File=CreateFileW(Beside(L"observed.txt").c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,0,nullptr);
            if(File!=INVALID_HANDLE_VALUE) { WriteFile(File,Line.data(),DWORD(Line.size()),&Written,nullptr); CloseHandle(File); }
        }
        std::string mode_;
        HWND window_=nullptr;
        size_t received_=0;
        bool started_=false;
    };
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int)
{
    int Count=0; auto Args=CommandLineToArgvW(GetCommandLineW(),&Count);
    std::wstring PipeName,Nonce,Engine; DWORD Owner=0; HWND Parent=nullptr; bool Child=false, Proxy=false;
    for(int I=1;I<Count;++I)
    {
        const std::wstring Arg=Args[I];
        if(Arg==L"--child") Child=true;
        if(Arg==L"--proxy") Proxy=true;
        if(I+1<Count && Arg==L"--pipe") PipeName=Args[++I];
        else if(I+1<Count && Arg==L"--connection") Nonce=Args[++I];
        else if(I+1<Count && Arg==L"--parent-process") Owner=std::stoul(Args[++I]);
        else if(I+1<Count && Arg==L"--parent") Parent=reinterpret_cast<HWND>(std::stoull(Args[++I]));
        else if(I+1<Count && Arg==L"--engine") Engine=Args[++I];
    }
    LocalFree(Args);
    if(Child) { Sleep(60000); return 0; }
    char Mode[64]{}; HANDLE File=CreateFileW(Beside(L"mode.txt").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    DWORD Read=0; if(File!=INVALID_HANDLE_VALUE) { ReadFile(File,Mode,63,&Read,nullptr); CloseHandle(File); }
    const std::string ModeText(Mode);
    if(ModeText=="proxy-peer" && !Proxy)
    {
        auto Command=std::wstring(GetCommandLineW())+L" --proxy";
        STARTUPINFOW Startup{}; Startup.cb=sizeof(Startup); PROCESS_INFORMATION Process{};
        if(!CreateProcessW(nullptr,Command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&Startup,&Process)) return 6;
        CloseHandle(Process.hThread); CloseHandle(Process.hProcess); Sleep(60000); return 0;
    }
    if(ModeText=="hang-ready-tree")
    {
        wchar_t Program[32768]{}; GetModuleFileNameW(nullptr,Program,32768);
        auto Command=L"\"" + std::wstring(Program) + L"\" --child";
        STARTUPINFOW Startup{}; Startup.cb=sizeof(Startup); PROCESS_INFORMATION Process{};
        if(!CreateProcessW(Program,Command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&Startup,&Process)) return 7;
        const auto Pids=std::to_string(GetCurrentProcessId())+" "+std::to_string(Process.dwProcessId);
        const auto Marker=CreateFileW(Beside(L"tree.txt").c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,0,nullptr);
        DWORD Written=0;
        if(Marker!=INVALID_HANDLE_VALUE) { WriteFile(Marker,Pids.data(),DWORD(Pids.size()),&Written,nullptr); CloseHandle(Marker); }
        CloseHandle(Process.hThread); CloseHandle(Process.hProcess); Sleep(60000); return 0;
    }
    if(ModeText=="hang-ready") { Sleep(60000); return 0; }
    if(Nonce.size()!=32 || PipeName.empty()) return 2;
    HANDLE Pipe=CreateFileW(PipeName.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
    if(Pipe==INVALID_HANDLE_VALUE) return 3;
    ULONG Server=0; if(!GetNamedPipeServerProcessId(Pipe,&Server) || Server!=Owner) return 4;
    HostFrame Ready; Ready.type_=0;
    for(int I=0;I<16;++I) Ready.connection_[I]=static_cast<unsigned char>(std::stoul(Nonce.substr(I*2,2),nullptr,16));
    if(ModeText=="wrong-nonce") Ready.connection_[0]^=1;
    std::unique_ptr<DocumentFixture> Documents;
    if(ModeText.starts_with("document")) {
        Documents=std::make_unique<DocumentFixture>(ModeText,Parent,Engine);
        Ready.window_=reinterpret_cast<std::uintptr_t>(Documents->Window());
    }
    if(!Transfer(Pipe,&Ready,sizeof(Ready),true)) return 5;
    for(;;)
    {
        HostFrame Frame; if(!Transfer(Pipe,&Frame,sizeof(Frame),false)) break;
        if(!ValidFrame(Frame,Ready.connection_) || Frame.type_!=1) break;
        std::vector<char> Bytes(Frame.length_);
        if(!Transfer(Pipe,Bytes.data(),Frame.length_,false)) break;
        const std::string Request(Bytes.begin(),Bytes.end());
        std::string Reply=Documents?Documents->Handle(Request):Request;
        if(Request=="spawn")
        {
            wchar_t Program[32768]{}; GetModuleFileNameW(nullptr,Program,32768);
            auto Command=L"\""+std::wstring(Program)+L"\" --child";
            STARTUPINFOW Startup{}; Startup.cb=sizeof(Startup); PROCESS_INFORMATION Process{};
            if(!CreateProcessW(Program,Command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&Startup,&Process)) Reply="failed";
            else { Reply=std::to_string(Process.dwProcessId); CloseHandle(Process.hProcess); CloseHandle(Process.hThread); }
        }
        if(Request=="nested-token")
        {
            // Chromium duplicates the broker's token before creating its renderer.
            // Exercise access through a real self-process handle, including when
            // the owner was elevated and its Administrators SID is deny-only here.
            HANDLE Self=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,GetCurrentProcessId());
            HANDLE Token=nullptr, Restricted=nullptr;
            const bool Ok=Self && OpenProcessToken(Self,TOKEN_QUERY|TOKEN_DUPLICATE,&Token)
                && CreateRestrictedToken(Token,DISABLE_MAX_PRIVILEGE,0,nullptr,0,nullptr,0,nullptr,&Restricted);
            Reply=Ok?"restricted":"failed:"+std::to_string(GetLastError());
            if(Restricted)CloseHandle(Restricted);
            if(Token)CloseHandle(Token);
            if(Self)CloseHandle(Self);
        }
        if(Request=="environment")
        {
            wchar_t Value[16]{}; Reply=GetEnvironmentVariableW(L"HC_TEST_SECRET",Value,16)?"leaked":"clean";
        }
        if(Request=="system-drive")
        {
            char Value[MAX_PATH]{}; const auto Length=GetEnvironmentVariableA("SystemDrive",Value,MAX_PATH);
            Reply=Length && Length<MAX_PATH?std::string(Value,Length):"missing";
        }
        if(Request=="policy")
        {
            JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{}; JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            if(!QueryInformationJobObject(nullptr,JobObjectBasicUIRestrictions,&Ui,sizeof(Ui),nullptr)
                || !QueryInformationJobObject(nullptr,JobObjectExtendedLimitInformation,&Limits,sizeof(Limits),nullptr)) Reply="query-failed";
            else Reply=std::to_string(Ui.UIRestrictionsClass)+","+std::to_string(Limits.BasicLimitInformation.ActiveProcessLimit);
        }
        if(Request=="hang") { Sleep(60000); break; }
        Frame.type_=2; Frame.length_=DWORD(Reply.size());
        if(Request=="stale") ++Frame.requestId_;
        if(Request=="oversize") Frame.length_=HostPayloadLimit+1;
        if(!Transfer(Pipe,&Frame,sizeof(Frame),true) || !Transfer(Pipe,Reply.data(),DWORD(Reply.size()),true)) break;
    }
    CloseHandle(Pipe); return 0;
}
