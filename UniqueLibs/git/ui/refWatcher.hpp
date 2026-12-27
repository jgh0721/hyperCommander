#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitRepository.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QObject>
#include <string>
#include <vector>

/// HEAD와 브랜치 · 태그가 다른 도구에서 바뀌었는지 본다. git을 띄우지 않고 저장소 폴더의 파일 시각과 크기만 확인한다.
/// 폴더 감시 핸들은 상위 폴더의 이름 변경과 삭제를 막으므로 쓰지 않는다. 화면이 보이는 동안만 확인하고, 다시 보이면 바로 확인한다.
/// 같은 저장소를 여러 탭이 보아도 확인은 하나만 돈다. 탭마다 자기가 마지막으로 본 것과 견주므로, 가려져 있던 탭은 다시 보일 때 알게 된다.
namespace hc::git::ui
{
    /// 참조의 모습. 참조가 아주 많아 다 보지 못해도 HEAD와 지금 브랜치의 변화는 언제나 head_ 에 나타난다.
    struct RefPrint
    {
        QByteArray          head_;                  // HEAD, 지금 브랜치, packed-refs
        QByteArray          rest_;                  // 나머지 참조를 끝까지 본 결과. 아직 다 보지 못했으면 빈 값
        bool                remote_ = false;        // 네트워크에 있는 저장소
        int                 entries_ = 0;           // 이번에 훑은 항목 수
    };
    /// 참조를 어디까지 훑었는지. 한 번에 다 보지 못하면 다음 확인이 이어서 본다.
    struct RefScan
    {
        std::vector<std::wstring> folders_;         // 볼 폴더. 얕은 것부터
        size_t              at_ = 0;                // 보고 있는 폴더
        int                 seen_ = 0;              // 그 폴더에서 이미 본 항목 수
        QCryptographicHash  hash_{ QCryptographicHash::Md5 };
    };

    class RefWatch;

    class RefWatcher final : public QObject
    {
        Q_OBJECT
    public:
        static constexpr int Limit = 20000;         // 한 번에 훑는 항목 수. 닿으면 거기서 멈추고 나머지는 다음 확인이 본다

        explicit RefWatcher( QObject* Parent = nullptr );
        ~RefWatcher() override;
        void                Start( const RepositoryInfo& Info );
        void                Stop();
        void                SetActive( bool Active );       // 화면이 보이고 창이 활성일 때만 참
        /// 파일만 읽는다. 작업 스레드에서 부른다. 취소되었으면 빈 값이고 Scan 은 버려야 한다.
        [[nodiscard]] static std::optional<RefPrint> Read( const QString& GitDirectory, const QString& CommonDirectory, RefScan& Scan, const OperationContext& Context );
        /// 지금까지 시작한 확인의 수. 탭이 늘어도 확인이 늘지 않는지 시험이 본다.
        [[nodiscard]] static int Checks();
    signals:
        void                sigChanged();
    private:
        friend class RefWatch;
        void                take( const RefPrint& Now );
        std::shared_ptr<RefWatch> watch_;
        std::optional<RefPrint> seen_;
        bool                active_ = false;
    };
}
