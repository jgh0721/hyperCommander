#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitTypes.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <QJsonObject>
#include <memory>

/// 이 PC에서 연 저장소, 최근에 연 커밋, 신뢰하는 저장소. HyperCommander.git.json 한 파일에 둔다.
/// 여러 HyperCommander 프로세스가 함께 쓰므로 쓸 때 잠그고 다시 읽어 합친다. 모든 함수는 어느 스레드에서나 불러도 된다.
namespace hc::git
{
    struct RecentCommit
    {
        ObjectId            commit_;
        QString             label_;                 // 열 때 입력한 이름: v1.4.0, main. 번호로 열었으면 빈 값
        QByteArray          ref_;                   // label_ 이 브랜치나 태그면 전체 이름
        QDateTime           opened_;
    };
    struct KnownRepository
    {
        QString             id_;                    // UUID
        QString             path_;                  // 작업 폴더. bare 저장소면 git-dir
        QString             commonDirectory_;
        QString             name_;
        QDateTime           used_;
        QList<RecentCommit> commits_;               // 최근 것부터, 최대 20개
    };
    struct TrustedPath
    {
        QString             path_;
        QDateTime           allowed_;
    };

    class RepositoryRegistry final : public QObject
    {
        Q_OBJECT
    public:
        static RepositoryRegistry& Shared();
        /// 시험과 다른 설정 폴더를 위한 것. Shared() 는 hc::settings::Paths() 를 쓴다.
        explicit RepositoryRegistry( const QString& File, QObject* Parent = nullptr );
        ~RepositoryRegistry() override;

        [[nodiscard]] QList<KnownRepository>            Repositories() const;           // 최근에 쓴 것부터
        [[nodiscard]] std::optional<KnownRepository>    Find( const QString& Id ) const;
        /// commonDirectory_ 와 path_ 가 같은 저장소가 있으면 그 번호를, 없으면 새 번호를 준다.
        QString                                         Register( const QString& Path, const QString& CommonDirectory, const QString& Name );
        /// 대기열에 넣으면 true. 실제 기록은 순서대로 작업 스레드에서 한다.
        bool                                            NoteOpened( const QString& Id, const RecentCommit& Commit );
        [[nodiscard]] std::optional<RecentCommit>       Opened( const QString& Id, const ObjectId& Commit ) const;
        bool                                            Move( const QString& Id, const QString& NewPath, const QString& NewCommonDirectory );
        bool                                            Forget( const QString& Id );

        [[nodiscard]] QList<TrustedPath>                Trusted( bool* Ok = nullptr ) const;
        [[nodiscard]] bool                              IsTrusted( const QString& Path ) const;
        bool                                            Trust( const QString& Path );
        bool                                            Distrust( const QString& Path );
    signals:
        void                                            sigChanged();
    private:
        QString                                         file_;
        struct State;
        std::shared_ptr<State>                          state_;
        QJsonObject                                     seen_;
        enum class Write { Normal, Interactive, Note };
        bool update( const std::function<void( QJsonArray&, QJsonArray& )>& Edit, Write Mode = Write::Normal );
    };
}
