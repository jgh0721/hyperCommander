#include "stdafx.h"
#include "remoteModel.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFileInfo>
#include <algorithm>

namespace hc::document::explorer
{
    struct RemoteModel::Station
    {
        Place                           place_;
        RemoteLink                      link_ = RemoteLink::Idle;
        bool                            used_ = false;      // 목록을 청한 적이 있다
        bool                            reached_ = false;   // 한 번이라도 목록을 받았다
        bool                            writable_ = true;
        QString                         error_;
    };

    struct RemoteModel::Node
    {
        Node*                           parent_ = nullptr;
        Station*                        station_ = nullptr;
        Kind                            kind_ = Kind::Folder;
        RemoteItem                      item_;
        Nodes                           all_;               // 정렬된 전체 자식
        std::vector< Node* >            shown_;             // 지금 줄로 보이는 자식
        std::unique_ptr< Node >         notice_;            // 읽는 중 · 실패
        bool                            open_ = false;
        bool                            loaded_ = false;
        bool                            passes_ = true;
        bool                            partial_ = false;   // 찾은 결과의 조상일 뿐이라 자식을 더 읽지 않는다
        bool                            dirty_ = false;
        bool                            armed_ = false;     // 감시가 살아 있다
        bool                            told_ = false;      // 끊긴 사이 감시가 새로 고침을 이미 알렸다
        bool                            skip_ = false;      // 다시 이어질 때 이미 읽었으므로 감시의 새로 고침은 넘긴다
        std::shared_ptr< RemoteLoad >   load_;
        std::shared_ptr< std::stop_source > watch_, stat_;
        quint64                         pass_ = 0;
        QElapsedTimer                   read_;
        qint64                          cost_ = 0;
        mutable int                     row_ = 0;

        ~Node();
    };

    struct RemoteLoad
    {
        std::stop_source                stop_;
        RemoteModel::Node*              folder_ = nullptr;
        quint64                         pass_ = 0;
        QString                         drive_;
        bool                            started_ = false;
        QElapsedTimer                   clock_;
    };

    RemoteModel::Node::~Node()
    {
        if( load_ ) { load_->stop_.request_stop(); load_->folder_ = nullptr; }
        if( watch_ ) watch_->request_stop();
        if( stat_ ) stat_->request_stop();
    }

    namespace
    {
        // 연결이 아니라 그 항목 하나의 문제인 오류.
        bool AboutItem( const QString& Code )
        {
            return Code == QLatin1String( "peer.scope" ) || Code == QLatin1String( "limit" ) || Code == QLatin1String( "cancel" )
                || Code == QLatin1String( "name.invalid" ) || Code == QLatin1String( "admin.required" )
                || Code.startsWith( QLatin1String( "file." ) ) || Code.startsWith( QLatin1String( "permission." ) )
                || Code.startsWith( QLatin1String( "win32:" ) ) || Code.startsWith( QLatin1String( "save." ) );
        }

        bool Before( const RemoteItem& A, const RemoteItem& B )
        {
            if( A.folder_ != B.folder_ ) return A.folder_;
            if( A.order_ && B.order_ )
                if( const int Order = A.order_->compare( *B.order_ ) ) return Order < 0;
            return A.name_ < B.name_;
        }
    }

    QString RemoteName( const QString& Uri )
    {
        const auto Last = Uri.section( '/', -1, -1, QString::SectionSkipEmpty );
        return QString::fromUtf8( QByteArray::fromPercentEncoding( Last.toLatin1() ) );
    }

    QString RemoteRootOf( const QString& Uri )
    {
        return Uri.startsWith( QLatin1String( "hc://" ) ) || Uri.startsWith( QLatin1String( "sftp://" ) ) ? Uri.section( '/', 0, 2 ) + '/' : QString();
    }

    void RemoteSource::Find( QObject* Owner, const QString&, const QString&, const RemoteOptions&, std::stop_token Stop,
                             std::function< void( RemoteFindPage ) > Receive )
    {
        QMetaObject::invokeMethod( Owner, [ Stop, Receive = std::move( Receive ) ] {
            RemoteFindPage Page; Page.end_ = true; Page.error_ = QStringLiteral( "permission.unsupported" );
            if( !Stop.stop_requested() ) Receive( std::move( Page ) );
        }, Qt::QueuedConnection );
    }

    void RemoteSource::Ancestors( QObject* Owner, const QString&, std::stop_token Stop, std::function< void( std::vector< RemoteAncestor >, QString ) > Receive )
    {
        QMetaObject::invokeMethod( Owner, [ Stop, Receive = std::move( Receive ) ] {
            if( !Stop.stop_requested() ) Receive( {}, QStringLiteral( "permission.unsupported" ) );
        }, Qt::QueuedConnection );
    }

    namespace
    {
        void refuse( QObject* Owner, RemoteSource::Changed Receive )
        {
            QMetaObject::invokeMethod( Owner, [ Receive = std::move( Receive ) ] { Receive( QStringLiteral( "permission.unsupported" ), {} ); }, Qt::QueuedConnection );
        }
    }

    void RemoteSource::Create( QObject* Owner, const QString&, const QString&, bool, Changed Receive ) { refuse( Owner, std::move( Receive ) ); }
    void RemoteSource::Rename( QObject* Owner, const RemoteItem&, const QString&, Changed Receive ) { refuse( Owner, std::move( Receive ) ); }
    void RemoteSource::Remove( QObject* Owner, const RemoteItem&, Changed Receive ) { refuse( Owner, std::move( Receive ) ); }

    // ================================================================================================ 수명과 자리

    RemoteModel::RemoteModel( QObject* Parent )
        : QAbstractItemModel( Parent ), places_( std::make_unique< Node >() ), empty_( std::make_unique< Node >() )
    {
        places_->loaded_ = places_->open_ = true;
        top_ = places_.get();
        findDelay_.setSingleShot( true );
        findDelay_.setInterval( 250 );
        connect( &findDelay_, &QTimer::timeout, this, &RemoteModel::startFind );
        poll_.setInterval( 1000 );
        connect( &poll_, &QTimer::timeout, this, &RemoteModel::poll );
        settle_.setSingleShot( true );
        connect( &settle_, &QTimer::timeout, this, &RemoteModel::watch );
    }

    RemoteModel::~RemoteModel()
    {
        if( finding_ ) finding_->request_stop();
    }

    void RemoteModel::SetPlaces( const QList< Place >& Places )
    {
        auto& All = places_->all_;
        const auto Wanted = [ & ]( const QString& Root ) { return std::ranges::any_of( Places, [ & ]( const Place& Each ) { return Each.root_ == Root; } ); };
        erase( *places_, [ & ]( const Node& Item ) { return !Wanted( Item.item_.uri_ ); } );
        std::erase_if( stations_, [ & ]( const auto& Each ) { return !Wanted( Each->place_.root_ ); } );
        Nodes Next;
        for( const auto& Each : Places ) {
            const auto Old = std::ranges::find_if( All, [ & ]( const auto& Item ) { return Item && Item->item_.uri_ == Each.root_; } );
            if( Old != All.end() ) {
                const bool Renamed = ( *Old )->item_.name_ != Each.name_;
                ( *Old )->item_.name_ = Each.name_;
                auto Source = ( *Old )->station_->place_.source_;
                ( *Old )->station_->place_ = Each;
                // 이미 쓰는 연결은 그대로 둔다.
                if( ( *Old )->station_->used_ && Source ) ( *Old )->station_->place_.source_ = Source;
                Next.push_back( std::move( *Old ) );
                if( Renamed && visible( Next.back().get() ) ) { const auto Index = indexOf( Next.back().get() ); emit dataChanged( Index, Index ); }
                continue;
            }
            auto Where = std::make_shared< Station >();
            Where->place_ = Each;
            stations_.push_back( Where );
            auto Item = std::make_unique< Node >();
            Item->parent_ = places_.get(); Item->station_ = Where.get(); Item->kind_ = Kind::Place;
            Item->item_.name_ = Each.name_; Item->item_.uri_ = Each.root_; Item->item_.folder_ = true;
            Next.push_back( std::move( Item ) );
        }
        All = std::move( Next );
        refreshAll();
    }

