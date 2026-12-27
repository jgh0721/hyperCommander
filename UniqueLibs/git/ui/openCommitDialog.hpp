#pragma once

/// 모듈

/// UIs
#include "commitModel.hpp"
#include "selection.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QElapsedTimer>
#include <QTimer>

class QCheckBox;
class QLineEdit;
class QStackedWidget;
namespace fm::ui { class DialogHeader; class SegmentedControl; }

/// 커밋을 폴더로 열기( 시안 OpenCommit · OpenErrors ).
/// 여는 커밋은 언제나 전체 번호로 확인된 것이다. 비슷한 것을 대신 고르지 않으며, 확인되기 전에는 열기 단추를 누를 수 없다.
namespace hc::git::ui
{
    /// 브랜치 · 태그 · 최근에 연 커밋의 줄.
    struct NamedCommit
    {
        CommitChoice        choice_;
        QByteArray          ref_;
        QString             name_;                  // 입력 칸에 넣을 말. 이름이 없으면 짧은 번호
    };
    class NamedModel final : public QAbstractTableModel
    {
    public:
        NamedModel( const QString& DateTitle, QObject* Parent ) : QAbstractTableModel( Parent ), dateTitle_( DateTitle ) {}
        void                Set( QList<NamedCommit> Items );
        void                Filter( const QString& Text );
        [[nodiscard]] int   Total() const { return int( items_.size() ); }
        [[nodiscard]] const NamedCommit& At( int Row ) const { return items_[ shown_[ Row ] ]; }
        [[nodiscard]] const QList<NamedCommit>& Items() const { return items_; }
        int                 rowCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : int( shown_.size() ); }
        int                 columnCount( const QModelIndex& Parent = {} ) const override { return Parent.isValid() ? 0 : 3; }
        QVariant            data( const QModelIndex& Index, int Role = Qt::DisplayRole ) const override;
        QVariant            headerData( int Section, Qt::Orientation Direction, int Role = Qt::DisplayRole ) const override;
    private:
        QString             dateTitle_, text_;
        QList<NamedCommit>  items_;
        QList<int>          shown_;
    };

    /// 커밋을 하나로 정할 수 없는 이유. 바탕은 표와 같고 테두리와 그림의 색으로 무게를 나눈다.
    class ProblemBand final : public QWidget
    {
        Q_OBJECT
    public:
        enum class Tone { Info, Warn, Danger };
        explicit ProblemBand( QWidget* Parent );
        void                Set( Tone Value, const QString& Title, const QString& Detail );
        [[nodiscard]] QString Title() const;
        [[nodiscard]] QString Detail() const;
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        Tone                tone_ = Tone::Info;
        fm::ui::Label       *title_ = nullptr, *detail_ = nullptr;
    };

    class OpenCommitDialog : public QDialog
    {
        Q_OBJECT
    public:
        OpenCommitDialog( const OpenCommitRequest& Request, std::function<void( const OpenCommitChoice& )> Accepted, QWidget* Parent );
        ~OpenCommitDialog() override;
    signals:
        void                sigSettings();
    protected:
        void                explain( const storage::Error& Failure );       // 저장소를 열 수 없는 까닭. 준비 화면이 다룰 수 있으면 그 화면을 보인다
        bool                event( QEvent* Event ) override;
        void                keyPressEvent( QKeyEvent* Event ) override;
        bool                eventFilter( QObject* Object, QEvent* Event ) override;
        void                closeEvent( QCloseEvent* Event ) override;
        void                done( int Result ) override;
    private:
        enum Tab { History, Branches, Tags, Recent };
        struct Confirmed { Commit commit_; QString label_; QByteArray ref_; };
        /// 지금 가리키는 것: 적은 글이거나, 목록에서 고른 커밋과 그 이름. 같은 이름의 브랜치와 태그가 있으므로 이름만으로 구분하지 않는다.
        struct Aim { QString text_; ObjectId commit_; QByteArray ref_; bool operator==( const Aim& ) const = default; };
        /// 열기를 누른 순간의 커밋 · 폴더 · 여는 자리. 폴더를 확인하는 동안 다른 것을 고르면 통째로 버린다.
        struct Opening { Confirmed commit_; RepoPath folder_; bool newTab_ = false; };

        void                build();
        QWidget*            buildForm();
        void                openRepository();
        void                leave();                // 신뢰가 없어진 저장소를 놓는다. 하던 조회와 보이던 것을 모두 비운다
        void                loadNames();
        void                loadRecent();
        void                readRecent();           // 최근 목록의 제목. 그 탭을 처음 열 때 한 번에 읽는다
        [[nodiscard]] LogQuery historyQuery() const;
        void                loadHistory();
        void                refreshTabs();
        void                showTab( int Index );
        void                syncRow( int Index );   // 그 목록이 지금 가리키는 커밋의 줄을 고르게 한다. 없으면 아무 줄도 고르지 않는다
        /// 가리키는 것을 바꾼다. 달라졌으면 앞의 확인 · 요약 · 폴더 조회와 기다리던 열기를 모두 버린다.
        bool                aim( std::optional<Aim> Next );
        void                typed();
        void                lookup();
        void                looked( const QString& Text, const Result<CommitLookup>& Found );
        void                confirm( const Confirmed& Value );
        void                pickRow( Tab Which, int Row );
        void                pickChoice( int Row );
        void                enter( bool Shift );    // 입력 · 찾기 · 목록에서 누른 Return
        [[nodiscard]] const Confirmed* confirmed() const { return aim_.Get(); }
        [[nodiscard]] bool  composing( QEvent* Event );
        void                refreshSummary();
        void                clearProblem();
        /// 안내 띠.
        void                problem( ProblemBand::Tone Tone, const QString& Title, const QString& Detail );
        fm::ui::Button*     problemButton( const QString& Text );
        void                problemChoices( const QList<CommitChoice>& Choices, bool Kinds );
        void                missingFolder( const RepoPath& Wanted, const RepoPath& Nearest );
        void                findContent( const ObjectId& Blob );
        void                request( bool NewTab );
        void                finish( const RepoPath& Folder );
        void                refreshButtons();
        [[nodiscard]] QString called() const;       // 문장에서 부를 이름. v1.3.2 또는 짧은 번호
        [[nodiscard]] RowList* list( int Index ) const;
        [[nodiscard]] RowList* visibleList() const;

        OpenCommitRequest   request_;
        QJsonObject         values_;                // 마지막으로 열 때 쓴 설정
        std::function<void( const OpenCommitChoice& )> accepted_;
        std::shared_ptr<Repository> repo_;
        Answer<Aim, Confirmed> aim_;
        std::optional<Opening> opening_;
        std::optional<bool> wanted_;                // 확인이 끝나기 전에 누른 Return. 확인되면 그대로 연다
        bool                folderAsked_ = false;   // 폴더가 없다는 안내가 떠 있음
        bool                hasRemote_ = false;
        bool                historyStarted_ = false, recentRead_ = false, focusHistory_ = false;
        bool                preedit_ = false;       // 한글을 조합하는 중
        QElapsedTimer       committed_;             // 조합이 끝난 때
        ObjectId            blob_;                  // 이 내용을 담은 커밋만 보이는 중
        int                 files_ = -1, changed_ = -1;

        Latest              *open_, *names_, *recent_, *head_, *summary_, *folder_;
        TrustWatch*         trust_;
        QTimer              typeDelay_, findDelay_, busyDelay_;

        fm::ui::DialogHeader* header_ = nullptr;
        QStackedWidget*     stack_ = nullptr;
        QWidget*            form_ = nullptr;
        Notice*             notice_ = nullptr;
        SetupPage*          setup_ = nullptr;
        QLineEdit*          input_ = nullptr;
        QWidget*            state_ = nullptr;
        CheckMark*          mark_ = nullptr;
        fm::ui::Label*      stateText_ = nullptr;
        fm::ui::Label*      help_ = nullptr;
        QWidget*            trouble_ = nullptr;
        ProblemBand*        banner_ = nullptr;
        QWidget*            choiceCard_ = nullptr;
        RowList*            choices_ = nullptr;
        QAbstractItemModel* choiceModel_ = nullptr;
        QList<CommitChoice> choiceItems_;
        std::function<void()> askAgain_;            // 후보를 고르라는 처음 안내를 띠에 다시 놓는다
        QHBoxLayout*        troubleButtons_ = nullptr;
        QWidget*            troubleRow_ = nullptr;
        fm::ui::SegmentedControl* tabs_ = nullptr;
        QLineEdit*          find_ = nullptr;
        StaleStrip*         strip_ = nullptr;
        QStackedWidget*     lists_ = nullptr;
        Notice*             nothing_ = nullptr;
        RowList*            history_ = nullptr;
        CommitModel*        model_ = nullptr;
        NamedModel          *branchModel_ = nullptr, *tagModel_ = nullptr, *recentModel_ = nullptr;
        QList<RowList*>     named_;
        QWidget*            card_ = nullptr;
        fm::ui::Label       *summaryTitle_ = nullptr, *summaryMeta_ = nullptr, *summaryId_ = nullptr;
        QWidget*            followRow_ = nullptr;
        fm::ui::Label*      folderText_ = nullptr;
        QCheckBox*          follow_ = nullptr;
        fm::ui::Label*      footnote_ = nullptr;
        fm::ui::Button      *cancel_ = nullptr, *tab_ = nullptr, *opposite_ = nullptr;
        bool                picking_ = false;       // 프로그램이 줄을 고르는 중. 사용자가 고른 것으로 보지 않는다
    };
}
