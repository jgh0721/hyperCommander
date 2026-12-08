#pragma once
#include "resultSnapshot.hpp"
#include <functional>

namespace hc::index::compat
{
    // Everything SDK2 끝점: 숨은 창 EVERYTHING_TASKBAR_NOTIFICATION과 WM_COPYDATA.
    //
    // 사용자 모드는 같은 프로세스의 색인으로 답하고, 같은 로그온 세션의 프로세스에만 답한다.
    // 서비스 모드는 세션 0 격리 때문에 사용자 세션의 evbridge가 창을 열고 질의를 네이티브 파이프의
    // RelaySdk2로 서비스에 넘긴다. 이때는 실제 Everything과 같이 호출자 권한으로 거르지 않으므로,
    // 그 데스크톱의 모든 프로세스(보통 이상의 무결성, AppContainer·제한 토큰 제외)가 색인된 모든 이름을
    // 받는다. SDK2 메시지에는 원래 요청자의 인증된 신원이 없기 때문이다. SDK3·네이티브 파이프는 계속
    // 호출자 가장으로 거른다.
    class Sdk2
    {
    public:
        // Kind는 COPYDATASTRUCT::dwData(2 또는 18), Request는 lpData 바이트 그대로다. 빈 응답은 답하지 않음이다.
        using Relay = std::function<QByteArray(quint32 Kind, const QByteArray& Request)>;
        explicit Sdk2(IndexCatalog& Catalog) : catalog_(&Catalog) { pool_.setMaxThreadCount(1); }
        explicit Sdk2(Relay Forward) : relay_(std::move(Forward)) { pool_.setMaxThreadCount(1); }
        ~Sdk2();
        bool Start(const QString& Instance);
    private:
        static LRESULT CALLBACK WindowProc(HWND Window, UINT Message, WPARAM Word, LPARAM Param);
        bool enqueue(const COPYDATASTRUCT& Data);
        IndexCatalog* catalog_ = nullptr;
        Relay relay_;
        QThreadPool pool_;
        std::wstring class_;
        HWND window_ = nullptr;
        std::atomic_bool stop_ = false;
        std::atomic_uint pending_ = 0;
    };

    // 서비스가 RelaySdk2 페이로드(quint32 Kind + lpData)를 풀어 LISTW/LIST2 응답 바이트를 만든다.
    // 형식이 틀리면 빈 값을 돌려준다.
    QByteArray AnswerSdk2Relay(IndexCatalog& Catalog, QByteArrayView Payload, const std::atomic_bool& Stop);

    // 서비스 모드 evbridge 진입점. 창을 열지 못하면(이름을 다른 프로세스가 쓰는 중) BridgeNameInUse로 끝난다.
    inline constexpr int BridgeNameInUse = 7;
    int RunBridge(const QString& Instance);
}