    void RemoteModel::SetSource( const QString& Root, std::shared_ptr< RemoteSource > Source )
    {
        for( const auto& Each : stations_ ) {
            if( !Each || Each->place_.root_ != Root || !Source ) continue;
            Each->place_.source_ = Source;
            if( Each->link_ == RemoteLink::Failed || Each->link_ == RemoteLink::Retrying ) Retry( Root );
            return;
        }
    }

    bool RemoteModel::HasPlace( const QString& Uri ) const
    {
        return std::ranges::any_of( places_->all_, [ & ]( const auto& Each ) { return inside( Uri, Each->item_.uri_, Each->station_->place_.peer_ ); } );
    }

    QString RemoteModel::Root() const
    {
        return root_ ? root_->item_.uri_ : QString();
    }

    void RemoteModel::SetRoot( const QString& Uri, const Place& Base )
    {
        if( Uri == Root() ) return;
        if( !matcher_.IsEmpty() ) SetFilter( {}, {} );
        if( !root_ ) placesOpen_ = Expanded();
        // 맨 위 줄을 비우고 다른 뿌리의 줄로 채운다. 모델 리셋은 로컬 트리의 펼침까지 지운다.
        show( *top_, {} );
        retire( *top_ );
        top_ = empty_.get();
        reveal_.clear();
        restore_.clear();
        root_.reset();
        base_.reset();
        if( Uri.isEmpty() ) {
            top_ = places_.get();
            places_->open_ = true;
            refreshAll();
            RestoreExpanded( placesOpen_ );
            return;
        }
        base_ = std::make_shared< Station >();
        base_->place_ = Base;
        // 같은 PC 가 자리로 이미 연결되어 있으면 그 상태에서 시작한다.
        for( const auto& Each : stations_ )
            if( Each->place_.root_ == Base.root_ ) { base_->link_ = Each->link_; base_->writable_ = Each->writable_; }
        root_ = std::make_unique< Node >();
        root_->station_ = base_.get();
        root_->item_.uri_ = Uri; root_->item_.folder_ = true;
        root_->item_.name_ = RemoteName( Uri );
        root_->open_ = true;
        top_ = root_.get();
        activate( *root_ );
    }

    void RemoteModel::SetOptions( const Options& Value )
    {
        if( options_ == Value ) return;
        const bool Search = options_.hidden_ != Value.hidden_ || options_.excluded_ != Value.excluded_;
        options_ = Value;
        refreshAll();
        if( Search && !matcher_.IsEmpty() && found_ ) { const auto Text = matcher_.Text(); SetFilter( {}, scope_ ); SetFilter( Text, scope_ ); }
    }

    void RemoteModel::SetShown( bool Shown )
    {
        if( shown_ == Shown ) return;
        shown_ = Shown;
        if( !Shown ) {
            poll_.stop();
            each( *top_, [ this ]( Node& Item ) { unwatch( Item ); } );
            return;
        }
        // 숨은 동안 놓친 변경을 한 번 읽는다.
        each( *top_, [ this ]( Node& Item ) { if( Item.open_ && visible( &Item ) && Item.kind_ != Kind::File ) load( Item ); } );
        if( root_ && !root_->loaded_ ) load( *root_ );
        poll();
    }

    void RemoteModel::SetActive( bool Active )
    {
        active_ = Active;
        if( Active ) later();
    }

    // ================================================================================================ 인덱스

    RemoteModel::Node* RemoteModel::nodeOf( const QModelIndex& Index ) const
    {
        return Index.isValid() && Index.model() == this ? static_cast< Node* >( Index.internalPointer() ) : nullptr;
    }

    QModelIndex RemoteModel::indexOf( const Node* Item ) const
    {
        if( !Item || Item == top_ ) return {};
        const Node* Above = Item->parent_ == found_.get() && found_ ? found_->parent_ : Item->parent_;
        if( !Above ) return {};
        return rowOf( *Above, *Item ) < 0 ? QModelIndex() : createIndex( Item->row_, 0, Item );
    }

    int RemoteModel::rowOf( const Node& Above, const Node& Item )
    {
        // 줄 번호는 마지막으로 본 값을 먼저 확인한다. 큰 폴더에서 매번 처음부터 찾지 않는다.
        const auto& Rows = Above.shown_;
        if( Item.row_ >= 0 && Item.row_ < int( Rows.size() ) && Rows[ Item.row_ ] == &Item ) return Item.row_;
        const auto At = std::ranges::find( Rows, &Item );
        return Item.row_ = At == Rows.end() ? -1 : int( At - Rows.begin() );
    }

    bool RemoteModel::visible( const Node* Item ) const
    {
        while( Item && Item != top_ ) {
            const Node* Above = found_ && Item->parent_ == found_.get() ? found_->parent_ : Item->parent_;
            if( !Above || rowOf( *Above, *Item ) < 0 ) return false;
            Item = Above;
        }
        return Item != nullptr;
    }

    QModelIndex RemoteModel::index( int Row, int Column, const QModelIndex& Parent ) const
    {
        const Node* Above = Parent.isValid() ? nodeOf( Parent ) : top_;
        if( !Above || Row < 0 || Column != 0 || Row >= int( Above->shown_.size() ) ) return {};
        auto* Item = Above->shown_[ Row ];
        Item->row_ = Row;
        return createIndex( Row, 0, Item );
    }

    QModelIndex RemoteModel::parent( const QModelIndex& Index ) const
    {
        const auto* Item = nodeOf( Index );
        if( !Item ) return {};
        return indexOf( found_ && Item->parent_ == found_.get() ? found_->parent_ : Item->parent_ );
    }

    int RemoteModel::rowCount( const QModelIndex& Parent ) const
    {
        if( Parent.column() > 0 ) return 0;
        const Node* Above = Parent.isValid() ? nodeOf( Parent ) : top_;
        return Above ? int( Above->shown_.size() ) : 0;
    }

    bool RemoteModel::hasChildren( const QModelIndex& Parent ) const
    {
        const Node* Above = Parent.isValid() ? nodeOf( Parent ) : top_;
        if( !Above ) return false;
        return !Above->shown_.empty() || ( Above != top_ && Above->item_.folder_ && !Above->loaded_ && !Above->partial_ );
    }

    QVariant RemoteModel::data( const QModelIndex& Index, int Role ) const
    {
        const auto* Item = nodeOf( Index );
        if( !Item ) return {};
        switch( Role ) {
        case Qt::DisplayRole:
        case Qt::EditRole:
        case QFileSystemModel::FileNameRole:
            if( Item->kind_ == Kind::Loading ) return tr( "읽는 중…" );
            if( Item->kind_ == Kind::Failure ) return explain_ ? explain_( Item->parent_->item_.uri_, Item->item_.name_, Item->item_.link_ ) : Item->item_.name_;
            return Item->item_.name_;
        case Qt::ToolTipRole:
            if( const auto At = remote::Parse( Item->item_.uri_ ); At && Item->kind_ != Kind::Draft )
                return remote::Display( *At, Item->station_->place_.name_, Item->station_->place_.charset_, true );
            return {};
        case Qt::DecorationRole: {
            if( Item->kind_ == Kind::Loading || Item->kind_ == Kind::Failure || !icon_ ) return {};
            const bool Drive = Item->parent_ && Item->parent_->kind_ == Kind::Place && Item->item_.name_.endsWith( ':' );
            const auto Suffix = Drive ? QStringLiteral( ":" ) : Item->item_.folder_ ? QString() : QFileInfo( Item->item_.name_ ).suffix().toLower();
            return IconFor( Item->kind_ == Kind::Draft ? Item->item_.folder_ ? Kind::Folder : Kind::File : Item->kind_, Suffix, Item->station_->place_.peer_ );
        }
        case UriRole:
        case QFileSystemModel::FilePathRole:
            return Item->item_.uri_;
        case KindRole:
            return int( Item->kind_ );
        default:
            return {};
        }
    }

