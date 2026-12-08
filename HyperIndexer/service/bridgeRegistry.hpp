#pragma once
#include <QFileInfo>
#include <QString>
#include <QtCore/qt_windows.h>
#include <iterator>
#include <map>

namespace hc::index::service
{
    // 서비스가 띄운 evbridge 프로세스 목록. 서비스 모드 SDK2 중계(RelaySdk2)는 호출자 권한으로 거르지
    // 않으므로, 파이프 클라이언트가 이 목록의 프로세스일 때만 받는다. 프로세스 핸들을 들고 있는 동안에는
    // 그 PID가 다른 프로세스에 다시 쓰이지 않는다.
    class BridgeRegistry
    {
    public:
        explicit BridgeRegistry(QString Image) : image_(QFileInfo(Image).canonicalFilePath()) {}
        ~BridgeRegistry() { for (const auto& [Session, Process] : processes_) CloseHandle(Process); }
        BridgeRegistry(const BridgeRegistry&) = delete;
        BridgeRegistry& operator=(const BridgeRegistry&) = delete;

        // 핸들의 소유권을 넘겨받는다. 세션마다 하나만 둔다.
        void Track(DWORD Session, HANDLE Process)
        {
            Forget(Session);
            processes_[Session] = Process;
        }
        void Forget(DWORD Session)
        {
            const auto It = processes_.find(Session);
            if (It == processes_.end()) return;
            CloseHandle(It->second);
            processes_.erase(It);
        }
        HANDLE Process(DWORD Session) const
        {
            const auto It = processes_.find(Session);
            return It == processes_.end() ? nullptr : It->second;
        }
        const std::map<DWORD, HANDLE>& Processes() const { return processes_; }

        // Pid·Session은 GetNamedPipeClientProcessId·GetNamedPipeClientSessionId의 값이다.
        // 그 세션에 띄운 프로세스가 살아 있고, 그 PID이며, 실행 이미지가 이 설치의 hc-indexd.exe여야 한다.
        bool Allows(DWORD Pid, DWORD Session) const
        {
            const auto Process = this->Process(Session);
            if (!Process || !Pid || GetProcessId(Process) != Pid || WaitForSingleObject(Process, 0) != WAIT_TIMEOUT) return false;
            wchar_t Image[32768];
            DWORD Count = DWORD(std::size(Image));
            if (image_.isEmpty() || !QueryFullProcessImageNameW(Process, 0, Image, &Count)) return false;
            const auto Running = QFileInfo(QString::fromWCharArray(Image, int(Count))).canonicalFilePath();
            return !Running.isEmpty() && !Running.compare(image_, Qt::CaseInsensitive);
        }
    private:
        QString image_;
        std::map<DWORD, HANDLE> processes_;
    };
}
