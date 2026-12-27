#include "stdafx.h"
#include "commitModel.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPainter>
#include <QPromise>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace
    {
        bool same( const LogQuery& Left, const LogQuery& Right )
        {
            return Left.from_ == Right.from_ && Left.allBranches_ == Right.allBranches_ && Left.text_ == Right.text_ && Left.path_ == Right.path_ && Left.follow_ == Right.follow_ && Left.contains_ == Right.contains_ && Left.addedOnly_ == Right.addedOnly_;
        }
    }

    struct CommitModel::Batch
    {
        std::vector<CommitRow> rows_;
        bool                last_ = false, complete_ = false, remote_ = false;
        std::optional<storage::Error> failure_;
    };

    // 읽기 하나가 끝난 뒤에만 다음 읽기에 넘기므로 한 번에 한 스레드만 만진다.
    struct CommitModel::Reader
    {
        LaneBuilder         lanes_;
        QSet<ObjectId>      reached_;               // 원격 브랜치에서 닿는다고 알려진 부모
        QHash<QString, QString> names_;             // 작성자는 몇 명뿐이므로 같은 문자열을 함께 쓴다
        bool                follow_ = false;        // 파일 이력
        bool                plain_ = false, remote_ = false;

        CommitRow Take( LogRow Row )
        {
            CommitRow Result;
            if( follow_ ) Result.path_ = Row.newPath_.isEmpty() ? Row.oldPath_ : Row.newPath_;
            auto& Name = names_[ Row.commit_.author_ ];
            if( Name.isNull() ) Name = Row.commit_.author_;
            Row.commit_.author_ = Name;
            if( !plain_ ) {
                Result.graph_ = lanes_.Next( Row.commit_.id_, Row.commit_.parents_ );
                bool Reached = reached_.remove( Row.commit_.id_ );
                for( const auto& Item : Row.refs_ ) if( Item.kind_ == RefKind::RemoteBranch ) Reached = remote_ = true;
                if( Reached ) for( const auto& Parent : Row.commit_.parents_ ) reached_.insert( Parent );
                Result.pushed_ = Reached;
            }
            Result.log_ = std::move( Row );
            return Result;
        }
    };

    CommitModel::CommitModel( QList<Column> Columns, QObject* Parent ) : QAbstractTableModel( Parent ), columns_( std::move( Columns ) )
    {
    }

    CommitModel::~CommitModel()
    {
        stop_.request_stop();
    }

    void CommitModel::Load( std::shared_ptr<Repository> Repo, const LogQuery& Query, const int Limit, const ObjectId& Keep )
    {
        repo_ = std::move( Repo ); query_ = Query; keep_ = Keep; stale_ = false;
        reader_ = std::make_shared<Reader>();
        // 찾은 커밋만 있으면 사이의 부모가 빠져 차선을 이을 수 없다.
        reader_->follow_ = Query.follow_;
        reader_->plain_ = !Query.text_.isEmpty() || !Query.path_.isEmpty() || !Query.contains_.isEmpty();
        staged_.clear(); staging_ = true;
        start( 0, Limit );
    }

    void CommitModel::More()
    {
        if( loading_ || complete_ || failure_ || !repo_ || rows_.empty() ) return;
        // 매번 처음부터 다시 걷고 앞을 버린다. 읽을 양을 두 배씩 늘려 전체 비용이 길이에 비례하게 한다.
        start( Count(), qMax( limit_, Count() ) );
    }

    void CommitModel::Clear()
    {
        stop_.request_stop(); running_ = nullptr; loading_ = false; staging_ = false; staged_.clear();
        repo_.reset();          // 비운 목록은 저장소를 붙잡지 않고, 이어 읽지도 않는다
        beginResetModel(); rows_.clear(); index_.clear(); complete_ = stale_ = false; failure_.reset(); shownRepo_.clear(); endResetModel();
        emit sigReplaced();
    }

    bool CommitModel::Asked( const Repository& Repo, const LogQuery& Query ) const
    {
        return repo_ && repo_->Info().id_ == Repo.Info().id_ && same( query_, Query );
    }

    bool CommitModel::Shows( const Repository& Repo, const LogQuery& Query ) const
    {
        return !shownRepo_.isEmpty() && shownRepo_ == Repo.Info().id_ && same( shown_, Query );
    }

    void CommitModel::start( const int Skip, const int Limit )
    {
        stop_.request_stop(); stop_ = std::stop_source();
        limit_ = Limit; loading_ = true; failure_.reset();
        auto* Watcher = new QFutureWatcher<std::shared_ptr<Batch>>( this );
        running_ = Watcher;
        connect( Watcher, &QFutureWatcherBase::resultReadyAt, this, [this, Watcher]( const int At ) { if( running_ == Watcher ) take( *Watcher->resultAt( At ) ); } );
        connect( Watcher, &QFutureWatcherBase::finished, Watcher, &QObject::deleteLater );
        const auto Last = Skip ? rows_.back().log_.commit_.id_ : ObjectId();
        Watcher->setFuture( QtConcurrent::run( Pool(), [Repo = repo_, Query = query_, Reader = reader_, Keep = keep_, Skip, Limit, Last, Context = MakeContext( stop_.get_token(), std::chrono::minutes( 5 ) )]( QPromise<std::shared_ptr<Batch>>& Promise ) {
            auto Pending = std::make_shared<Batch>();
            QElapsedTimer Since; Since.start();
            int Seen = 0, Sent = 0; bool Stopped = false, Changed = false, Found = Keep.isEmpty();
            const auto flush = [&] { Pending->remote_ = Reader->remote_; Promise.addResult( std::exchange( Pending, std::make_shared<Batch>() ) ); Since.restart(); };
            const auto Result = Repo->Log( Query, [&]( const QList<LogRow>& Rows ) {
                for( const auto& Row : Rows ) {
                    if( Context.stopToken_.stop_requested() ) return !( Stopped = true );
                    if( Seen++ < Skip ) {
                        // 이어 읽는 사이에 이력이 바뀌었으면 붙일 수 없다. 화면이 처음부터 다시 읽게 한다.
                        if( Seen == Skip && Row.commit_.id_ != Last ) return !( Changed = true );
                        continue;
                    }
                    if( Row.commit_.id_ == Keep ) Found = true;
                    Pending->rows_.push_back( Reader->Take( Row ) );
                    // 고른 커밋이 아주 뒤로 밀렸으면 찾기를 그만둔다.
                    if( ++Sent >= Limit && ( Found || Sent >= Limit + 20000 ) ) return !( Stopped = true );
                }
                if( Pending->rows_.size() >= 2000 || ( !Pending->rows_.empty() && ( Sent == int( Pending->rows_.size() ) || Since.elapsed() >= 80 ) ) ) flush();
                return true;
            }, Context );
            // 새 이력이 앞서 읽은 것보다 짧으면 이어 붙일 자리까지 가지도 못한다. 그것도 바뀐 것이다.
            if( Result.HasValue() && !Stopped && Seen < Skip ) Changed = true;
            Pending->last_ = true;
            Pending->complete_ = !Stopped && !Changed && Result.HasValue();
            if( Changed ) Pending->failure_ = storage::Error{ storage::ErrorCategory::Internal, "git.changed" };
            else if( !Result.HasValue() ) Pending->failure_ = Result.Failure();
            flush();
        } ) );
    }

    void CommitModel::take( const Batch& Value )
    {
        hasRemote_ = Value.remote_;
        if( Value.failure_ && Value.failure_->code_ == "git.changed" ) { Load( repo_, query_, qMax( limit_, Count() ), chosen_ ? chosen_() : keep_ ); return; }
        auto& Target = staging_ ? staged_ : rows_;
        const int From = int( Target.size() );
        if( !Value.rows_.empty() ) {
            if( !staging_ ) beginInsertRows( {}, From, From + int( Value.rows_.size() ) - 1 );
            Target.insert( Target.end(), Value.rows_.begin(), Value.rows_.end() );
            if( !staging_ ) {
                for( int Row = From; Row < int( Target.size() ); ++Row ) index_.insert( Target[ size_t( Row ) ].log_.commit_.id_, Row );
                endInsertRows();
            }
        }
        const bool Whole = complete_;
        if( Value.last_ ) { loading_ = false; running_ = nullptr; complete_ = Value.complete_; failure_ = Value.failure_; }
        if( staging_ ) {
            const bool Kept = keep_.isEmpty() || std::any_of( Value.rows_.begin(), Value.rows_.end(), [this]( const CommitRow& Row ) { return Row.log_.commit_.id_ == keep_; } );
            // 읽지 못했고 새로 보일 것도 없으면 같은 질의의 앞선 목록만 남긴다. 다른 조건의 커밋을 새 조건 아래에 두면 엉뚱한 것을 열게 된다.
            if( Value.last_ && Value.failure_ && staged_.empty() && Count() && Shows( *repo_, query_ ) ) { staging_ = false; stale_ = true; complete_ = Whole; }
            else if( ( Kept && !staged_.empty() ) || Value.last_ ) replace();
        }
        emit sigProgress();
    }

    void CommitModel::replace()
    {
        emit sigReplacing();
        beginResetModel();
        rows_ = std::move( staged_ ); staged_.clear(); staging_ = stale_ = false; plain_ = reader_->plain_;
        shown_ = query_; shownRepo_ = repo_->Info().id_;
        if( loading_ ) complete_ = false;
        index_.clear(); index_.reserve( qsizetype( rows_.size() ) );
        for( int Row = 0; Row < Count(); ++Row ) index_.insert( rows_[ size_t( Row ) ].log_.commit_.id_, Row );
        endResetModel();
        emit sigReplaced();
    }

    int CommitModel::Find( const ObjectId& Id ) const
    {
        return Id.isEmpty() ? -1 : index_.value( Id, -1 );
    }

    int CommitModel::Lanes( const int First ) const
    {
        int Result = 1;
        for( int Row = 0; Row < qMin( First, Count() ); ++Row ) Result = qMax( Result, rows_[ size_t( Row ) ].graph_.Lanes() );
        return Result;
    }

    int CommitModel::rowCount( const QModelIndex& Parent ) const { return Parent.isValid() ? 0 : Count(); }
    int CommitModel::columnCount( const QModelIndex& Parent ) const { return Parent.isValid() ? 0 : int( columns_.size() ); }

    Cell CommitModel::cell( const CommitRow& Row, const Column Which ) const
    {
        Cell Result;
        const auto& Value = Row.log_.commit_;
        switch( Which ) {
        case Column::Flow: break;
        case Column::Title:
            Result.text_ = Subject( Value );
            if( Row.path_.isEmpty() ) for( const auto& Item : Row.log_.refs_ )
                Result.chips_.append( { Item.kind_ == RefKind::Tag ? Chip::Kind::Tag : Item.kind_ == RefKind::RemoteBranch ? Chip::Kind::Remote : Chip::Kind::Branch, Item.name_ } );
            if( !Row.log_.renamedFrom_.isEmpty() ) {
                // 같은 폴더에서 이름만 바뀌었으면 이름을, 폴더가 바뀌었으면 전체 경로를 보인다.
                const auto Folder = []( const QString& Path ) { return Path.left( Path.lastIndexOf( '/' ) + 1 ); };
                const auto Now = DisplayPath( Row.path_ );
                const auto& Old = Row.log_.renamedFrom_;
                Result.chips_ = { Chip{ Chip::Kind::Note, Folder( Old ) == Folder( Now ) ? tr( "%1에서 이름 바뀜" ).arg( Old.mid( Old.lastIndexOf( '/' ) + 1 ) ) : tr( "%1에서 이동" ).arg( Old ) } };
                Result.chipsAfter_ = true;
            }
            break;
        case Column::Author: Result.text_ = Value.author_; Result.tone_ = Token::Fg2; break;
        case Column::Date: Result.text_ = ShortDate( Value.authored_ ); Result.tone_ = Token::Fg2; break;
        // 파일 이력에서는 날짜가 첫 칸이고 버전의 이름 노릇을 한다.
        case Column::FullDate: Result.text_ = FullDate( Value.authored_ ); Result.tone_ = columns_.first() == Column::FullDate ? Token::Fg : Token::Fg2; break;
        case Column::Lines: Result.text_ = LinesText( Row.log_.stats_, Row.log_.added_, Row.log_.removed_ ); Result.tone_ = Token::Fg2; Result.right_ = true; break;
        case Column::Id: Result.text_ = ShortId( Value.id_ ); Result.tone_ = columns_.first() == Column::Id ? Token::Fg : Token::Fg2; Result.mono_ = true; break;
        }
        return Result;
    }

    QVariant CommitModel::data( const QModelIndex& Index, const int Role ) const
    {
        if( !Index.isValid() || Index.row() >= Count() ) return {};
        const auto& Row = rows_[ size_t( Index.row() ) ];
        const auto Which = At( Index );
        if( Role == CellRole ) return QVariant::fromValue( cell( Row, Which ) );
        if( Role == CommitRole ) return Row.log_.commit_.id_;
        if( Role == Qt::ToolTipRole && ( Which == Column::Date || Which == Column::Id ) ) return Which == Column::Id ? QString::fromLatin1( Row.log_.commit_.id_ ) : FullDate( Row.log_.commit_.authored_ );
        if( Role == Qt::DisplayRole || Role == Qt::AccessibleTextRole ) {
            const auto Value = cell( Row, Which );
            if( Role == Qt::DisplayRole || Value.chips_.isEmpty() ) return Value.text_;
            QStringList Parts;
            for( const auto& Item : Value.chips_ ) Parts.append( Item.text_ );
            return QString( Parts.join( QStringLiteral( ", " ) ) + QStringLiteral( ", " ) + Value.text_ );
        }
        return {};
    }

    QVariant CommitModel::headerData( const int Section, const Qt::Orientation Direction, const int Role ) const
    {
        if( Direction != Qt::Horizontal || Section < 0 || Section >= columns_.size() ) return {};
        const auto Which = columns_[ Section ];
        if( Role == Qt::TextAlignmentRole ) return int( ( Which == Column::Lines ? Qt::AlignRight : Qt::AlignLeft ) | Qt::AlignVCenter );
        if( Role != Qt::DisplayRole ) return {};
        switch( Which ) {
        case Column::Flow: return tr( "흐름" );
        case Column::Title: return tr( "제목" );
        case Column::Author: return tr( "작성자" );
        case Column::Date: case Column::FullDate: return tr( "작성한 날짜" );
        case Column::Lines: return tr( "바뀐 줄" );
        case Column::Id: return tr( "커밋" );
        }
        return {};
    }

    void CommitDelegate::paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const
    {
        if( model_->At( Index ) != CommitModel::Column::Flow ) return RowDelegate::paint( Painter, Option, Index );
        paintRow( Painter, Option );
        PaintGraph( Painter, Option.rect, model_->At( Index.row() ).graph_, look_, fm::style::themeColorsFor( list_ ), model_->Plain() );
    }

    // ---- 바뀐 파일
    QString ChangeText( const ChangeKind Kind )
    {
        switch( Kind ) {
        case ChangeKind::Added: return ChangeModel::tr( "추가" );
        case ChangeKind::Deleted: return ChangeModel::tr( "삭제" );
        case ChangeKind::Modified: return ChangeModel::tr( "수정" );
        case ChangeKind::Renamed: return ChangeModel::tr( "이름 바뀜" );
        case ChangeKind::TypeChanged: return ChangeModel::tr( "종류 바뀜" );
        case ChangeKind::Unmerged: return ChangeModel::tr( "충돌" );
        }
        return {};
    }

    QString LinesText( const LineStats Stats, const int Added, const int Removed )
    {
        // 부분 복제에서는 내용을 받지 않으려고 줄 수를 묻지 않는다. 그것을 바이너리라고 적으면 텍스트 파일을 잘못 알게 된다.
        if( Stats == LineStats::Binary ) return ChangeModel::tr( "바이너리" );
        return Stats == LineStats::Unknown || Added < 0 || Removed < 0 ? ChangeModel::tr( "세지 않음" ) : QStringLiteral( "+%1 \u2212%2" ).arg( Added ).arg( Removed );
    }

    RepoPath PathOf( const Change& Value )
    {
        return Value.newPath_.isEmpty() ? Value.oldPath_ : Value.newPath_;
    }

    void ChangeModel::Set( std::optional<QList<Change>> Changes )
    {
        beginResetModel(); known_ = Changes.has_value(); changes_ = std::move( Changes ).value_or( QList<Change>() ); endResetModel();
        emit headerDataChanged( Qt::Horizontal, 0, 0 );
    }

    int ChangeModel::Find( const RepoPath& Path ) const
    {
        for( int Row = 0; Row < Count(); ++Row ) if( PathOf( changes_[ Row ] ) == Path ) return Row;
        return -1;
    }

    QVariant ChangeModel::data( const QModelIndex& Index, const int Role ) const
    {
        if( !Index.isValid() || Index.row() >= Count() ) return {};
        const auto& Value = changes_[ Index.row() ];
        if( Role == PathRole ) return PathOf( Value );
        if( Role == Qt::ToolTipRole && Index.column() == 0 && Value.kind_ == ChangeKind::Renamed ) return tr( "%1에서 이름 바뀜" ).arg( DisplayPath( Value.oldPath_ ) );
        if( Role != CellRole && Role != Qt::DisplayRole ) return {};
        Cell Result;
        switch( Index.column() ) {
        case 0:
            Result.text_ = DisplayPath( PathOf( Value ) );
            if( Role == CellRole ) Result.icon_ = FileIcon( Result.text_ );
            break;
        case 1:
            Result.text_ = ChangeText( Value.kind_ );
            Result.tone_ = Value.kind_ == ChangeKind::Deleted ? Token::Danger : Value.kind_ == ChangeKind::Added ? Token::Ok : Token::Fg;
            break;
        case 2:
            // 서브모듈은 내용이 없으므로 줄 수도 없다.
            Result.text_ = ( Value.newMode_ ? Value.newMode_ : Value.oldMode_ ) == 0160000 ? tr( "서브모듈" ) : LinesText( Value.stats_, Value.added_, Value.removed_ );
            Result.tone_ = Token::Fg2; Result.right_ = true;
            break;
        }
        return Role == CellRole ? QVariant::fromValue( Result ) : QVariant( Result.text_ );
    }

    QVariant ChangeModel::headerData( const int Section, const Qt::Orientation Direction, const int Role ) const
    {
        if( Direction != Qt::Horizontal ) return {};
        if( Role == Qt::TextAlignmentRole ) return int( ( Section == 2 ? Qt::AlignRight : Qt::AlignLeft ) | Qt::AlignVCenter );
        if( Role != Qt::DisplayRole ) return {};
        return Section == 0 ? known_ ? tr( "바뀐 파일 %1개" ).arg( QLocale().toString( Count() ) ) : tr( "바뀐 파일" ) : Section == 1 ? tr( "상태" ) : tr( "바뀐 줄" );
    }
}