    QIcon RemoteModel::IconFor( Kind Type, const QString& Suffix, bool Peer ) const
    {
        if( !icon_ ) return {};
        const auto Key = QString::number( int( Type ) ) + ( Peer ? '+' : '-' ) + Suffix;
        auto Found = icons_.constFind( Key );
        if( Found == icons_.cend() ) Found = icons_.insert( Key, icon_( Type, Suffix, Peer ) );
        return *Found;
    }

    Qt::ItemFlags RemoteModel::flags( const QModelIndex& Index ) const
    {
        const auto* Item = nodeOf( Index );
        if( !Item ) return Qt::NoItemFlags;
        if( Item->kind_ == Kind::Loading || Item->kind_ == Kind::Failure ) return Qt::ItemIsEnabled | Qt::ItemNeverHasChildren;
        Qt::ItemFlags Result = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
        if( !Item->item_.folder_ ) Result |= Qt::ItemNeverHasChildren;
        return Result;
    }

    RemoteModel::Kind RemoteModel::KindOf( const QModelIndex& Index ) const
    {
        const auto* Item = nodeOf( Index );
        return Item ? Item->kind_ : Kind::Loading;
    }

    QString RemoteModel::Uri( const QModelIndex& Index ) const
    {
        const auto* Item = nodeOf( Index );
        return Item ? Item->item_.uri_ : QString();
    }

    const RemoteItem* RemoteModel::Item( const QModelIndex& Index ) const
    {
        const auto* Found = nodeOf( Index );
        return Found ? &Found->item_ : nullptr;
    }

    bool RemoteModel::IsFolder( const QModelIndex& Index ) const
    {
        const auto* Found = nodeOf( Index );
        return Found && Found->item_.folder_;
    }

    bool RemoteModel::IsOpen( const QModelIndex& Index ) const
    {
        const auto* Found = nodeOf( Index );
        return Found && Found->open_;
    }

    bool RemoteModel::IsMatch( const QModelIndex& Index ) const
    {
        const auto* Found = nodeOf( Index );
        return Found && !matcher_.IsEmpty() && ( Found->kind_ == Kind::Folder || Found->kind_ == Kind::File ) && Found->item_.uri_ != scope_
            && !inside( scope_, Found->item_.uri_, Found->station_->place_.peer_ ) && matcher_.Matches( Found->item_.name_ );
    }

    bool RemoteModel::inside( const QString& Uri, const QString& Folder, bool Peer )
    {
        if( Uri.isEmpty() || Folder.isEmpty() ) return false;
        const auto Case = Peer ? Qt::CaseInsensitive : Qt::CaseSensitive;
        if( !Uri.startsWith( Folder, Case ) ) return false;
        return Uri.size() == Folder.size() || Folder.endsWith( '/' ) || Uri.at( Folder.size() ) == '/';
    }

    RemoteModel::Node* RemoteModel::locate( const QString& Uri, bool Exact ) const
    {
        Node* At = top_;
        if( At == root_.get() && root_ ) {
            if( !inside( Uri, root_->item_.uri_, base_->place_.peer_ ) ) return nullptr;
            if( Uri.size() == root_->item_.uri_.size() ) return At;
        }
        for( ;; ) {
            Node* Next = nullptr;
            const auto Try = [ & ]( const Nodes& All ) {
                for( const auto& Each : All )
                    if( inside( Uri, Each->item_.uri_, Each->station_->place_.peer_ ) ) { Next = Each.get(); break; }
            };
            if( found_ && found_->parent_ == At ) Try( found_->all_ );
            if( !Next ) Try( At->all_ );
            if( !Next ) break;
            At = Next;
            if( At->item_.uri_.size() == Uri.size() ) return At;
        }
        return Exact || At == places_.get() ? nullptr : At;
    }

    QModelIndex RemoteModel::Find( const QString& Uri ) const
    {
        const auto* Item = locate( Uri, true );
        return Item && visible( Item ) ? indexOf( Item ) : QModelIndex();
    }

    void RemoteModel::each( Node& Folder, const std::function< void( Node& ) >& Visit )
    {
        Visit( Folder );
        for( auto& Item : Folder.all_ ) each( *Item, Visit );
        if( found_ && found_->parent_ == &Folder ) for( auto& Item : found_->all_ ) each( *Item, Visit );
    }

    // ================================================================================================ 줄 맞추기

    bool RemoteModel::accepts( const Node& Item ) const
    {
        // 연결이 없는 것은 자리들을 담은 맨 위 묶음이다.
        if( Item.kind_ == Kind::Place || !Item.station_ ) return true;
        const auto& Name = Item.item_.name_;
        if( !options_.hidden_ ) {
            // FILE_ATTRIBUTE_HIDDEN · SYSTEM. 드라이브 줄은 이 속성을 갖고 와도 보인다.
            const bool Drive = Item.parent_ && Item.parent_->kind_ == Kind::Place;
            if( !Drive && ( Item.item_.attributes_ & 0x6 ) ) return false;
            if( options_.excluded_.contains( Name, Qt::CaseInsensitive ) ) return false;
        }
        if( Item.item_.folder_ || options_.allFiles_ || options_.suffixes_.isEmpty() ) return true;
        const auto Suffix = QFileInfo( Name ).suffix().toLower();
        // 서버의 문서에는 확장자가 없는 것이 많다(Makefile, hosts).
        return Suffix.isEmpty() ? !Item.station_->place_.peer_ : options_.suffixes_.contains( Suffix );
    }

    bool RemoteModel::matches( const Node& Item ) const
    {
        return ( Item.kind_ == Kind::Folder || Item.kind_ == Kind::File ) && matcher_.Matches( Item.item_.name_ );
    }

    void RemoteModel::show( Node& Folder, const std::vector< Node* >& Wanted )
    {
        auto& Rows = Folder.shown_;
        if( Rows == Wanted ) return;
        if( !visible( &Folder ) ) { Rows = Wanted; return; }
        // 뷰는 지운 줄의 펼침을 잊는다. 모델도 함께 잊고, 되살릴 것은 부른 쪽이 기억한다.
        const std::function< void( Node& ) > Forget = [ & ]( Node& Item ) {
            Item.open_ = false;
            for( auto& Child : Item.all_ ) if( Child->item_.folder_ ) Forget( *Child );
        };
        const QModelIndex Above = indexOf( &Folder );
        const QSet< const Node* > Keep( Wanted.begin(), Wanted.end() );
        for( int Last = int( Rows.size() ) - 1; Last >= 0; ) {
            if( Keep.contains( Rows[ Last ] ) ) { --Last; continue; }
            int First = Last;
            while( First > 0 && !Keep.contains( Rows[ First - 1 ] ) ) --First;
            const std::vector< Node* > Dropped( Rows.begin() + First, Rows.begin() + Last + 1 );
            beginRemoveRows( Above, First, Last );
            Rows.erase( Rows.begin() + First, Rows.begin() + Last + 1 );
            endRemoveRows();
            for( auto* Item : Dropped ) { retire( *Item ); Forget( *Item ); }
            Last = First - 1;
        }
        QSet< const Node* > Present( Rows.begin(), Rows.end() );
        for( int Row = 0; Row < int( Wanted.size() ); ) {
            if( Row < int( Rows.size() ) && Rows[ Row ] == Wanted[ Row ] ) { ++Row; continue; }
            if( Present.contains( Wanted[ Row ] ) ) {
                // 이름이 바뀌어 자리가 달라진 줄.
                const int Old = int( std::ranges::find( Rows, Wanted[ Row ] ) - Rows.begin() );
                beginRemoveRows( Above, Old, Old );
                Rows.erase( Rows.begin() + Old );
                endRemoveRows();
                Present.remove( Wanted[ Row ] );
            }
            int End = Row + 1;
            while( End < int( Wanted.size() ) && !Present.contains( Wanted[ End ] ) ) ++End;
            beginInsertRows( Above, Row, End - 1 );
            Rows.insert( Rows.begin() + Row, Wanted.begin() + Row, Wanted.begin() + End );
            endInsertRows();
            Row = End;
        }
    }

