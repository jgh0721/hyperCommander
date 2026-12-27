#pragma once

/// 모듈

/// UIs
#include "commitModel.hpp"
#include "pageBase.hpp"

#include "selection.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

class QHBoxLayout;
class QLineEdit;
class QSplitter;
namespace fm::ui { class SegmentedControl; }

/// 이력( 시안 History ). 위는 흐름 그림과 커밋, 아래는 고른 커밋의 요약과 바뀐 파일.
namespace hc::git::ui
{
    class HistoryPage : public PageBase
    {
        Q_OBJECT
    public:
        HistoryPage( const QString& Path, QWidget* Parent );
        QString             Title() const override;
        QString             ToolTip() const override;
        QString             StatusLeft() const override;
        QString             StatusRight() const override;
        QJsonObject         CaptureState() const override;
        void                RestoreState( const QJsonObject& State ) override;
        bool                CanExecute( const QString& Command ) const override;
        bool                Execute( const QString& Command ) override;
        std::optional<DiffRequest> CurrentDiff() const override;
    protected:
        void                opened() override;
        void                reload() override;
        void                leave() override;
        bool                reading() const override;
        QWidget*            bodyFocus() const override;
        void                showEvent( QShowEvent* Event ) override;
    private:
        void                build();
        /// Expect 는 그 커밋이 결과에 있어야 하는지. 새로 고치거나 되살린 때만 참이고, 없으면 알린다.
        void                query( const ObjectId& Keep, bool Expect );
        void                replaced();
        void                progressed();
        void                place( int Row, int Offset );
        void                refreshList();
        void                noteTotal();
        void                picked();
        /// 지금 고른 커밋과 부모를 묻는다. 달라졌으면 앞 커밋의 파일과 반대쪽 빠른 보기를 바로 비운다.
        void                ask();
        void                setParent( int At );
        void                loadChanges();
        void                changesArrived();
        void                fitSplit();
        void                refreshDetail();
        void                refreshBranch();
        void                refreshPath();
        void                setNarrow( const RepoPath& Path );
        void                fillPathMenu();
        void                fillCommitMenu( fm::ui::Menu* Menu, bool WithOpen );
        void                fileMenu( const QPoint& At );
        void                openFolder( bool NewTab );
        void                copyId();
        [[nodiscard]] const CommitRow* commit() const;
        [[nodiscard]] ObjectId wanted() const;      // 다시 읽거나 저장할 때 지킬 커밋. 아직 찾는 중이면 대신 골라 둔 줄이 아니라 찾던 것
        [[nodiscard]] const Change* change() const;
        [[nodiscard]] DiffSide side( const Change& Value, bool New ) const;
        /// 고른 파일이 실제로 있는 커밋과 경로. 지운 파일이면 부모의 것.
        [[nodiscard]] std::pair<ObjectId, RepoPath> content( const Change& Value ) const;
        void                changeWithCurrent();
        [[nodiscard]] bool  filesFocused() const;

        NamePlate*          branch_ = nullptr;
        fm::ui::Label*      name_ = nullptr;
        fm::ui::SegmentedControl* scope_ = nullptr;
        QLineEdit*          find_ = nullptr;
        fm::ui::Button*     narrowButton_ = nullptr;
        fm::ui::Menu        *paths_ = nullptr, *parentMenu_ = nullptr;
        QSplitter*          split_ = nullptr;
        QStackedWidget*     listStack_ = nullptr;
        Notice*             empty_ = nullptr;
        RowList*            commits_ = nullptr;
        CommitModel*        model_ = nullptr;
        CommitDelegate*     delegate_ = nullptr;
        fm::ui::Label*      subject_ = nullptr;
        fm::ui::Label*      meta_ = nullptr;
        fm::ui::Button*     openButton_ = nullptr;
        fm::ui::Button*     moreButton_ = nullptr;
        fm::ui::SegmentedControl* parents_ = nullptr;
        fm::ui::Button*     parentButton_ = nullptr;
        RowList*            files_ = nullptr;
        ChangeModel*        changes_ = nullptr;
        StaleStrip*         strip_ = nullptr;
        /// 아래 목록이 답하고 있는 물음. 셋 가운데 하나라도 다르면 그 파일들로는 아무 명령도 하지 않는다.
        struct Asked { QString repository_; ObjectId commit_; int parent_ = 0; bool operator==( const Asked& ) const = default; };
        Answer<Asked, Result<QList<Change>>> answer_;
        Latest*             branchWork_;
        QTimer              findDelay_, pickDelay_;

        RepoPath            narrow_;                // 이력을 좁힌 경로
        ObjectId            keep_;                  // 되살리거나 지킬 커밋
        RepoPath            keepFile_;
        int                 offset_ = -1;           // 고른 줄이 화면 위에서 몇 번째였는지. 다시 읽은 뒤 같은 자리에 둔다
        int                 row_ = 0;               // 그 커밋이 몇 번째 줄이었는지. 깊은 곳이면 거기까지 읽는다
        int                 parent_ = 0;
        std::array<int, 2>  totals_{ -1, -1 };      // 좁히지 않은 커밋 수( 지금 브랜치, 모든 브랜치 ). 다 읽었을 때만 안다
        QList<int>          columns_;
        QList<int>          sizes_;
        bool                fitted_ = false, splitFitted_ = false;
        bool                placing_ = false;       // 프로그램이 줄을 고르는 중
        bool                moved_ = false;         // 읽는 동안 사용자가 다른 줄을 골랐다. 그것을 지킨다
        bool                seeking_ = false;       // 지킬 커밋이 아직 나오지 않음. 사용자가 새로 고르거나 이력을 끝까지 읽을 때까지 뒤에 오는 묶음에서 찾는다
        bool                expect_ = false, lost_ = false;
    };
}
