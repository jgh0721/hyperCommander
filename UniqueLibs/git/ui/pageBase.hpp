#pragma once

/// 모듈

/// UIs
#include "gitParts.hpp"
#include "refWatcher.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <memory>

class QStackedWidget;
namespace fm::ui { class Menu; }

/// 저장소를 열고, 열 수 없으면 준비 화면이나 이유를 같은 자리에 보이는 일. 이력과 파일 이력이 함께 쓴다.
namespace hc::git::ui
{
    class PageBase : public Page
    {
    public:
        explicit PageBase( QWidget* Parent );
        void                SetPanelActive( bool Active ) override;
        void                Refresh() override;
        void                FocusContent() override;
    protected:
        /// 내용 위젯. 파생 클래스가 여기에 배치를 만든다.
        [[nodiscard]] QWidget* body() const { return body_; }
        [[nodiscard]] const std::shared_ptr<Repository>& repo() const { return repo_; }
        /// 폴더나 저장소 번호로 연다. 준비 화면이 끝나면 스스로 다시 연다.
        /// 번호와 Root 를 함께 주면 그 저장소만 연다. 등록이 지워졌으면 Root 를 열되, 그 자리가 이제 다른 저장소의 하위 폴더면 열지 않는다.
        void                open( const QString& Path, const QString& Repository, const QString& Root = {} );
        /// 아직 열지 않고 자리만 정한다. 제목은 열기 전에도 쓴다. 탭을 되살리는 RestoreState 가 바로 뒤에 올 수 있어 여는 일은 한 박자 늦춘다.
        void                openLater( const QString& Path, const QString& Repository );
        void                explain( const storage::Error& Failure );
        void                showBody();
        [[nodiscard]] bool  bodyShown() const;
        [[nodiscard]] bool  panelActive() const { return active_; }
        [[nodiscard]] QString openPath() const { return path_; }
        [[nodiscard]] QString openId() const { return repo_ ? repo_->Info().id_ : id_; }
        [[nodiscard]] QString openRoot() const { return root_; }
        /// 이력을 연 폴더가 저장소의 어디인지. 맨 위면 빈 값.
        [[nodiscard]] const RepoPath& innerFolder() const { return inner_; }
        void                setInnerFolder( const RepoPath& Path ) { inner_ = Path; }
        /// 다른 도구가 참조를 바꾸었을 때 읽는 중이면 끝난 뒤 한 번만 다시 읽는다. 읽기가 끝날 때마다 파생 클래스가 부른다.
        void                caughtUp();
        /// 보이는 화면이 바뀐 뒤 포커스를 받을 것을 다시 정한다. Mine 은 바뀌기 전에 포커스가 이 화면에 있었는지다.
        void                refreshFocus( bool Mine );
        [[nodiscard]] bool  hasWebPage() const { return web_; }
        /// 원격 서비스의 웹 페이지를 기본 브라우저로 연다. 사용자가 메뉴에서 고른 때만 부른다.
        void                openWebPage( const ObjectId& Commit, const RepoPath& Path );

        virtual void        opened() = 0;           // 저장소가 준비됨
        virtual void        reload() = 0;           // 같은 저장소를 고른 줄을 지키며 다시 읽기
        virtual void        leave() = 0;            // 저장소를 놓기 전에 보던 자리를 적어 두고 조회와 내용을 모두 비움
        [[nodiscard]] virtual bool reading() const = 0;             // 목록을 아직 읽는 중인지
        [[nodiscard]] virtual QWidget* bodyFocus() const = 0;       // 내용이 보일 때 포커스를 받을 것. 없으면 nullptr
        bool                event( QEvent* Event ) override;
        void                showEvent( QShowEvent* Event ) override;
        void                hideEvent( QHideEvent* Event ) override;
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        void                watch();
        QString             path_, id_, root_;
        QJsonObject         values_;                // 마지막으로 열 때 쓴 설정
        RepoPath            inner_;
        std::shared_ptr<Repository> repo_;
        Latest              *open_, *webCheck_, *webOpen_;
        RefWatcher*         watcher_;
        TrustWatch*         trust_;
        QStackedWidget*     stack_;
        QWidget*            body_;
        Notice*             notice_;
        SetupPage*          setup_ = nullptr;
        bool                active_ = false, web_ = false, started_ = false, again_ = false;
    };

    /// 이름표. 흰 바탕에 테두리만 있고 누를 수 없다( 경로와 브랜치 이름 ).
    class NamePlate final : public QWidget
    {
    public:
        explicit NamePlate( QWidget* Parent );
        void                Set( const QIcon& Icon, const QString& Text );
        [[nodiscard]] QString Text() const { return text_; }
        QSize               sizeHint() const override;
        QSize               minimumSizeHint() const override;
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        QIcon               icon_;
        QString             text_;
    };

    /// 바이트 경로를 설정에 적는 글로. 되돌릴 때 같은 바이트가 나온다.
    [[nodiscard]] QString EncodePath( const RepoPath& Path );
    /// 저장소 안의 경로가 될 수 없는 글이면 빈 값.
    [[nodiscard]] RepoPath DecodePath( const QString& Text );
    /// 커밋 번호가 아니면 빈 값.
    [[nodiscard]] ObjectId DecodeId( const QJsonValue& Value );
    [[nodiscard]] QJsonArray EncodeNumbers( const QList<int>& Values );
    /// 저장한 칸 너비. 개수가 다르면 다른 판의 것이므로 빈 목록을 주고, 0 이하이거나 터무니없이 넓은 칸은 기본 너비로 바꾼다. Stretch 는 남는 폭을 채우는 칸.
    [[nodiscard]] QList<int> DecodeColumns( const QJsonValue& Value, const QList<int>& Defaults, int Stretch );
    /// 저장한 위아래 나눔. 쓸 수 없으면 빈 목록.
    [[nodiscard]] QList<int> DecodeSplit( const QJsonValue& Value );
    /// 화면 상태의 판. 2 부터 저장소를 번호와 맨 위 폴더로 적는다. 적지 않은 것은 첫 판이고, 아는 것보다 새롭거나 숫자가 아니면 뜻이 다를 수 있으므로 0 을 준다.
    constexpr int StateVersion = 2;
    [[nodiscard]] int VersionOf( const QJsonObject& State );
}