    void RemoteModel::refresh( Node& Folder )
    {
        std::vector< Node* > Wanted;
        const bool Anchor = found_ && found_->parent_ == &Folder;
        const auto& All = Anchor ? found_->all_ : Folder.all_;
        Wanted.reserve( All.size() + 1 );
        const bool Draft = draft_ && draft_->parent_ == &Folder;
        if( Draft && draft_->item_.folder_ ) Wanted.push_back( draft_.get() );
        bool Placed = !Draft || draft_->item_.folder_;
        for( const auto& Item : All ) {
            if( !Placed && !Item->item_.folder_ ) { Wanted.push_back( draft_.get() ); Placed = true; }
            if( Anchor || Item->passes_ ) Wanted.push_back( Item.get() );
        }
        if( !Placed ) Wanted.push_back( draft_.get() );
        if( Folder.notice_ && !Anchor ) Wanted.push_back( Folder.notice_.get() );
        show( Folder, Wanted );
    }

    void RemoteModel::refreshAll()
    {
        const bool Filtering = !matcher_.IsEmpty();
        int Count = 0;
        // 줄 하나의 통과 여부는 자손까지 본 뒤에 정해진다.
        const std::function< bool( Node&, bool, bool ) > Mark = [ & ]( Node& Item, bool Within, bool Parent ) {
            const bool Peer = Item.station_ && Item.station_->place_.peer_;
            bool Own = false, Sub = false;
            const bool Chain = Filtering && !scope_.isEmpty() && ( &Item == places_.get() || inside( scope_, Item.item_.uri_, Peer ) );
            const bool Scope = Chain && Item.item_.uri_.size() == scope_.size();
            if( Filtering && Within ) { Own = accepts( Item ) && matches( Item ); if( Own ) ++Count; }
            for( auto& Child : Item.all_ ) Sub |= Mark( *Child, Within || Scope, Parent || Own );
            Item.passes_ = !Filtering ? accepts( Item ) : Chain || ( Within && accepts( Item ) && ( Parent || Own || Sub ) );
            return Within && Item.passes_ && ( Own || Sub );
        };
        Mark( *top_, false, false );
        top_->passes_ = true;
        const std::function< void( Node& ) > Apply = [ & ]( Node& Item ) {
            for( auto& Child : Item.all_ ) if( Child->item_.folder_ ) Apply( *Child );
            refresh( Item );
        };
        Apply( *top_ );
        if( !Filtering || !local_ ) return;
        matches_ = Count;
        // 맞는 항목이 든, 이미 읽은 폴더만 펼친다. 읽지 않은 폴더는 건드리지 않는다.
        const std::function< void( Node& ) > Expand = [ & ]( Node& Item ) {
            for( auto& Child : Item.all_ ) {
                if( !Child->item_.folder_ || !Child->passes_ || !Child->loaded_ || Child->shown_.empty() ) continue;
                if( !Child->open_ ) emit ExpandRequested( indexOf( Child.get() ) );
                Expand( *Child );
            }
        };
        Expand( *top_ );
        emit FilterProgress( matches_, 0, false, 0 );
    }

    void RemoteModel::notice( Node& Folder, std::optional< Kind > Type, const QString& Code )
    {
        if( !Type ) {
            if( !Folder.notice_ ) return;
            const auto Old = std::move( Folder.notice_ );
            refresh( Folder );
            return;
        }
        if( Folder.notice_ && Folder.notice_->kind_ == *Type && Folder.notice_->item_.name_ == Code ) return;
        auto Next = std::make_unique< Node >();
        Next->parent_ = &Folder; Next->station_ = Folder.station_; Next->kind_ = *Type;
        Next->item_.name_ = Code; Next->item_.link_ = Folder.kind_ == Kind::Place || &Folder == root_.get();
        const auto Old = std::exchange( Folder.notice_, std::move( Next ) );
        refresh( Folder );
    }

    void RemoteModel::erase( Node& Folder, const std::function< bool( const Node& ) >& Drop )
    {
        std::vector< Node* > Kept;
        QSet< const Node* > Gone;
        for( const auto& Item : Folder.all_ ) if( Drop( *Item ) ) Gone.insert( Item.get() );
        if( Gone.isEmpty() ) return;
        if( found_ ) {
            // 찾은 결과가 매달린 줄이 사라지면 결과도 함께 걷는다.
            for( Node* At = found_->parent_; At; At = At->parent_ ) if( Gone.contains( At ) ) { endFind(); break; }
        }
        if( draft_ ) for( Node* At = draft_->parent_; At; At = At->parent_ ) if( Gone.contains( At ) ) { EndDraft(); break; }
        for( auto* Item : Folder.shown_ ) if( !Gone.contains( Item ) ) Kept.push_back( Item );
        show( Folder, Kept );
        for( const auto& Item : Folder.all_ ) if( Gone.contains( Item.get() ) ) retire( *Item );
        std::erase_if( Folder.all_, [ & ]( const auto& Item ) { return Gone.contains( Item.get() ); } );
        later();
    }

    void RemoteModel::cancel( Node& Folder )
    {
        if( !Folder.load_ ) return;
        const auto Load = std::exchange( Folder.load_, nullptr );
        Load->stop_.request_stop();
        Load->folder_ = nullptr;
        if( !Load->started_ ) queue_.removeOne( Load );
        else if( --running_[ Load->drive_ ] <= 0 ) running_.remove( Load->drive_ );
        later();
    }

    void RemoteModel::retire( Node& Folder )
    {
        cancel( Folder );
        unwatch( Folder );
        for( auto& Item : Folder.all_ ) if( Item->item_.folder_ ) retire( *Item );
    }

    void RemoteModel::later()
    {
        if( !settle_.isActive() ) settle_.start( 200 );
    }

    // ================================================================================================ 읽기

    void RemoteModel::Open( const QModelIndex& Index )
    {
        auto* Item = nodeOf( Index );
        if( !Item || !Item->item_.folder_ || Item->open_ ) return;
        Item->open_ = true;
        activate( *Item );
        continueReveal();
    }

    void RemoteModel::Close( const QModelIndex& Index )
    {
        auto* Item = nodeOf( Index );
        if( !Item ) return;
        Item->open_ = false;
        deactivate( *Item );
        if( !reveal_.isEmpty() && inside( reveal_, Item->item_.uri_, Item->station_->place_.peer_ ) ) reveal_.clear();
    }

    void RemoteModel::activate( Node& Folder )
    {
        if( Folder.kind_ == Kind::File || !Folder.item_.folder_ ) return;
        // 찾은 결과가 대신 보이는 폴더는 읽지 않는다. 맞는 경로만 받는다.
        if( !Folder.partial_ && !Folder.armed_ && !( found_ && found_->parent_ == &Folder ) ) load( Folder );
        for( auto& Child : Folder.all_ ) if( Child->open_ ) activate( *Child );
        later();
    }

    void RemoteModel::deactivate( Node& Folder )
    {
        if( Folder.load_ ) {
            cancel( Folder );
            // 읽다 만 목록은 전체가 아니므로 버린다.
            if( !Folder.loaded_ ) {
                notice( Folder, {} );
                erase( Folder, []( const Node& ) { return true; } );
                if( Folder.station_->link_ == RemoteLink::Connecting ) setLink( *Folder.station_, RemoteLink::Idle );
            }
        }
        if( Folder.notice_ && Folder.notice_->kind_ == Kind::Failure ) notice( Folder, {} );
        unwatch( Folder );
        for( auto& Child : Folder.all_ ) if( Child->item_.folder_ ) deactivate( *Child );
    }

