#pragma once

/// 모듈

/// UIs
#include "gitUi.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Glyph.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QHeaderView>
#include <QIcon>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <chrono>

class QHBoxLayout;
class QLabel;
class QMenu;
class QVBoxLayout;
namespace fm::ui { class Button; class FlexLayout; class Label; }

/// 이 폴더의 화면들이 함께 쓰는 조각. 창 쪽 코드는 gitUi.hpp 만 본다.
namespace hc::git::ui
{
    using fm::style::Token;

    // ---- 작업 스레드
    /// 저장소 조회는 부르는 스레드를 막는다. 공용 풀을 쓰면 느린 저장소 하나가 다른 화면의 일을 막으므로 따로 둔다.
    [[nodiscard]] QThreadPool* Pool();
    [[nodiscard]] OperationContext MakeContext( std::stop_token Stop, std::chrono::seconds Limit = std::chrono::seconds( 60 ) );

    /// 폴더나 저장소 번호로 연다. 다른 Git 작업이 잠깐 잠근 것이면 조금 뒤 다시 해 본다. 작업 스레드에서 부른다.
    [[nodiscard]] Result<std::shared_ptr<Repository>> OpenRepository( const QString& Path, const QString& Id, const QJsonObject& Settings, const OperationContext& Context );

    /// 큰 자료의 마지막 참조를 작업 스레드에서 놓는다. 수십 MiB 를 화면 스레드에서 풀면 화면이 멈칫한다.
    void Retire( std::shared_ptr<const void> Value );

