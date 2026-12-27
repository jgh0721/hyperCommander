#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitLocation.hpp"
#include "UniqueLibs/git/core/gitRepository.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QKeySequence>
#include <QWidget>
#include <functional>

/// HyperCommander 창이 쓰는 Git 화면의 전부. 창 쪽 코드는 이 헤더만 포함하고, 화면은 패널 · 탭 · 명령을 모른 채 신호로 부탁한다.
/// 모든 함수와 신호는 UI 스레드에서만 쓴다. 저장소 조회는 화면 안에서 작업 스레드로 넘기고, 화면이 닫히면 취소한다.
namespace hc::git::ui
{
    /// general.git 을 읽는 함수. 창이 시작할 때 한 번 넣는다. 화면은 필요할 때마다 부른다.
    void SetSettingsSource( std::function<QJsonObject()> Source );
    [[nodiscard]] QJsonObject Settings();
    /// 명령의 단축키를 읽는 함수. 메뉴가 뜰 때마다 불러 사용자가 바꾼 키를 보인다. 넣지 않으면 제품 기본값이다.
    void SetKeySource( std::function<QKeySequence( const QString& )> Source );
    [[nodiscard]] QKeySequence KeyFor( const QString& Command );
    /// 설정의 '행 밀도'. 창이 시작할 때와 설정이 바뀔 때 넣으면 열려 있는 목록이 바로 따른다. 넣지 않으면 보통이다.
    enum class Density { Compact, Normal, Relaxed };
    void SetDensity( Density Value );

    // ---- 커밋을 폴더로 열기( 시안 OpenCommit · OpenErrors )
    struct OpenCommitRequest
    {
        QString             path_;                  // 로컬 폴더. repository_ 가 있으면 무시
        QString             repository_;            // 이미 연 커밋 폴더에서 부를 때의 저장소 번호
        ObjectId            current_;               // 지금 보고 있는 커밋( 목록에서 처음 고를 것 )
        RepoPath            folder_;                // 지금 보고 있는 하위 폴더
        bool                preferTab_ = false;     // openIn 설정이 "tab" 이면 이 패널의 새 탭이 기본 단추
    };
    struct OpenCommitChoice
    {
        Location            at_;
        QString             label_;                 // v1.4.0, main. 번호로 골랐으면 빈 값
        QByteArray          ref_;
        bool                newTab_ = false;        // 참이면 이 패널의 새 탭, 거짓이면 반대편 패널
    };
    /// 창을 띄우고 바로 돌아온다. 취소하면 Accepted 를 부르지 않는다. Git이 없거나 신뢰가 필요하면 그 안내를 먼저 보인다.
    /// ShowSettings 는 그 안내의 '설정 열기'가 부른다. Page::sigSettings 와 같은 일이다.
    void OpenCommit( QWidget* Parent, const OpenCommitRequest& Request, std::function<void( const OpenCommitChoice& )> Accepted, std::function<void()> ShowSettings = {} );

    // ---- 신뢰 확인( 시안 Problems )
    /// 허용하면 등록하고 참을 돌려준다.
    [[nodiscard]] bool ConfirmTrust( QWidget* Parent, const Candidate& Candidate );

    // ---- 차이 보기( 시안 DiffOnly 오른쪽 · FileHistory 아래 )
    struct DiffSide
    {
        enum class Kind { None, Commit, WorkFile } kind_ = Kind::None;
        ObjectId            commit_;
        RepoPath            path_;                  // WorkFile 도 저장소 안의 경로
        QString             label_;                 // v1.4.0, 현재, 2f7ac98
        bool                operator==( const DiffSide& ) const = default;
    };
    struct DiffRequest
    {
        QString             repository_;
        DiffSide            old_, new_;
        bool                operator==( const DiffRequest& ) const = default;
    };
    /// 두 버전의 차이. 나란히 · 위아래 · 내용만. 바이너리와 너무 큰 파일은 이유와 크기를 보인다.
    class DiffView : public QWidget
    {
        Q_OBJECT
    public:
        using QWidget::QWidget;
        enum class Mode { SideBySide, Unified, Content };
        virtual void        Show( const DiffRequest& Request ) = 0;
        /// 보일 것이 없음. 앞의 차이와 그 단추 · 고른 글을 바로 비운다.
        virtual void        Clear() = 0;
        virtual void        SetMode( Mode Value ) = 0;
        [[nodiscard]] virtual Mode CurrentMode() const = 0;
        /// FileHistory 처럼 위아래 하나만 쓰고 도구 줄이 없는 자리.
        virtual void        SetToolBarVisible( bool Visible ) = 0;
        [[nodiscard]] virtual QString Title() const = 0;            // view.cpp 차이
        [[nodiscard]] virtual QString StatusLeft() const = 0;
        [[nodiscard]] virtual QString StatusRight() const = 0;
    signals:
        void                sigChanged();
        void                sigCompare( const hc::git::ui::DiffRequest& Request );      // HyperCompare로 열기
    };
    [[nodiscard]] DiffView* MakeDiffView( QWidget* Parent = nullptr );