    void RemoteModel::load( Node& Folder )
    {
        if( !Folder.station_ || !Folder.station_->place_.source_ || Folder.partial_ ) return;
        Folder.dirty_ = false;
        if( !shown_ ) { Folder.dirty_ = true; return; }
        if( Folder.load_ ) { Folder.dirty_ = Folder.load_->started_; return; }
        auto& Where = *Folder.station_;
        Where.used_ = true;
        if( Where.link_ == RemoteLink::Idle || Where.link_ == RemoteLink::Failed ) setLink( Where, RemoteLink::Connecting );
        auto Load = std::make_shared< RemoteLoad >();
        Load->folder_ = &Folder;
        Load->pass_ = ++pass_;
        Load->drive_ = Folder.item_.uri_.section( '/', 0, 3 );
        Folder.load_ = Load;
        queue_.append( Load );
        if( !Folder.loaded_ ) notice( Folder, Kind::Loading );
        if( !poll_.isActive() ) poll_.start();
        pump();
    }

    void RemoteModel::pump()
    {
        for( int At = 0; At < queue_.size(); ) {
            const auto Load = queue_[ At ];
            if( running_.value( Load->drive_ ) >= LoadsPerDrive ) { ++At; continue; }
            queue_.removeAt( At );
            ++running_[ Load->drive_ ];
            Load->started_ = true;
            Load->clock_.start();
            Load->folder_->station_->place_.source_->List( this, Load->folder_->item_.uri_, Load->stop_.get_token(),
                [ this, Load ]( RemotePage Page ) { receive( Load, std::move( Page ) ); } );
        }
    }

    void RemoteModel::receive( const std::shared_ptr< RemoteLoad >& Load, RemotePage Page )
    {
        if( !Load->folder_ || Load->stop_.stop_requested() ) return;
        auto& Folder = *Load->folder_;
        auto& Where = *Folder.station_;
        const auto Finish = [ & ] {
            Folder.load_.reset();
            Load->folder_ = nullptr;
            if( --running_[ Load->drive_ ] <= 0 ) running_.remove( Load->drive_ );
        };
        if( !Page.error_.isEmpty() ) {
            Finish();
            const bool Item = AboutItem( Page.error_ );
            if( Item ) {
                if( Where.link_ != RemoteLink::Ready ) setLink( Where, RemoteLink::Ready );
                if( !Folder.loaded_ || Page.error_ == QLatin1String( "peer.scope" ) ) {
                    erase( Folder, []( const Node& ) { return true; } );
                    Folder.loaded_ = false;
                }
                notice( Folder, Kind::Failure, Page.error_ );
            } else {
                Folder.dirty_ = true;
                Where.error_ = Page.error_;
                if( Where.reached_ ) {
                    // 이미 보던 PC 는 내용을 남기고 다시 붙기를 기다린다. 중개자가 멈췄는지는 곧 상태로 안다.
                    if( !Folder.loaded_ ) notice( Folder, Kind::Loading );
                    if( Where.link_ != RemoteLink::Failed ) setLink( Where, RemoteLink::Retrying );
                    poll();
                } else {
                    if( !Folder.loaded_ ) erase( Folder, []( const Node& ) { return true; } );
                    setLink( Where, RemoteLink::Failed );
                    notice( Folder, Kind::Failure, Page.error_ );
                    if( !reveal_.isEmpty() && inside( reveal_, Where.place_.root_, Where.place_.peer_ ) ) reveal_.clear();
                }
            }
            pump();
            continueReveal();
            return;
        }
        const bool First = !std::exchange( Where.reached_, true );
        if( Where.link_ != RemoteLink::Ready ) setLink( Where, RemoteLink::Ready );
        else if( First ) askWritable( Where );
        const bool End = Page.end_;
        merge( Folder, std::move( Page.items_ ), Load->pass_ );
        if( End ) {
            const auto Pass = Load->pass_;
            Folder.cost_ = Load->clock_.elapsed();
            Folder.read_.start();
            Finish();
            Folder.loaded_ = true;
            erase( Folder, [ Pass ]( const Node& Item ) { return Item.pass_ != Pass; } );
            notice( Folder, {} );
            later();
            // 빈 폴더로 드러나면 화살표가 사라져야 한다.
            if( Folder.shown_.empty() && visible( &Folder ) && &Folder != top_ ) { const auto Index = indexOf( &Folder ); emit dataChanged( Index, Index ); }
            pump();
        }
        if( matcher_.IsEmpty() ) restore( Folder );
        continueReveal();
    }

    void RemoteModel::merge( Node& Folder, std::vector< RemoteItem > Items, quint64 Pass )
    {
        QHash< QString, Node* > Known;
        if( !Folder.all_.empty() ) {
            Known.reserve( qsizetype( Folder.all_.size() ) );
            for( const auto& Item : Folder.all_ ) Known.insert( Item->item_.uri_, Item.get() );
        }
        // 목록을 읽는 사이에 온 한 줄짜리 확인도 그 목록의 일부로 친다.
        if( !Pass && Folder.load_ ) Pass = Folder.load_->pass_;
        const auto Old = Folder.all_.size();
        QSet< const Node* > Replaced;
        for( auto& Item : Items ) {
            if( auto* Same = Known.value( Item.uri_ ) ) {
                if( Same->item_.folder_ == Item.folder_ && Same->item_.name_ == Item.name_ ) {
                    Same->item_ = std::move( Item );
                    if( Pass ) Same->pass_ = Pass;
                    continue;
                }
                Replaced.insert( Same );
            }
            auto Next = std::make_unique< Node >();
            Next->parent_ = &Folder; Next->station_ = Folder.station_;
            Next->kind_ = Item.folder_ ? Kind::Folder : Kind::File;
            Next->item_ = std::move( Item );
            Next->pass_ = Pass;
            Folder.all_.push_back( std::move( Next ) );
        }
        if( !Replaced.isEmpty() ) {
            const auto Added = Folder.all_.size() - Old;
            erase( Folder, [ & ]( const Node& Item ) { return Replaced.contains( &Item ); } );
            std::sort( Folder.all_.end() - Added, Folder.all_.end(), []( const auto& A, const auto& B ) { return Before( A->item_, B->item_ ); } );
            std::inplace_merge( Folder.all_.begin(), Folder.all_.end() - Added, Folder.all_.end(), []( const auto& A, const auto& B ) { return Before( A->item_, B->item_ ); } );
        } else if( Folder.all_.size() > Old && Folder.kind_ != Kind::Place ) {
            std::sort( Folder.all_.begin() + Old, Folder.all_.end(), []( const auto& A, const auto& B ) { return Before( A->item_, B->item_ ); } );
            std::inplace_merge( Folder.all_.begin(), Folder.all_.begin() + Old, Folder.all_.end(), []( const auto& A, const auto& B ) { return Before( A->item_, B->item_ ); } );
        }
        bool Found = false;
        if( found_ ) for( const Node* Item = &Folder; Item; Item = Item->parent_ ) if( Item == found_.get() ) { Found = true; break; }
        if( matcher_.IsEmpty() || Found ) {
            // 이름이 맞은 폴더의 아래는 통째로 보인다.
            for( auto& Item : Folder.all_ ) Item->passes_ = accepts( *Item );
            refresh( Folder );
        } else refreshAll();
    }

    void RemoteModel::Reload( const QString& Folder )
    {
        if( auto* Item = locate( Folder, true ); Item && Item->item_.folder_ && ( Item->open_ || Item == top_ ) ) load( *Item );
    }

    void RemoteModel::ReloadAll()
    {
        each( *top_, [ this ]( Node& Item ) { if( Item.item_.folder_ && Item.open_ && visible( &Item ) ) load( Item ); } );
        if( found_ && !scope_.isEmpty() ) findDelay_.start( 1 );
    }

    void RemoteModel::Retry( const QModelIndex& Index )
    {
        if( const auto* Item = nodeOf( Index ) ) Retry( Item->kind_ == Kind::Failure ? Item->parent_->item_.uri_ : Item->item_.uri_ );
    }

