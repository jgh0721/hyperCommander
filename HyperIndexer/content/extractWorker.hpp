#pragma once
/// 모듈
#include "extract.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QString>
#include <QtCore/qt_windows.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace hc::index::content
{
    namespace detail
    {
        // 샌드박스 자식 하나: 제한 토큰(관리자 그룹 거부, 특권 제거) + Low IL + 자기 Job
        // (KILL_ON_JOB_CLOSE, 프로세스 메모리 192 MB, 프로세스 1개, 처리 안 된 예외에서 바로 종료).
        struct SandboxChild
        {
            HANDLE process_ = nullptr;
            HANDLE job_ = nullptr;
            HANDLE port_ = nullptr;     // Job 통지 포트(메모리 한도) — WatchMemory로 띄운 때만

            SandboxChild() = default;
            ~SandboxChild() { Close(); }
            SandboxChild(const SandboxChild&) = delete;
            SandboxChild& operator=(const SandboxChild&) = delete;

            bool Running() const;
            // Job을 끝내고 프로세스가 사라질 때까지 기다린다.
            void Terminate();
            // 핸들을 닫는다. Job을 닫으면 아직 남은 자식도 끝난다.
            void Close();
            quint64 JobCpu100ns() const;
            quint64 ProcessCpu100ns() const;
            // 통지 포트를 비우며 프로세스 메모리 한도 통지가 있었는지 본다(프로세스가 끝난 뒤에 부른다).
            bool MemoryLimitHit();
        };

        // 샌드박스 워커의 주 토큰(호출자가 CloseHandle). 일반·관리자 권한·SYSTEM 모두 Administrators deny-only, 특권 제거, 낮은 무결성,
        // restricted SID 없음. 실패하면 nullptr과 Error.
        HANDLE CreateSandboxToken(QString& Error);
        // "hc-indexd.exe <Arguments>"를 샌드박스 안에서 띄운다. Inherit의 핸들만 물려준다(PROC_THREAD_ATTRIBUTE_HANDLE_LIST).
        // 작업 개체: 프로세스 1개·메모리 192 MB·UI 제한. 자식 프로세스 생성 금지, 낮은 무결성 이미지·확장 지점 DLL 적재 금지.
        bool StartSandboxed(const QString& Arguments, std::span<const HANDLE> Inherit, bool WatchMemory, SandboxChild& Child, QString& Error,
            const QString& Executable = {});
    }

    // hc-indexd extract --worker: 감독이 넘긴 공유 구역에서 요청을 받아 추출하고 결과를 쓴다. 파일은 열지 않는다.
    // TestHooks는 HC_EXTRACT_TEST_HOOKS 빌드에서 --test-hooks로 띄운 때만 참이 된다.
    class TagRangeSource;
    int RunExtractWorker(quintptr Section, quintptr Request, quintptr Response, bool TestHooks, quint32 Version);

    // 상주 추출 워커 감독. 여러 스레드에서 불러도 된다: 슬롯(워커 프로세스 + 공유 구역) N개를 두고, 빈 슬롯이 없으면 기다린다.
    // 기본은 슬롯 1개다 — 문서는 본문 후보의 일부(D: 3,200개)이고 워커 하나가 최대 192 MB를 쓸 수 있어서, 상시 메모리를 늘리지
    // 않고 직렬화한다. 최초 구축처럼 문서가 몰리는 때만 호출자(P6)가 slots_를 늘린다.
    class ExtractSupervisor
    {
    public:
        struct Options
        {
            int slots_ = 1;
            quint32 timeoutMs_ = 5000;          // 문서당 제한 시간(감독이 잰다)
            quint32 recycleAfter_ = 1000;       // 이만큼 처리한 워커는 새로 띄워 누수를 끊는다
            quint32 idleExitMs_ = 30000;        // 워커가 요청 없이 이만큼 지나면 스스로 끝난다(상주 메모리 반납)
            quint32 failureCache_ = 4096;       // 같은 실행 안 실패 캐시 항목 수
            bool testHooks_ = false;            // 시험 전용: 워커를 --test-hooks로 띄운다
            QString executable_;                // 비우면 applicationDirPath()/hc-indexd.exe
            quint32 testVersion_ = 0;
        };

        struct Statistics
        {
            quint64 documents_ = 0, started_ = 0, recycled_ = 0, idleRestarts_ = 0;
            quint64 crashes_ = 0, timeouts_ = 0, memoryLimits_ = 0, cancelled_ = 0, cacheHits_ = 0;
            quint64 peakWorkerBytes_ = 0;
            DWORD workerPid_ = 0;
        };

        ExtractSupervisor();
        explicit ExtractSupervisor(Options Value);
        ~ExtractSupervisor();
        ExtractSupervisor(const ExtractSupervisor&) = delete;
        ExtractSupervisor& operator=(const ExtractSupervisor&) = delete;

        // ContentKey(원본 SHA-256 등)를 주면 같은 실행 안에서 실패한 콘텐츠를 다시 열지 않는다.
        // 영속 실패 목록은 엔진 카탈로그 몫이다(interfaces.md).
        ExtractOutcome Extract(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel,
            QByteArrayView ContentKey = {});
        // 편의용: 파일을 읽어 넘긴다. 해시를 위해 이미 읽은 바이트가 있으면 위 함수를 쓴다(파일을 두 번 열지 않도록).
        ExtractOutcome Extract(const QString& Path, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel);
        ExtractOutcome ExtractTags(TagRangeSource& Source, QByteArrayView Extension, const std::atomic_bool& Cancel);
        Statistics Stats() const;
        // 새 요청을 막고 진행 중인 요청이 끝나기를 기다린 뒤 워커를 모두 끝낸다.
        void Shutdown();

    private:
        struct Slot;
        ExtractOutcome dispatch(QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel,
            QByteArrayView ContentKey, TagRangeSource* Source);
        ExtractOutcome run(Slot& Target, QByteArrayView Bytes, ExtractFormat Format, quint32 MaxChars, const std::atomic_bool& Cancel,
            TagRangeSource* Source);
        bool start(Slot& Target, QString& Error);
        void stop(Slot& Target);
        void count(quint64 Statistics::* Field);

        Options options_;
        mutable std::mutex lock_;
        std::condition_variable free_;
        std::vector<std::unique_ptr<Slot>> slots_;
        Statistics stats_;
        QHash<QByteArray, ExtractOutcome> failures_;
        bool shutdown_ = false;
    };
}