    // ---- 탭 하나를 채우는 화면
    class Page : public QWidget
    {
        Q_OBJECT
    public:
        using QWidget::QWidget;
        [[nodiscard]] virtual QString Title() const = 0;            // 탭 제목
        [[nodiscard]] virtual QString ToolTip() const = 0;
        [[nodiscard]] virtual QString StatusLeft() const = 0;
        [[nodiscard]] virtual QString StatusRight() const = 0;
        [[nodiscard]] virtual QJsonObject CaptureState() const = 0; // 다시 켰을 때와 탭 복제에 쓴다
        virtual void        RestoreState( const QJsonObject& State ) = 0;
        virtual void        Refresh() = 0;
        virtual void        FocusContent() = 0;
        virtual void        SetPanelActive( bool Active ) = 0;
        /// 창의 명령을 이 화면이 처리할 수 있는지와 처리: hc.git.openCommit · hc.git.fileHistory · hc.viewer.quick · hc.file.view · hc.file.compare · hc.git.copyCommitId …
        [[nodiscard]] virtual bool CanExecute( const QString& Command ) const = 0;
        virtual bool        Execute( const QString& Command ) = 0;
        /// 지금 고른 줄의 차이. 빠른 보기가 열려 있으면 고른 것이 바뀔 때마다 sigSelectionChanged 뒤에 다시 묻는다.
        /// 고른 것이 바뀌면 신호가 바로 나오고 이때는 비어 있을 수 있다. 그러면 앞의 차이를 지운다. 준비되면 신호가 한 번 더 나온다.
        [[nodiscard]] virtual std::optional<DiffRequest> CurrentDiff() const = 0;
    signals:
        void                sigChanged();                           // 제목 · 상태 줄 · 명령 가능 여부
        void                sigSelectionChanged();
        void                sigOpenCommit( const hc::git::ui::OpenCommitChoice& Choice );
        void                sigFileHistory( const QString& Repository, const hc::git::ObjectId& From, const hc::git::RepoPath& Path );
        void                sigPreview( const hc::git::ui::DiffRequest& Request );      // Ctrl+Q
        void                sigView( const QString& Repository, const hc::git::ObjectId& Commit, const hc::git::RepoPath& Path );  // F3
        void                sigCompare( const hc::git::ui::DiffRequest& Request );      // Ctrl+O
        void                sigCopy( const QString& Repository, const hc::git::ObjectId& Commit, const QList<hc::git::RepoPath>& Paths );
        void                sigSettings();
    };
    /// 이력( 시안 History ). Git이 없거나 신뢰가 필요하면 그 안내( SetupPage )를 같은 자리에 보이고, 준비되면 스스로 채운다.
    [[nodiscard]] Page* MakeHistoryPage( const QString& Path, QWidget* Parent = nullptr );
    /// 파일 하나의 이력( 시안 FileHistory ). From 이 비어 있으면 HEAD 부터.
    [[nodiscard]] Page* MakeFileHistoryPage( const QString& Repository, const ObjectId& From, const RepoPath& Path, QWidget* Parent = nullptr );

    // ---- Git 준비( 시안 GitSetup · GitSteps )
    /// Git이 없음 · 받는 중 · 실패 · 오래됨 · 신뢰 필요를 보이는 자리. 준비되면 sigReady.
    class SetupPage : public QWidget
    {
        Q_OBJECT
    public:
        using QWidget::QWidget;
        /// 준비가 필요 없으면 거짓.
        virtual bool        ShowFor( const storage::Error& Failure, const QString& Path ) = 0;
    signals:
        void                sigReady();
        void                sigSettings();
    };
    [[nodiscard]] SetupPage* MakeSetupPage( QWidget* Parent = nullptr );
    /// 설치된 Git에 LFS가 없을 때의 물음. 받기 시작하면 참.
    [[nodiscard]] bool OfferLfs( QWidget* Parent, const QString& Repository, int Files );

    // ---- 설정 › 도구 › Git( 시안 Settings · GitCard )
    class SettingsPage : public QWidget
    {
        Q_OBJECT
    public:
        using QWidget::QWidget;
        virtual void        Load( const QJsonObject& General ) = 0;
        virtual void        Store( QJsonObject& General ) const = 0;
        /// 고른 git.exe 확인 중일 때만 적용을 보류하고 성공한 뒤 saveReady로 한 번만 요청한다.
        virtual bool        DeferSave( bool Close ) = 0;
        virtual void        CancelPending() = 0;
        /// 일반 설정과 다른 페이지의 저장이 모두 성공한 뒤에만 신뢰 목록을 반영한다.
        virtual void        Commit() {}
    signals:
        void                edited();
        void                saveReady( bool Close );
    };
    [[nodiscard]] SettingsPage* MakeSettingsPage( QWidget* Parent = nullptr );
}