    void RemoteModel::Retry( const QString& Uri )
    {
        auto* Item = locate( Uri, false );
        if( !Item || !Item->station_ ) return;
        auto& Where = *Item->station_;
        if( Where.link_ == RemoteLink::Failed || Where.link_ == RemoteLink::Retrying ) {
            Where.place_.source_->Retry();
            setLink( Where, Where.reached_ ? RemoteLink::Retrying : RemoteLink::Connecting );
        }
        // 실패한 폴더와 끊긴 동안 읽지 못한 폴더를 다시 읽는다.
        each( *top_, [ & ]( Node& Each ) {
            if( Each.station_ == &Where && Each.open_ && visible( &Each ) && !Each.armed_ ) load( Each );
        } );
    }

    // ================================================================================================ 감시와 연결 상태

    void RemoteModel::unwatch( Node& Folder )
    {
        if( Folder.watch_ ) { Folder.watch_->request_stop(); Folder.watch_.reset(); --watched_; }
        if( Folder.stat_ ) { Folder.stat_->request_stop(); Folder.stat_.reset(); }
        Folder.armed_ = false;
    }

    void RemoteModel::watch()
    {
        pump();
        if( !shown_ ) return;
        bool Again = false;
        std::vector< Node* > Wanted;
        const std::function< void( Node& ) > Collect = [ & ]( Node& Item ) {
            if( !Item.open_ || !Item.item_.folder_ ) return;
            if( Item.dirty_ && !Item.load_ && Item.station_ && Item.station_->link_ == RemoteLink::Ready ) {
                // 자주 바뀌는 큰 폴더를 쉬지 않고 읽지 않는다.
                if( Item.read_.isValid() && Item.read_.elapsed() < std::min< qint64 >( 10000, Item.cost_ * 4 ) ) Again = true;
                else load( Item );
            }
            if( Item.loaded_ && Item.kind_ != Kind::Place && Item.station_ && Item.station_->link_ == RemoteLink::Ready && Item.station_->place_.source_->CanWatch() )
                Wanted.push_back( &Item );
            for( auto* Child : Item.shown_ ) Collect( *Child );
        };
        for( auto* Child : top_->shown_ ) Collect( *Child );
        if( top_ == root_.get() ) Collect( *top_ );
        // 문서가 있는 폴더부터 감시한다.
        std::ranges::stable_partition( Wanted, [ this ]( const Node* Item ) { return Item->item_.uri_ == scope_; } );
        if( Wanted.size() > WatchLimit ) Wanted.resize( WatchLimit );
        const QSet< const Node* > Keep( Wanted.begin(), Wanted.end() );
        each( *top_, [ & ]( Node& Item ) { if( Item.watch_ && !Keep.contains( &Item ) ) unwatch( Item ); } );
        if( active_ ) for( auto* Item : Wanted ) {
            if( Item->watch_ || watched_ >= WatchLimit ) continue;
            auto Stop = Item->watch_ = std::make_shared< std::stop_source >();
            ++watched_;
            Item->station_->place_.source_->Watch( this, Item->item_.uri_, Stop->get_token(),
                [ this, Item, Stop ]( QStringList Names, QStringList Gone, bool Whole, bool Ended ) {
                    if( Stop->stop_requested() || Item->watch_ != Stop ) return;
                    if( Ended ) { unwatch( *Item ); return; }
                    if( !Item->armed_ && Names.isEmpty() && Gone.isEmpty() && !Whole ) { Item->armed_ = true; return; }
                    if( Whole && std::exchange( Item->skip_, false ) ) return;
                    if( Whole ) Item->told_ = true;
                    if( Whole || Names.size() + Gone.size() > 32 || Item->load_ ) { Item->dirty_ = true; later(); return; }
                    changed( *Item, Names, Gone );
                } );
        }
        if( Again && !settle_.isActive() ) settle_.start( 1000 );
    }

    void RemoteModel::changed( Node& Folder, const QStringList& Names, const QStringList& Gone )
    {
        const auto At = remote::Parse( Folder.item_.uri_ );
        if( !At ) return;
        const remote::DirectoryNames Children( *At );
        QStringList Uris;
        for( const auto& Name : Names + Gone ) if( const auto Child = Children.Child( Name.toUtf8() ) ) Uris.append( remote::Uri( *Child ) );
        Uris.removeDuplicates();
        if( Uris.isEmpty() ) return;
        if( Folder.stat_ ) { Folder.dirty_ = true; later(); return; }
        auto Stop = Folder.stat_ = std::make_shared< std::stop_source >();
        Folder.station_->place_.source_->Stat( this, Uris, Stop->get_token(), [ this, Folder = &Folder, Stop, Uris ]( RemotePage Page ) {
            if( Stop->stop_requested() || Folder->stat_ != Stop ) return;
            Folder->stat_.reset();
            if( !Page.error_.isEmpty() ) { Folder->dirty_ = true; later(); return; }
            QSet< QString > Left( Uris.begin(), Uris.end() );
            for( const auto& Item : Page.items_ ) Left.remove( Item.uri_ );
            erase( *Folder, [ & ]( const Node& Item ) { return Left.contains( Item.item_.uri_ ); } );
            merge( *Folder, std::move( Page.items_ ), 0 );
            if( Folder->dirty_ ) later();
        } );
    }

    void RemoteModel::poll()
    {
        QSet< const RemoteSource* > Asked;
        const auto Ask = [ & ]( Station& Where ) {
            if( !Where.used_ || Where.link_ == RemoteLink::Idle || !Where.place_.source_ || Asked.contains( Where.place_.source_.get() ) ) return;
            Asked.insert( Where.place_.source_.get() );
            Where.place_.source_->Health( this, [ this, Root = Where.place_.root_ ]( RemoteLink Link ) {
                const auto Apply = [ & ]( Station& Each ) {
                    if( Each.place_.root_ != Root || !Each.used_ ) return;
                    // 첫 접속의 성공과 실패는 목록 요청의 답이 정한다.
                    if( !Each.reached_ ) return;
                    if( Link == RemoteLink::Idle ) {
                        // 쓰지 않아 닫힌 연결. 펼쳐 보고 있는 동안에는 다음 요청이 다시 연다.
                        const bool Open = &Each == base_.get() || std::ranges::any_of( places_->all_, [ & ]( const auto& Item ) { return Item->station_ == &Each && Item->open_; } );
                        if( !Open ) { Each.reached_ = false; setLink( Each, Link ); }
                        return;
                    }
                    if( Link == RemoteLink::Connecting ) Link = RemoteLink::Retrying;
                    if( Each.link_ != Link ) setLink( Each, Link );
                };
                for( const auto& Each : stations_ ) Apply( *Each );
                if( base_ ) Apply( *base_ );
            } );
        };
        if( !shown_ ) return;
        if( base_ ) Ask( *base_ );
        for( const auto& Each : stations_ ) Ask( *Each );
        if( Asked.isEmpty() ) poll_.stop();
        else if( !poll_.isActive() ) poll_.start();
    }

    void RemoteModel::setLink( Station& Where, RemoteLink Link )
    {
        if( Where.link_ == Link ) return;
        const auto Old = std::exchange( Where.link_, Link );
        if( Link == RemoteLink::Ready ) {
            Where.error_.clear();
            askWritable( Where );
            // 감시가 살아 있던 폴더는 다시 이어진 감시가 새로 고침을 알려 준다. 나머지만 여기서 한 번 읽는다.
            if( Old == RemoteLink::Retrying || Old == RemoteLink::Failed )
                each( *top_, [ & ]( Node& Item ) {
                    if( Item.station_ != &Where || !Item.open_ || !Item.item_.folder_ || Item.load_ || Item.partial_ || !visible( &Item ) ) return;
                    const bool Told = std::exchange( Item.told_, false );
                    if( Item.armed_ && !Item.dirty_ ) return;
                    Item.skip_ = Item.armed_ && !Told;
                    load( Item );
                } );
            if( found_ && !finding_ && !scope_.isEmpty() && inside( scope_, Where.place_.root_, Where.place_.peer_ ) ) findDelay_.start( 250 );
            later();
        }
        for( const auto& Item : places_->all_ )
            if( Item->station_ == &Where && top_ == places_.get() && visible( Item.get() ) ) { const auto Index = indexOf( Item.get() ); emit dataChanged( Index, Index ); }
        emit LinkChanged( Where.place_.root_ );
    }