    /// 같은 자리의 조회 가운데 마지막 것만 살린다. 새로 부르거나 이 객체가 사라지면 앞의 것을 취소하고 결과를 버린다.
    class Latest final : public QObject
    {
    public:
        explicit Latest( QObject* Parent ) : QObject( Parent ) {}
        ~Latest() override { Cancel(); }
        template< class WorkFn, class DoneFn >
        void Run( WorkFn Work, DoneFn Done, const std::chrono::seconds Limit = std::chrono::seconds( 60 ) )
        {
            Cancel();
            source_ = std::stop_source(); running_ = true;
            using Value = std::invoke_result_t<WorkFn&, const OperationContext&>;
            auto* Watcher = new QFutureWatcher<Value>( this );
            connect( Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Done = std::move( Done )]() mutable {
                Watcher->deleteLater();
                running_ = false; drop_ = nullptr;
                Done( Watcher->future().takeResult() );
            } );
            // 이미 끝난 결과가 클 수 있다. 마지막 참조를 작업 스레드로 넘겨 화면 스레드에서 풀지 않는다.
            drop_ = [Watcher] {
                Watcher->disconnect(); auto Held = Watcher->future(); Watcher->setFuture( QFuture<Value>() ); Watcher->deleteLater();
                Pool()->start( [Held = std::move( Held )]() mutable { Held = QFuture<Value>(); } );
            };
            Watcher->setFuture( QtConcurrent::run( Pool(), [Work = std::move( Work ), Context = MakeContext( source_.get_token(), Limit )]() mutable { return Work( Context ); } ) );
        }
        void Cancel() { source_.request_stop(); running_ = false; if( const auto Drop = std::exchange( drop_, nullptr ) ) Drop(); }
        [[nodiscard]] bool Running() const { return running_; }
    private:
        std::stop_source    source_;
        std::function<void()> drop_;                // 지금 조회를 놓는 일. 놓은 조회는 끝나도 알리지 않는다
        bool                running_ = false;
    };

    /// 열려 있는 저장소의 신뢰가 바뀌었는지. 최근에 연 커밋처럼 등록 목록의 다른 것이 바뀐 때에는 알리지 않는다.
    class TrustWatch final : public QObject
    {
        Q_OBJECT
    public:
        /// 신뢰해야 열리는 저장소의 맨 위 폴더와, 열리지 않아 허용을 기다리는지. 신뢰가 필요 없는 저장소면 폴더가 비어 있다.
        struct Target { QString root_; bool blocked_ = false; };
        explicit TrustWatch( QObject* Parent );
        /// 저장소를 연 결과에서 지켜볼 것을 정한다. 디스크를 읽으므로 작업 스레드에서 부른다.
        [[nodiscard]] static Target Of( const Result<std::shared_ptr<Repository>>& Opened );
        /// 여는 사이에 이미 바뀌었을 수 있으므로 시작하자마자 한 번 확인한다.
        void                Start( const Target& Value );
        void                Stop();
    signals:
        void                sigChanged();
    private:
        void                check();
        Latest*             work_;
        Target              target_;
    };

    // ---- 글
    [[nodiscard]] QString ShortDate( const QDateTime& At );         // 올해면 12-26 09:32, 아니면 2025-12-26
    [[nodiscard]] QString FullDate( const QDateTime& At );          // 2026-12-26 09:32
    [[nodiscard]] QString SizeText( qint64 Bytes );                 // 29.18 KB
    [[nodiscard]] QString NativePath( const RepoPath& Path );       // src\decoder. 문장 속 폴더 이름
    /// 로컬 폴더가 작업 폴더의 어느 하위 폴더인지. 맨 위이거나 밖이거나 .git 안이면 빈 값. 대소문자와 접합은 디스크의 실제 이름을 따른다.
    /// 디스크를 읽으므로 작업 스레드에서 부른다.
    [[nodiscard]] RepoPath FolderInside( const RepositoryInfo& Info, const QString& Path );
    [[nodiscard]] QString FileName( const RepoPath& Path );
    [[nodiscard]] QString Subject( const Commit& Value );           // 제목이 없으면 (제목 없음)
    [[nodiscard]] QString Called( const QString& Word );            // v1.5.0이라는, release라는

    // ---- 그림
    enum class Picture { Commit, Cloud, Chain, Wrong, Download };
    void PaintPicture( QPainter* Painter, Picture Which, const QRectF& Rect, const QColor& Color );
    /// 확인됨 · 끝남의 초록 표시: 테두리 1 의 14 px 원과 체크. Rect 는 16 격자의 자리다. 공용 글리프는 선이 굵어 글보다 먼저 보인다.
    void PaintCheck( QPainter* Painter, const QRectF& Rect, const QColor& Color );
    class CheckMark final : public QWidget
    {
    public:
        explicit CheckMark( QWidget* Parent );
        /// 거짓이면 자리만 지킨다.
        void                SetChecked( bool Value );
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        bool                checked_ = true;
    };
    /// 테마를 따르는 아이콘. 그릴 때 색을 읽으므로 밝기가 바뀌어도 다시 만들지 않는다.
    [[nodiscard]] QIcon PictureIcon( Picture Which, const QWidget* Widget );
    /// 제품 파일 목록과 같은 셸 아이콘. 확장자로 고르며 파일을 열지 않으므로 그 버전에만 있는 파일에도 쓴다.
    /// 셸 조회는 fileIconService 의 작업 스레드가 한다. 아직 없으면 빈 문서 그림을 그리고, 오면 FileIcons() 가 알린다.
    [[nodiscard]] QIcon FileIcon( const QString& Name );
    class IconSignals final : public QObject
    {
        Q_OBJECT
    signals:
        void                sigReady();
    };
    [[nodiscard]] IconSignals& FileIcons();
    /// 태그 이름표와 주황 차선. 테마의 경고 색은 더 붉어 주의하라는 뜻으로 읽히므로 시안의 한 쌍을 따로 둔다.
    [[nodiscard]] QColor TagColor( const fm::style::ThemeColors& Colors );

    // ---- 목록
    class RowSignals final : public QObject
    {
        Q_OBJECT
    public:
        static RowSignals&  Shared();
        void                Set( Density Value );
        [[nodiscard]] Density Value() const { return value_; }
    signals:
        void                sigChanged();
    private:
        Density             value_ = Density::Normal;
    };
    [[nodiscard]] int RowHeight( const QWidget* Widget );
    /// 표의 글꼴은 '시스템 도구 표', 번호는 '코드' 글꼴 설정을 따른다.
    [[nodiscard]] QFont ListMono();

    struct Chip
    {
        enum class Kind { Branch, Remote, Tag, Note } kind_ = Kind::Branch;
        QString             text_;
    };
    /// 셀 하나를 그리는 데 필요한 것. 보이는 줄만 물으므로 그때그때 만든다.
    struct Cell
    {
        QString             text_;
        Token               tone_ = Token::Fg;
        QList<Chip>         chips_;
        bool                chipsAfter_ = false;    // 참이면 글 뒤에 둔다( 이름이 바뀐 자리 )
        bool                bold_ = false, mono_ = false, right_ = false;
        QIcon               icon_;
    };
    enum Role { CellRole = Qt::UserRole + 100, CommitRole, PathRole };

    class RowHeader final : public QHeaderView
    {
    public:
        RowHeader( int Inset, QWidget* Parent );
    protected:
        void                paintSection( QPainter* Painter, const QRect& Rect, int Section ) const override;
    private:
        int                 inset_;
    };

    /// 한 줄이 한 항목인 표. 고른 줄은 연한 강조 바탕에 테두리를 두르고, 포커스가 다른 목록에 있으면 테두리가 얇아진다.
    class RowList : public QTableView
    {
    public:
        explicit RowList( int Inset, QWidget* Parent = nullptr );
        [[nodiscard]] int   Inset() const { return inset_; }
        /// 폭이 정해진 칸과 늘어나는 칸. 늘어나는 칸이 최소 폭보다 좁아지면 가로 스크롤 대신 뒤쪽 칸부터 줄이지 않고 글을 줄인다.
        void                SetColumns( const QList<int>& Widths, int Stretch );
        /// 목록이 좁아 늘어나는 칸이 읽을 수 없을 만큼 줄면 숨길 칸. 앞의 것부터 숨기고, 넓어지면 다시 보인다.
        void                SetOptional( const QList<int>& Columns );
        [[nodiscard]] QList<int> Columns() const;
        void                SelectRow( int Row, bool Scroll = true );
        [[nodiscard]] int   CurrentRow() const { return currentIndex().row(); }
        /// 포커스가 다른 칸에 있어도 고른 줄이 답인 자리( 커밋 열기 창 ). 테두리를 얇게 하지 않는다.
        bool                strong_ = false;
        /// 포커스가 들어올 때 고른 줄이 없으면 첫 줄을 고를지. 고르는 것이 곧 답인 자리에서는 지나가기만 해도 답이 바뀌므로 끈다.
        bool                pickOnFocus_ = true;
        std::function<void( int Row, const QPoint& At )> menu_;
        std::function<void( int Row )> opened_;             // 두 번 누르기와 Return
        std::function<void( int Row )> picked_;             // 고른 줄이 바뀜
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
        void                focusInEvent( QFocusEvent* Event ) override;
        void                focusOutEvent( QFocusEvent* Event ) override;
        void                keyPressEvent( QKeyEvent* Event ) override;
        void                mouseDoubleClickEvent( QMouseEvent* Event ) override;
        void                contextMenuEvent( QContextMenuEvent* Event ) override;
        void                currentChanged( const QModelIndex& Current, const QModelIndex& Previous ) override;
        void                changeEvent( QEvent* Event ) override;
        void                resizeEvent( QResizeEvent* Event ) override;
    private:
        void                applyRows();
        void                fitColumns();
        int                 inset_, stretch_ = -1;
        QList<int>          widths_, optional_;     // 숨긴 칸의 폭도 기억한다
        bool                applying_ = false;
        QWidget*            tail_ = nullptr;        // 세로 스크롤 막대 위의 머리 띠
    };

    class RowDelegate : public QStyledItemDelegate
    {
    public:
        explicit RowDelegate( RowList* List );
        void                paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override;
        QSize               sizeHint( const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override;
        bool                helpEvent( QHelpEvent* Event, QAbstractItemView* View, const QStyleOptionViewItem& Option, const QModelIndex& Index ) override;
    protected:
        void                paintRow( QPainter* Painter, const QStyleOptionViewItem& Option ) const;
        RowList*            list_;
    private:
        [[nodiscard]] int   wanted( const Cell& Value, const QStyleOptionViewItem& Option ) const;
    };

    // ---- 글자 크기
    /// 도구 줄의 작은 단추. 높이 24에 보조 글자( 12 )를 쓴다. 글꼴 설정이 바뀌면 따라간다.
    void MakeSmall( fm::ui::Button* Button );
    /// 누르면 메뉴가 열리는 작은 단추. 글 바로 뒤에 ▾ 를 붙이고 안쪽 여백은 8 이다. 스타일의 메뉴 단추는 화살표가 글에서 멀다.
    void MakeSmallMenu( fm::ui::Button* Button, QMenu* Menu );
    void SetMenuText( fm::ui::Button* Button, const QString& Text );
    /// 화면 글꼴 크기 그대로 쓰는 글과 입력 칸. 공용 위젯의 정해진 크기( 12 ~ 13 )보다 큰 자리에 쓴다.
    void UseBodyFont( QWidget* Widget );
    /// 자리가 모자라면 다음 줄로 넘어가는 도구 줄. 사이 8, 세로 가운데.
    [[nodiscard]] fm::ui::FlexLayout* WrapRow( QWidget* Owner = nullptr );

    [[nodiscard]] int ChipWidth( const Chip& Value );
    void PaintChip( QPainter* Painter, const QRect& Rect, const Chip& Value, const fm::style::ThemeColors& Colors );

    // ---- 안내
    /// 목록이나 내용 자리를 대신하는 안내. 가운데에 그림 · 굵은 제목 · 설명 · 단추를 둔다.
    class Notice final : public QWidget
    {
        Q_OBJECT
    public:
        explicit Notice( QWidget* Parent = nullptr );
        void                Set( const QString& Title, const QString& Detail, std::optional<Picture> Which = {}, fm::ui::glyph::Glyph Glyph = fm::ui::glyph::None );
        fm::ui::Button*     AddButton( const QString& Text );
        void                ClearButtons();
        [[nodiscard]] QString Title() const;
        [[nodiscard]] QString Detail() const;
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        QWidget*            picture_ = nullptr;
        fm::ui::Label*      title_ = nullptr;
        fm::ui::Label*      detail_ = nullptr;
        QHBoxLayout*        buttons_ = nullptr;
    };

    /// 이 화면에서 처음 조작할 것: 자기가 정한 포커스 대상, 없으면 보이는 첫 단추나 입력칸. 없으면 nullptr.
    [[nodiscard]] QWidget* FirstControl( QWidget* Root );
    /// 창의 포커스가 이 위젯이나 그 안에 있는지. 창이 뒤에 있어도 돌아왔을 때 받을 위젯으로 본다.
    [[nodiscard]] bool HoldsFocus( const QWidget* Root );

    /// 바탕과 아래 · 위 선만 있는 띠. 도구 줄과 상세 줄이 쓴다.
    class Strip final : public QWidget
    {
    public:
        Strip( Token Fill, Qt::Edges Lines, QWidget* Parent );
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
    private:
        Token               fill_;
        Qt::Edges           lines_;
    };
}