    void RemoteModel::askWritable( Station& Where )
    {
        Where.place_.source_->Writable( this, [ this, Root = Where.place_.root_ ]( bool Value ) {
            bool Changed = false;
            const auto Apply = [ & ]( Station& Each ) { if( Each.place_.root_ == Root && std::exchange( Each.writable_, Value ) != Value ) Changed = true; };
            for( const auto& Each : stations_ ) Apply( *Each );
            if( base_ ) Apply( *base_ );
            if( Changed ) emit WritableChanged( Root );
        } );
    }

    RemoteLink RemoteModel::LinkOf( const QString& Uri ) const
    {
        if( base_ && inside( Uri, base_->place_.root_, base_->place_.peer_ ) ) return base_->link_;
        for( const auto& Each : stations_ ) if( inside( Uri, Each->place_.root_, Each->place_.peer_ ) ) return Each->link_;
        return RemoteLink::Idle;
    }

    std::shared_ptr< RemoteSource > RemoteModel::Source( const QString& Uri ) const
    {
        if( base_ && inside( Uri, base_->place_.root_, base_->place_.peer_ ) ) return base_->place_.source_;
        for( const auto& Each : stations_ ) if( inside( Uri, Each->place_.root_, Each->place_.peer_ ) ) return Each->place_.source_;
        return {};
    }

    bool RemoteModel::Writable( const QString& Uri ) const
    {
        if( base_ && inside( Uri, base_->place_.root_, base_->place_.peer_ ) ) return base_->writable_;
        for( const auto& Each : stations_ ) if( inside( Uri, Each->place_.root_, Each->place_.peer_ ) ) return Each->writable_;
        return false;
    }

    QString RemoteModel::Lost( const QString& Prefer ) const
    {
        QString Result;
        const auto See = [ & ]( const Station& Each ) {
            if( !Each.reached_ || ( Each.link_ != RemoteLink::Retrying && Each.link_ != RemoteLink::Failed ) ) return;
            if( Result.isEmpty() || inside( Prefer, Each.place_.root_, Each.place_.peer_ ) ) Result = Each.place_.root_;
        };
        if( top_ == root_.get() && base_ ) See( *base_ );
        else for( const auto& Each : stations_ ) See( *Each );
        return Result;
    }

    bool RemoteModel::IsStale( const QModelIndex& Index ) const
    {
        const auto* Item = nodeOf( Index );
        if( !Item || !Item->station_ || !Item->station_->reached_ || Item->kind_ == Kind::Failure ) return false;
        // 실패로 끝난 자리의 줄은 빨간 점이 보여야 한다.
        return Item->station_->link_ == RemoteLink::Retrying || ( Item->station_->link_ == RemoteLink::Failed && Item->kind_ != Kind::Place );
    }

    QString RemoteModel::Error( const QModelIndex& Index, bool* Connection ) const
    {
        const auto* Item = nodeOf( Index );
        if( !Item || Item->kind_ != Kind::Failure ) return {};
        if( Connection ) *Connection = Item->item_.link_ && !AboutItem( Item->item_.name_ );
        return Item->item_.name_;
    }

    // ================================================================================================ 위치 찾아가기와 펼침 기억

    void RemoteModel::Reveal( const QString& Uri )
    {
        reveal_ = Uri;
        continueReveal();
    }

    void RemoteModel::continueReveal()
    {
        if( reveal_.isEmpty() ) return;
        auto* At = locate( reveal_, false );
        if( !At ) {
            // 워크스페이스 밖이거나 등록되지 않은 자리다.
            reveal_.clear();
            return;
        }
        const auto Target = reveal_;
        std::vector< Node* > Chain;
        for( Node* Item = At; Item && Item != top_ && Item != places_.get(); Item = found_ && Item->parent_ == found_.get() ? found_->parent_ : Item->parent_ ) Chain.push_back( Item );
        const bool Whole = At->item_.uri_.size() == Target.size();
        if( Whole || ( At->loaded_ && !At->load_ ) ) reveal_.clear();
        for( auto Item = Chain.rbegin(); Item != Chain.rend(); ++Item ) {
            if( Whole && *Item == At ) break;
            if( !( *Item )->open_ && visible( *Item ) ) emit ExpandRequested( indexOf( *Item ) );
        }
        // 펼치는 동안 목록이 와서 이미 끝났을 수 있다.
        if( Whole && locate( Target, true ) == At && visible( At ) ) emit Revealed( indexOf( At ) );
    }

    QStringList RemoteModel::Expanded() const
    {
        QStringList Result;
        const std::function< void( const Node& ) > Visit = [ & ]( const Node& Folder ) {
            for( const auto& Item : Folder.all_ ) {
                if( !Item->open_ ) continue;
                Result.append( Item->item_.uri_ );
                Visit( *Item );
            }
        };
        Visit( *top_ );
        for( const auto& Uri : restore_ ) if( !Result.contains( Uri ) ) Result.append( Uri );
        return Result;
    }

    void RemoteModel::RestoreExpanded( const QStringList& Uris )
    {
        restore_ = QSet< QString >( Uris.begin(), Uris.end() );
        restore( *top_ );
    }

    void RemoteModel::restore( Node& Folder )
    {
        if( restore_.isEmpty() ) return;
        std::vector< Node* > Rows;
        for( auto* Item : Folder.shown_ ) if( Item->item_.folder_ && ( Item->open_ || restore_.contains( Item->item_.uri_ ) ) ) Rows.push_back( Item );
        for( auto* Item : Rows ) {
            // 펼치는 동안 줄이 사라졌을 수 있다.
            if( std::ranges::find( Folder.shown_, Item ) == Folder.shown_.end() ) continue;
            restore_.remove( Item->item_.uri_ );
            if( !Item->open_ && visible( Item ) ) emit ExpandRequested( indexOf( Item ) );
            restore( *Item );
        }
    }

    // ================================================================================================ 필터

    void RemoteModel::SetFilter( const QString& Text, const QString& Scope )
    {
        const bool Was = !matcher_.IsEmpty();
        if( !matcher_.SetText( Text ) && ( scope_ == Scope || !Was ) ) { scope_ = Scope; return; }
        const bool Now = !matcher_.IsEmpty();
        if( Now && !Was ) before_ = Expanded();
        matches_ = 0;
        if( Now && Was && found_ && scope_ == Scope ) {
            // 찾을 말만 바뀌었다. 앞의 결과를 비우고 다시 찾는다.
            if( finding_ ) { finding_->request_stop(); finding_.reset(); }
            show( *found_->parent_, {} );
            retire( *found_ );
            found_->all_.clear();
            findDelay_.start( 250 );
            return;
        }
        endFind();
        scope_ = Scope;
        local_ = false;
        if( Now && !scope_.isEmpty() ) {
            if( auto* Anchor = locate( scope_, false ) ) {
                found_ = std::make_unique< Node >();
                found_->parent_ = Anchor;
                found_->station_ = Anchor->station_;
                found_->item_ = Anchor->item_;
                found_->loaded_ = found_->partial_ = true;
                findDelay_.start( 250 );
            }
        }
        refreshAll();
        if( Now ) return;
        // 필터를 걸기 전의 펼침으로 되돌린다.
        const QSet< QString > Keep( before_.begin(), before_.end() );
        std::vector< Node* > Extra;
        each( *top_, [ & ]( Node& Item ) { if( Item.open_ && &Item != top_ && !Keep.contains( Item.item_.uri_ ) ) Extra.push_back( &Item ); } );
        for( auto* Item : Extra ) if( visible( Item ) ) emit CollapseRequested( indexOf( Item ) );
        RestoreExpanded( std::exchange( before_, {} ) );
        continueReveal();
        emit FilterProgress( 0, 0, false, 0 );
    }

    void RemoteModel::endFind()
    {
        findDelay_.stop();
        if( finding_ ) { finding_->request_stop(); finding_.reset(); }
        if( !found_ ) return;
        auto* Anchor = found_->parent_;
        show( *Anchor, {} );
        retire( *found_ );
        found_.reset();
        refresh( *Anchor );
    }

    void RemoteModel::startFind()
    {
        if( !found_ || matcher_.IsEmpty() || !shown_ ) return;
        if( finding_ ) finding_->request_stop();
        auto Stop = finding_ = std::make_shared< std::stop_source >();
        auto* Where = found_->station_;
        Where->used_ = true;
        emit FilterProgress( matches_, 0, true, 0 );
        Where->place_.source_->Find( this, scope_, matcher_.Text(), options_, Stop->get_token(), [ this, Stop ]( RemoteFindPage Page ) {
            if( Stop->stop_requested() || finding_ != Stop ) return;
            if( Page.error_ == QLatin1String( "permission.unsupported" ) ) {
                // 옛 버전이거나 SSH 다. 읽은 항목 안에서 찾는다.
                auto* Anchor = found_->parent_;
                endFind();
                local_ = true;
                if( Anchor->open_ && !Anchor->loaded_ ) load( *Anchor );
                refreshAll();
                return;
            }
            addFound( Page.items_ );
            const bool Running = !Page.end_ && Page.error_.isEmpty();
            if( !Running ) finding_.reset();
            emit FilterProgress( matches_, Page.checked_, Running, Page.reason_ );
        } );
    }

    void RemoteModel::addFound( const std::vector< RemoteFound >& Items )
    {
        if( Items.empty() || !found_ ) return;
        QCollator Order; Order.setCaseSensitivity( Qt::CaseInsensitive ); Order.setNumericMode( true );
        const auto Child = [ & ]( Node& Folder, const QString& Name, bool AsFolder ) -> Node* {
            const auto Base = remote::Parse( Folder.item_.uri_ );
            const auto At = Base ? remote::Child( *Base, Name.toUtf8() ) : std::nullopt;
            if( !At ) return nullptr;
            const auto Uri = remote::Uri( *At );
            for( const auto& Item : Folder.all_ ) if( Item->item_.uri_ == Uri ) return Item.get();
            auto Item = std::make_unique< Node >();
            Item->parent_ = &Folder; Item->station_ = Folder.station_;
            Item->kind_ = AsFolder ? Kind::Folder : Kind::File;
            Item->item_.name_ = Name; Item->item_.uri_ = Uri; Item->item_.folder_ = AsFolder; Item->item_.order_ = Order.sortKey( Name );
            Item->partial_ = AsFolder;
            auto* Result = Item.get();
            Folder.all_.insert( std::ranges::upper_bound( Folder.all_, Item, []( const auto& A, const auto& B ) { return Before( A->item_, B->item_ ); } ), std::move( Item ) );
            return Result;
        };
        // 범위 폴더까지의 줄이 아직 없으면 그 사이도 만든다.
        Node* Scope = found_.get();
        for( const auto& Part : scope_.mid( found_->item_.uri_.size() ).split( '/', Qt::SkipEmptyParts ) )
            if( !( Scope = Child( *Scope, QString::fromUtf8( QByteArray::fromPercentEncoding( Part.toLatin1() ) ), true ) ) ) return;
        for( const auto& Item : Items ) {
            const auto Parts = Item.relative_.split( '/', Qt::SkipEmptyParts );
            Node* At = Scope;
            for( int Part = 0; At && Part < Parts.size(); ++Part ) {
                const bool Last = Part + 1 == Parts.size();
                At = Child( *At, Parts[ Part ], !Last || Item.folder_ );
                if( !At || !Last ) continue;
                At->item_.attributes_ = Item.attributes_; At->item_.size_ = Item.size_; At->item_.modifiedMs_ = Item.modifiedMs_;
                At->partial_ = false;
                if( !Item.folder_ && !accepts( *At ) ) {
                    // 열 수 없는 형식의 파일은 로컬 트리에서도 맞은 항목으로 치지 않는다.
                    auto& All = At->parent_->all_;
                    std::erase_if( All, [ & ]( const auto& Each ) { return Each.get() == At; } );
                    break;
                }
                ++matches_;
            }
        }
        // 맞는 것이 남지 않은 조상은 보이지 않는다.
        const std::function< void( Node& ) > Trim = [ & ]( Node& Folder ) {
            for( auto& Item : Folder.all_ ) Trim( *Item );
            std::erase_if( Folder.all_, []( const auto& Item ) { return Item->partial_ && Item->item_.folder_ && Item->all_.empty(); } );
        };
        const std::function< void( Node& ) > Apply = [ & ]( Node& Folder ) {
            for( auto& Item : Folder.all_ ) if( Item->item_.folder_ ) { Item->passes_ = Item->partial_ || accepts( *Item ); if( Item->partial_ || !Item->all_.empty() ) Apply( *Item ); }
            refresh( Folder );
        };
        Trim( *found_ );
        for( auto& Item : found_->all_ ) if( Item->item_.folder_ ) Apply( *Item );
        refresh( *found_->parent_ );
        const std::function< void( Node& ) > Expand = [ & ]( Node& Folder ) {
            for( auto& Item : Folder.all_ ) {
                if( !Item->item_.folder_ || Item->shown_.empty() ) continue;
                if( !Item->open_ ) emit ExpandRequested( indexOf( Item.get() ) );
                Expand( *Item );
            }
        };
        Expand( *found_ );
        if( !found_->parent_->open_ && found_->parent_ != top_ ) emit ExpandRequested( indexOf( found_->parent_ ) );
    }

    // ================================================================================================ 파일 조작의 결과

    QModelIndex RemoteModel::BeginDraft( const QString& Folder, bool AsFolder, const QString& Name )
    {
        EndDraft();
        auto* Where = locate( Folder, true );
        if( !Where || !Where->item_.folder_ ) return {};
        draft_ = std::make_unique< Node >();
        draft_->parent_ = Where; draft_->station_ = Where->station_; draft_->kind_ = Kind::Draft;
        draft_->item_.name_ = Name; draft_->item_.folder_ = AsFolder; draft_->item_.uri_ = Folder;
        refresh( *Where );
        return visible( draft_.get() ) ? indexOf( draft_.get() ) : QModelIndex();
    }

    void RemoteModel::EndDraft()
    {
        if( !draft_ ) return;
        const auto Old = std::move( draft_ );
        refresh( *Old->parent_ );
    }

    bool RemoteModel::IsLoaded( const QString& Folder ) const
    {
        const auto* Item = locate( Folder, true );
        return Item && Item->loaded_;
    }

    QStringList RemoteModel::Names( const QString& Folder ) const
    {
        QStringList Result;
        if( const auto* Item = locate( Folder, true ) ) for( const auto& Each : Item->all_ ) Result.append( Each->item_.name_ );
        return Result;
    }

    void RemoteModel::Added( const QString& Folder, const RemoteItem& Item )
    {
        auto* Where = locate( Folder, true );
        if( !Where || !Where->item_.folder_ || ( !Where->loaded_ && !Where->load_ ) ) return;
        std::vector< RemoteItem > Items; Items.push_back( Item );
        merge( *Where, std::move( Items ), 0 );
    }

    void RemoteModel::Renamed( const QString& From, const RemoteItem& To )
    {
        auto* Item = locate( From, true );
        if( !Item || !Item->parent_ ) return;
        auto* Folder = Item->parent_;
        QStringList Open;
        for( auto Path : Expanded() ) if( inside( Path, From, Item->station_->place_.peer_ ) ) Open.append( To.uri_ + Path.mid( From.size() ) );
        erase( *Folder, [ Item ]( const Node& Each ) { return &Each == Item; } );
        restore_ += QSet< QString >( Open.begin(), Open.end() );
        std::vector< RemoteItem > Items; Items.push_back( To );
        merge( *Folder, std::move( Items ), 0 );
        restore( *Folder );
    }

    void RemoteModel::Removed( const QString& Uri )
    {
        auto* Item = locate( Uri, true );
        if( Item && Item->parent_ ) erase( *Item->parent_, [ Item ]( const Node& Each ) { return &Each == Item; } );
    }

}
