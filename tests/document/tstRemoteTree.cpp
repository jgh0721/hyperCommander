#include "UniqueLibs/document/explorer/remoteModel.hpp"
#include "commonLibs/remote/client/find.hpp"
#include "commonLibs/remote/path/location.hpp"

#include <QAbstractItemModelTester>
#include <QCollator>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <QTreeView>

// 다른 PC 와 SSH 의 트리(시안 PeerTree). 통신은 가짜로 바꾸고 언제 무엇을 묻는지와 늦게 온 답의 처리를 본다.
using namespace hc::document::explorer;
namespace
{
    const auto Pc = QStringLiteral( "hc://11111111-1111-4111-8111-111111111111/" ), Laptop = QStringLiteral( "hc://22222222-2222-4222-8222-222222222222/" );

    // 로컬 파일 모델 대신 쓴다. 거르는 동안 줄을 몇 번 묻는지 센다.
    struct Counted final : QStandardItemModel
    {
        mutable int asked_ = 0;
        QVariant data( const QModelIndex& Index, int Role ) const override { ++asked_; return QStandardItemModel::data( Index, Role ); }
    };

    struct Fake final : RemoteSource
    {
        template< class Receive >
        struct Asked { QString folder_; std::stop_token stop_; Receive receive_; bool done_ = false; };
        QList< Asked< std::function< void( RemotePage ) > > > lists_;
        QList< Asked< Changes > > watches_;
        QList< Asked< std::function< void( RemoteFindPage ) > > > finds_;
        QList< QStringList > stats_;
        std::vector< RemoteItem > statReply_;
        QStringList words_;
        RemoteLink link_ = RemoteLink::Idle;
        bool known_ = false, writable_ = true, watch_ = true;
        int retries_ = 0, writableAsked_ = 0;

        void List( QObject*, const QString& Folder, std::stop_token Stop, std::function< void( RemotePage ) > Receive ) override { lists_.append( { Folder, Stop, std::move( Receive ) } ); }
        void Stat( QObject*, const QStringList& Uris, std::stop_token, std::function< void( RemotePage ) > Receive ) override
        {
            stats_.append( Uris );
            RemotePage Page; Page.end_ = true;
            for( const auto& Item : statReply_ ) if( Uris.contains( Item.uri_ ) ) Page.items_.push_back( Item );
            Receive( std::move( Page ) );
        }
        bool CanWatch() const override { return watch_; }
        void Watch( QObject*, const QString& Folder, std::stop_token Stop, Changes Receive ) override { watches_.append( { Folder, Stop, Receive } ); Receive( {}, {}, false, false ); }
        void Find( QObject*, const QString& Folder, const QString& Text, const RemoteOptions&, std::stop_token Stop, std::function< void( RemoteFindPage ) > Receive ) override
        {
            words_.append( Text ); finds_.append( { Folder, Stop, std::move( Receive ) } );
        }
        void Health( QObject*, std::function< void( RemoteLink ) > Receive ) override { if( known_ ) Receive( link_ ); }
        void Writable( QObject*, std::function< void( bool ) > Receive ) override { ++writableAsked_; Receive( writable_ ); }
        void Retry() override { ++retries_; }

        int Watching() const { return int( std::ranges::count_if( watches_, []( const auto& Each ) { return !Each.stop_.stop_requested(); } ) ); }
        int Count( const QString& Folder ) const { return int( std::ranges::count_if( lists_, [ & ]( const auto& Each ) { return Each.folder_ == Folder; } ) ); }
        bool Pending( const QString& Folder ) const { return std::ranges::any_of( lists_, [ & ]( const auto& Each ) { return Each.folder_ == Folder && !Each.done_ && !Each.stop_.stop_requested(); } ); }

        static RemoteItem Item( const QString& Folder, const QString& Name, bool AsFolder, quint32 Attributes = 0 )
        {
            static const auto Order = [] { QCollator Value; Value.setNumericMode( true ); Value.setCaseSensitivity( Qt::CaseInsensitive ); return Value; }();
            RemoteItem Result;
            Result.name_ = Name; Result.folder_ = AsFolder; Result.attributes_ = Attributes; Result.order_ = Order.sortKey( Name );
            Result.uri_ = hc::remote::Uri( *hc::remote::Child( *hc::remote::Parse( Folder ), Name.toUtf8() ) );
            return Result;
        }
        // 이름이 '/' 로 끝나면 폴더다. 아직 답하지 않은 요청에 답한다. 답을 받은 모델이 새 요청을 넣으므로 함수는 복사해 부른다.
        bool Reply( const QString& Folder, const QStringList& Names, bool End = true, const QString& Error = {} )
        {
            for( auto& Each : lists_ ) {
                if( Each.folder_ != Folder || Each.done_ || Each.stop_.stop_requested() ) continue;
                RemotePage Page; Page.end_ = End; Page.error_ = Error;
                for( auto Name : Names ) { const bool AsFolder = Name.endsWith( '/' ); if( AsFolder ) Name.chop( 1 ); Page.items_.push_back( Item( Folder, Name, AsFolder ) ); }
                if( End || !Error.isEmpty() ) Each.done_ = true;
                std::function( Each.receive_ )( std::move( Page ) );
                return true;
            }
            return false;
        }
    };

    // 제품처럼 로컬 트리 뒤에 붙이고, 펼침 요청은 뷰를 거쳐 모델로 돌아온다.
    struct Tree
    {
        // 로컬 쪽은 비워 둔다. 검사기가 줄마다 펼쳐 보므로 실제 디스크를 이으면 드라이브 전체를 읽는다.
        QStandardItemModel files_{ 0, 4 };
        OutsideProxy outside_;
        RemoteModel model_;
        QTreeView view_;
        std::shared_ptr< Fake > one_ = std::make_shared< Fake >(), two_ = std::make_shared< Fake >();
        QAbstractItemModelTester check_{ &model_, QAbstractItemModelTester::FailureReportingMode::Fatal };

        Tree()
        {
            outside_.setSourceModel( &files_ );
            outside_.SetRemote( &model_ );
            new QAbstractItemModelTester( &outside_, QAbstractItemModelTester::FailureReportingMode::Fatal, &outside_ );
            view_.setModel( &outside_ );
            QObject::connect( &view_, &QTreeView::expanded, &model_, [ this ]( const QModelIndex& Index ) { if( outside_.IsRemote( Index ) ) model_.Open( outside_.ToRemote( Index ) ); } );
            QObject::connect( &view_, &QTreeView::collapsed, &model_, [ this ]( const QModelIndex& Index ) { if( outside_.IsRemote( Index ) ) model_.Close( outside_.ToRemote( Index ) ); } );
            QObject::connect( &model_, &RemoteModel::ExpandRequested, &view_, [ this ]( const QModelIndex& Index ) { view_.expand( outside_.FromRemote( Index ) ); if( !model_.IsOpen( Index ) ) model_.Open( Index ); } );
            QObject::connect( &model_, &RemoteModel::CollapseRequested, &view_, [ this ]( const QModelIndex& Index ) { view_.collapse( outside_.FromRemote( Index ) ); if( model_.IsOpen( Index ) ) model_.Close( Index ); } );
            model_.explain_ = []( const QString&, const QString& Code, bool ) { return Code; };
        }
        QList< RemoteModel::Place > Both() const { return { { Pc, "작업실 PC", true, one_ }, { Laptop, "노트북", true, two_ } }; }
        QModelIndex At( const QString& Uri ) const { return model_.Find( Uri ); }
        // 트리의 맨 위에 보이는 자리 수.
        int Shown() const { int Count = 0; for( int Row = 0; Row < outside_.rowCount(); ++Row ) Count += outside_.IsRemote( outside_.index( Row, 0 ) ); return Count; }
        void Expand( const QString& Uri ) { view_.expand( outside_.FromRemote( At( Uri ) ) ); }
        void Collapse( const QString& Uri ) { view_.collapse( outside_.FromRemote( At( Uri ) ) ); }
        QStringList Rows( const QString& Uri ) const
        {
            QStringList Result; const auto Above = Uri.isEmpty() ? QModelIndex() : At( Uri );
            for( int Row = 0; Row < model_.rowCount( Above ); ++Row ) Result.append( model_.index( Row, 0, Above ).data().toString() );
            return Result;
        }
        // PC 를 펼치고 D: 와 그 아래 폴더까지 읽은 상태.
        void Ready()
        {
            model_.SetPlaces( Both() );
            Expand( Pc );
            QVERIFY( one_->Reply( Pc, { "C:/", "D:/" } ) );
            Expand( Pc + "D:" );
            QVERIFY( one_->Reply( Pc + "D:", { "docs/", "note.md" } ) );
            Expand( Pc + "D:/docs" );
            QVERIFY( one_->Reply( Pc + "D:/docs", { "a.md", "b.md" } ) );
            one_->known_ = true; one_->link_ = RemoteLink::Ready;
        }
    };
}

class TstRemoteTree final : public QObject
{
    Q_OBJECT
private slots:
    void showingDoesNotConnect()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        QCOMPARE( T.Rows( {} ), QStringList( { "작업실 PC", "노트북" } ) );
        QVERIFY( T.model_.hasChildren( T.At( Pc ) ) );
        QCOMPARE( T.Shown(), 2 );
        T.view_.show();
        QTest::qWait( 400 );
        QVERIFY( T.one_->lists_.isEmpty() && T.two_->lists_.isEmpty() );
        QVERIFY( T.one_->watches_.isEmpty() && T.one_->writableAsked_ == 0 );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Idle );
        // 하나를 펼쳐도 다른 PC 에는 묻지 않는다.
        T.Expand( Pc );
        QCOMPARE( T.one_->lists_.size(), 1 );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Connecting );
        QCOMPARE( T.Rows( Pc ), QStringList( { "읽는 중…" } ) );
        QVERIFY( T.two_->lists_.isEmpty() );
    }
    void hidingAndShowingPlaces()
    {
        Tree T;
        T.Ready();
        T.model_.SetPlaces( {} );
        QCOMPARE( T.Shown(), 0 );
        QCOMPARE( T.one_->Watching(), 0 );
        const auto Asked = T.one_->lists_.size();
        T.model_.SetPlaces( T.Both() );
        QCOMPARE( T.Rows( {} ), QStringList( { "작업실 PC", "노트북" } ) );
        QCOMPARE( T.one_->lists_.size(), Asked );
        QVERIFY( !T.view_.isExpanded( T.outside_.FromRemote( T.At( Pc ) ) ) );
    }
    void namesAndOrder()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        T.one_->Reply( Pc, { "D:/" } );
        T.Expand( Pc + "D:" );
        T.one_->Reply( Pc + "D:", { "100% 완료.md", "문서 #2.md", "문서 #10.md", "납품 자료/", "a b/", "#묶음/" } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "#묶음", "a b", "납품 자료", "100% 완료.md", "문서 #2.md", "문서 #10.md" } ) );
        const auto Uri = T.model_.Uri( T.model_.index( 5, 0, T.At( Pc + "D:" ) ) );
        QCOMPARE( hc::remote::Uri( *hc::remote::Parse( Uri ) ), Uri );
        QVERIFY( T.At( Uri ).isValid() );
        QCOMPARE( RemoteName( Uri ), QStringLiteral( "문서 #10.md" ) );
    }
    void folderWithThousands()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        T.one_->Reply( Pc, { "D:/" } );
        T.Expand( Pc + "D:" );
        QPersistentModelIndex Kept;
        for( int Page = 0; Page < 6; ++Page ) {
            QStringList Names;
            for( int Item = 0; Item < 256; ++Item ) Names.append( QStringLiteral( "파일 %1.md" ).arg( Page + Item * 6 ) );
            QVERIFY( T.one_->Reply( Pc + "D:", Names, Page == 5 ) );
            if( !Page ) { Kept = T.outside_.FromRemote( T.At( Fake::Item( Pc + "D:", "파일 600.md", false ).uri_ ) ); QVERIFY( Kept.isValid() ); T.view_.setCurrentIndex( Kept ); }
        }
        const auto Rows = T.Rows( Pc + "D:" );
        QCOMPARE( Rows.size(), 1536 );
        for( int Row = 0; Row < Rows.size(); ++Row ) QCOMPARE( Rows[ Row ], QStringLiteral( "파일 %1.md" ).arg( Row ) );
        // 뒤에 온 묶음이 앞에 끼어들어도 고른 줄은 그대로다.
        QCOMPARE( T.view_.currentIndex().data().toString(), QStringLiteral( "파일 600.md" ) );
        QCOMPARE( Kept.row(), 600 );
        QCOMPARE( T.one_->Count( Pc + "D:" ), 1 );
    }
    void replyAfterCollapseIsDropped()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        T.one_->Reply( Pc, { "D:/" } );
        T.Expand( Pc + "D:" );
        const auto First = T.one_->lists_.last();
        std::function( First.receive_ )( { { Fake::Item( Pc + "D:", "먼저 온 것.md", false ) }, false, {} } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "먼저 온 것.md", "읽는 중…" } ) );
        T.Collapse( Pc + "D:" );
        QVERIFY( First.stop_.stop_requested() );
        std::function( First.receive_ )( { { Fake::Item( Pc + "D:", "늦은 것.md", false ) }, true, {} } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList() );
        QVERIFY( T.model_.hasChildren( T.At( Pc + "D:" ) ) );
        T.Expand( Pc + "D:" );
        QCOMPARE( T.one_->Count( Pc + "D:" ), 2 );
        std::function( First.receive_ )( { { Fake::Item( Pc + "D:", "늦은 것.md", false ) }, true, {} } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "읽는 중…" } ) );
        T.one_->Reply( Pc + "D:", { "새 것.md" } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "새 것.md" } ) );
    }
    void slowDriveDoesNotBlock()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        T.one_->Reply( Pc, { "C:/", "D:/" } );
        T.Expand( Pc + "C:" );
        T.one_->Reply( Pc + "C:", { "a/", "b/", "c/", "d/" } );
        for( const auto* Name : { "a", "b", "c", "d" } ) T.Expand( Pc + "C:/" + Name );
        const auto Busy = std::ranges::count_if( T.one_->lists_, []( const auto& Each ) { return Each.folder_.startsWith( Pc + "C:/" ) && !Each.done_; } );
        QCOMPARE( Busy, qsizetype( RemoteModel::LoadsPerDrive ) );
        T.Expand( Pc + "D:" );
        QVERIFY( T.one_->Reply( Pc + "D:", { "빠른 폴더/" } ) );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "빠른 폴더" } ) );
        // 앞의 것이 끝나면 기다리던 폴더를 읽는다.
        T.one_->Reply( Pc + "C:/a", {} );
        QTRY_VERIFY( T.one_->Pending( Pc + "C:/c" ) );
    }
    void watchesOnlyWhatIsOpen()
    {
        Tree T;
        T.Ready();
        QTRY_COMPARE( T.one_->Watching(), 2 );      // D: 와 docs. PC 자신은 감시하지 않는다.
        T.Collapse( Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->Watching(), 1 );
        T.model_.SetActive( false );
        T.Expand( Pc + "D:/docs" );
        T.one_->Reply( Pc + "D:/docs", { "a.md", "b.md" } );
        QTest::qWait( 400 );
        QCOMPARE( T.one_->Watching(), 1 );          // 비활성 창에서는 늘리지 않는다.
        T.model_.SetActive( true );
        QTRY_COMPARE( T.one_->Watching(), 2 );
        T.model_.SetShown( false );
        QCOMPARE( T.one_->Watching(), 0 );
        const auto Asked = T.one_->lists_.size();
        T.model_.Reload( Pc + "D:/docs" );
        QCOMPARE( T.one_->lists_.size(), Asked );   // 숨은 동안에는 읽지 않는다.
        T.model_.SetShown( true );
        QVERIFY( T.one_->Pending( Pc + "D:" ) );
    }
    void changesUpdateOnlyThoseRows()
    {
        Tree T;
        T.Ready();
        QTRY_COMPARE( T.one_->Watching(), 2 );
        const auto Asked = T.one_->lists_.size();
        auto Docs = std::ranges::find_if( T.one_->watches_, []( const auto& Each ) { return Each.folder_.endsWith( "docs" ); } );
        T.one_->statReply_ = { Fake::Item( Pc + "D:/docs", "새 문서.md", false ) };
        std::function( Docs->receive_ )( { "새 문서.md" }, { "a.md" }, false, false );
        QCOMPARE( T.one_->stats_.size(), 1 );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "b.md", "새 문서.md" } ) );
        QCOMPARE( T.one_->lists_.size(), Asked );
        // 놓친 변경이 있다고 알려 오면 그 폴더만 다시 읽는다.
        std::function( Docs->receive_ )( {}, {}, true, false );
        QTRY_COMPARE( T.one_->Count( Pc + "D:/docs" ), 2 );
        QCOMPARE( T.one_->Count( Pc + "D:" ), 1 );
    }
    void lostLinkKeepsRowsAndReadsOnce()
    {
        Tree T;
        T.Ready();
        QTRY_COMPARE( T.one_->Watching(), 2 );
        QSignalSpy Links( &T.model_, &RemoteModel::LinkChanged );
        T.one_->link_ = RemoteLink::Retrying;
        QTRY_COMPARE_WITH_TIMEOUT( T.model_.LinkOf( Pc ), RemoteLink::Retrying, 6000 );
        QCOMPARE( T.model_.Lost( {} ), Pc );
        QVERIFY( T.model_.IsStale( T.At( Pc + "D:/docs" ) ) && T.model_.IsStale( T.At( Pc ) ) );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "a.md", "b.md" } ) );
        // 감시도 끊겼다. 다시 이어지면 펼친 폴더를 한 번씩만 읽는다.
        for( const auto Watches = T.one_->watches_; const auto& Each : Watches ) if( !Each.stop_.stop_requested() ) std::function( Each.receive_ )( {}, {}, false, true );
        QCOMPARE( T.one_->Count( Pc + "D:/docs" ), 1 );
        T.one_->link_ = RemoteLink::Ready;
        QTRY_COMPARE_WITH_TIMEOUT( T.model_.LinkOf( Pc ), RemoteLink::Ready, 6000 );
        T.one_->Reply( Pc, { "C:/", "D:/" } );
        T.one_->Reply( Pc + "D:", { "docs/", "note.md", "그동안 생긴 것.md" } );
        T.one_->Reply( Pc + "D:/docs", { "b.md" } );
        QTest::qWait( 700 );
        for( const auto& Folder : { Pc, Pc + "D:", Pc + "D:/docs" } ) QCOMPARE( T.one_->Count( Folder ), 2 );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "docs", "note.md", "그동안 생긴 것.md" } ) );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "b.md" } ) );
        QVERIFY( T.view_.isExpanded( T.outside_.FromRemote( T.At( Pc + "D:/docs" ) ) ) );
        QVERIFY( T.model_.Lost( {} ).isEmpty() && !Links.isEmpty() );
    }
    void failedPlaceExplainsAndRetries()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        T.one_->Reply( Pc, {}, true, "peer.offline" );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Failed );
        QCOMPARE( T.Rows( Pc ), QStringList( { "peer.offline" } ) );
        bool Connection = false;
        QCOMPARE( T.model_.Error( T.model_.index( 0, 0, T.At( Pc ) ), &Connection ), QStringLiteral( "peer.offline" ) );
        QVERIFY( Connection && T.model_.Lost( {} ).isEmpty() );
        T.model_.Retry( T.model_.index( 0, 0, T.At( Pc ) ) );
        QCOMPARE( T.one_->retries_, 1 );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Connecting );
        QVERIFY( T.one_->Reply( Pc, { "D:/" } ) );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Ready );
        // 폴더 하나를 못 읽은 것은 연결 실패가 아니다.
        T.Expand( Pc + "D:" );
        T.one_->Reply( Pc + "D:", {}, true, "peer.scope" );
        QCOMPARE( T.model_.LinkOf( Pc ), RemoteLink::Ready );
        QCOMPARE( T.model_.Error( T.model_.index( 0, 0, T.At( Pc + "D:" ) ), &Connection ), QStringLiteral( "peer.scope" ) );
        QVERIFY( !Connection );
    }
    void revealOpensTheWayThere()
    {
        Tree T;
        T.model_.SetPlaces( T.Both() );
        QSignalSpy Shown( &T.model_, &RemoteModel::Revealed );
        const auto File = Fake::Item( Pc + "D:/docs", "변경 이력.md", false ).uri_;
        T.model_.Reveal( File );
        QCOMPARE( T.one_->lists_.size(), 1 );
        T.one_->Reply( Pc, { "C:/", "D:/" } );
        T.one_->Reply( Pc + "D:", { "docs/", "other/" } );
        QVERIFY( Shown.isEmpty() );
        T.one_->Reply( Pc + "D:/docs", { "변경 이력.md" } );
        QCOMPARE( Shown.size(), 1 );
        QCOMPARE( T.model_.Uri( Shown[ 0 ][ 0 ].toModelIndex() ), File );
        QCOMPARE( T.one_->Count( Pc + "C:" ), 0 );
        QCOMPARE( T.model_.Expanded(), QStringList( { Pc, Pc + "D:", Pc + "D:/docs" } ) );
    }
    void filterAsksOnceAndShowsPaths()
    {
        Tree T;
        T.Ready();
        T.model_.SetFilter( "견적", Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->finds_.size(), 1 );
        QCOMPARE( T.one_->finds_[ 0 ].folder_, Pc + "D:/docs" );
        QCOMPARE( T.one_->words_, QStringList( { "견적" } ) );
        const auto Lists = T.one_->lists_.size();
        QSignalSpy Progress( &T.model_, &RemoteModel::FilterProgress );
        RemoteFindPage Page; Page.items_ = { { "깊은 곳/아래/견적서.md", false }, { "견적 모음", true } }; Page.checked_ = 4000;
        std::function( T.one_->finds_[ 0 ].receive_ )( std::move( Page ) );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "견적 모음", "깊은 곳" } ) );
        const auto Hit = Fake::Item( Fake::Item( Fake::Item( Pc + "D:/docs", "깊은 곳", true ).uri_, "아래", true ).uri_, "견적서.md", false ).uri_;
        QVERIFY( T.At( Hit ).isValid() && T.model_.IsMatch( T.At( Hit ) ) );
        QCOMPARE( T.one_->lists_.size(), Lists );       // 결과까지의 폴더는 다시 읽지 않는다.
        RemoteFindPage End; End.end_ = true; End.checked_ = 9000; End.reason_ = hc::remote::find::Count;
        std::function( T.one_->finds_[ 0 ].receive_ )( std::move( End ) );
        QCOMPARE( Progress.last()[ 0 ].toInt(), 2 );
        QCOMPARE( Progress.last()[ 3 ].toInt(), int( hc::remote::find::Count ) );
        // 찾을 말을 바꾸면 앞의 요청을 멈춘다.
        T.model_.SetFilter( "견적서", Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->finds_.size(), 2 );
        T.model_.SetFilter( {}, {} );
        QVERIFY( T.one_->finds_[ 1 ].stop_.stop_requested() );
        std::function( T.one_->finds_[ 1 ].receive_ )( { { { "견적서 늦은 것.md", false } } } );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "a.md", "b.md" } ) );
        QCOMPARE( T.model_.Expanded(), QStringList( { Pc, Pc + "D:", Pc + "D:/docs" } ) );
    }
    void filterFallsBackToLoadedRows()
    {
        Tree T;
        T.Ready();
        T.model_.SetFilter( "b", Pc + "D:" );
        QTRY_COMPARE( T.one_->finds_.size(), 1 );
        const auto Lists = T.one_->lists_.size();
        RemoteFindPage Old; Old.end_ = true; Old.error_ = "permission.unsupported";
        std::function( T.one_->finds_[ 0 ].receive_ )( std::move( Old ) );
        QVERIFY( !T.model_.FindsRemotely() );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "b.md" } ) );
        // 결과를 기다리는 동안 감시를 놓은 docs 만 다시 읽는다. 읽은 적 없는 폴더는 건드리지 않는다.
        for( auto At = Lists; At < T.one_->lists_.size(); ++At ) QCOMPARE( T.one_->lists_[ At ].folder_, Pc + "D:/docs" );
        T.model_.SetFilter( {}, {} );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "docs", "note.md" } ) );
    }
    void filterDoesNotListItsScope()
    {
        // 아직 펼치지 않은 폴더에서 찾으면 그 폴더의 목록은 읽지 않는다. 옛 버전이면 그때 읽는다.
        Tree T;
        T.Ready();
        T.Collapse( Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->Watching(), 1 );
        const auto Lists = T.one_->lists_.size();
        T.model_.SetFilter( "b", Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->finds_.size(), 1 );
        RemoteFindPage Page; Page.items_ = { { "sub/b.md", false } }; Page.end_ = true;
        std::function( T.one_->finds_[ 0 ].receive_ )( std::move( Page ) );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "sub" } ) );
        QCOMPARE( T.Rows( Pc + "D:/docs/sub" ), QStringList( { "b.md" } ) );
        QTest::qWait( 300 );
        QCOMPARE( T.one_->lists_.size(), Lists );
        T.model_.SetFilter( {}, {} );
        QVERIFY( !T.model_.IsOpen( T.At( Pc + "D:/docs" ) ) );
        T.model_.SetFilter( "b", Pc + "D:/docs" );
        QTRY_COMPARE( T.one_->finds_.size(), 2 );
        RemoteFindPage Old; Old.end_ = true; Old.error_ = "permission.unsupported";
        std::function( T.one_->finds_[ 1 ].receive_ )( std::move( Old ) );
        QVERIFY( !T.model_.FindsRemotely() );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "b.md" } ) );
    }
    void remoteFilterLeavesLocalFoldersAlone()
    {
        // 범위가 다른 PC 면 로컬 줄은 하나도 맞지 않는다. 큰 로컬 폴더를 읽는 중에도 줄마다 다시 훑지 않는다.
        Counted Files;
        auto* Folder = new QStandardItem( "folder" );
        for( int At = 0; At < 2000; ++At ) Folder->appendRow( new QStandardItem( QString( "file %1.txt" ).arg( At ) ) );
        Files.appendRow( Folder );
        FilterProxy Filter;
        Filter.setSourceModel( &Files );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0 ) ), 2000 );
        Filter.SetScope( Pc + "D:/docs" );
        Filter.SetFilterText( "file" );
        QCOMPARE( Filter.rowCount(), 0 );
        Files.asked_ = 0;
        for( int At = 0; At < 20; ++At ) Folder->appendRow( new QStandardItem( "more.txt" ) );
        QVERIFY2( Files.asked_ < 500, qPrintable( QString::number( Files.asked_ ) ) );
        // 로컬 폴더로 돌아오면 자손이 맞는 폴더가 다시 남는다.
        Filter.SetScope( {} );
        QCOMPARE( Filter.rowCount(), 1 );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0 ) ), 2000 );
        Filter.SetScope( Pc + "D:/docs" );
        QCOMPARE( Filter.rowCount(), 0 );
        Filter.SetFilterText( {} );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0 ) ), 2020 );
    }
    void localDrivesAreHidden()
    {
        // 다른 PC 의 문서나 폴더를 보는 동안 이 PC 의 드라이브는, 앞서 읽어 둔 폴더가 있어도 나오지 않는다.
        Counted Files;
        auto* Drive = new QStandardItem( "E:" );
        Drive->appendRow( new QStandardItem( "folder" ) );
        Drive->child( 0 )->appendRow( new QStandardItem( "file.txt" ) );
        Files.appendRow( Drive );
        FilterProxy Filter;
        Filter.setSourceModel( &Files );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0 ) ), 1 );
        Filter.SetHidden( true );
        QCOMPARE( Filter.rowCount(), 0 );
        Drive->child( 0 )->appendRow( new QStandardItem( "more.txt" ) );
        QCOMPARE( Filter.rowCount(), 0 );
        Filter.SetHidden( false );
        QCOMPARE( Filter.rowCount(), 1 );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0, Filter.index( 0, 0 ) ) ), 2 );
        Filter.SetFilterText( "more" );
        QCOMPARE( Filter.rowCount( Filter.index( 0, 0, Filter.index( 0, 0 ) ) ), 1 );
    }
    void localFilterHidesComputers()
    {
        Tree T;
        T.Ready();
        T.model_.SetFilter( "main", {} );
        QCOMPARE( T.Shown(), 0 );
        QTest::qWait( 400 );
        QVERIFY( T.one_->finds_.isEmpty() );
        T.model_.SetFilter( {}, {} );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "a.md", "b.md" } ) );
    }
    void nameBeforeCreating()
    {
        Tree T;
        T.Ready();
        const auto Asked = T.one_->lists_.size();
        const auto Folder = T.model_.BeginDraft( Pc + "D:/docs", true, "새 폴더" );
        QCOMPARE( Folder.row(), 0 );
        QCOMPARE( T.model_.KindOf( Folder ), RemoteModel::Kind::Draft );
        T.model_.BeginDraft( Pc + "D:/docs", false, "새 문서.md" );
        QCOMPARE( T.Rows( Pc + "D:/docs" ).size(), 3 );
        T.model_.EndDraft();
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "a.md", "b.md" } ) );
        T.model_.Added( Pc + "D:/docs", Fake::Item( Pc + "D:/docs", "aa.md", false ) );
        T.model_.Renamed( Fake::Item( Pc + "D:/docs", "b.md", false ).uri_, Fake::Item( Pc + "D:/docs", "0.md", false ) );
        T.model_.Removed( Fake::Item( Pc + "D:/docs", "a.md", false ).uri_ );
        QCOMPARE( T.Rows( Pc + "D:/docs" ), QStringList( { "0.md", "aa.md" } ) );
        QCOMPARE( T.one_->lists_.size(), Asked );
        // 펼친 폴더의 이름을 바꾸면 펼침이 따라간다.
        T.model_.Renamed( Pc + "D:/docs", Fake::Item( Pc + "D:", "문서", true ) );
        const auto Moved = Fake::Item( Pc + "D:", "문서", true ).uri_;
        QVERIFY( T.view_.isExpanded( T.outside_.FromRemote( T.At( Moved ) ) ) );
        QVERIFY( T.one_->Pending( Moved ) );
    }
    void displayOptions()
    {
        Tree T;
        RemoteOptions Options; Options.suffixes_ = { "md" }; Options.excluded_ = { ".git" };
        T.model_.SetOptions( Options );
        T.model_.SetPlaces( T.Both() );
        T.Expand( Pc );
        auto Drive = Fake::Item( Pc, "D:", true, 0x6 );
        std::function( T.one_->lists_.last().receive_ )( { { Drive }, true, {} } );
        QCOMPARE( T.Rows( Pc ), QStringList( { "D:" } ) );
        T.Expand( Pc + "D:" );
        std::function( T.one_->lists_.last().receive_ )( { { Fake::Item( Pc + "D:", ".git", true ), Fake::Item( Pc + "D:", "숨김", true, 0x2 ), Fake::Item( Pc + "D:", "a.bin", false ), Fake::Item( Pc + "D:", "a.md", false ) }, true, {} } );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "a.md" } ) );
        Options.allFiles_ = true;
        T.model_.SetOptions( Options );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { "a.bin", "a.md" } ) );
        Options.hidden_ = true;
        T.model_.SetOptions( Options );
        QCOMPARE( T.Rows( Pc + "D:" ), QStringList( { ".git", "숨김", "a.bin", "a.md" } ) );
        QCOMPARE( T.one_->lists_.size(), 2 );
    }
    void workspaceShowsOnlyThatFolder()
    {
        Tree T;
        T.Ready();
        T.model_.SetRoot( Pc + "D:/docs", T.Both()[ 0 ] );
        QVERIFY( T.one_->Reply( Pc + "D:/docs", { "하위/", "a.md" } ) );
        QCOMPARE( T.Rows( {} ), QStringList( { "하위", "a.md" } ) );
        QTRY_COMPARE( T.one_->Watching(), 1 );
        T.model_.SetRoot( {}, {} );
        QCOMPARE( T.Rows( {} ), QStringList( { "작업실 PC", "노트북" } ) );
        QCOMPARE( T.model_.Expanded(), QStringList( { Pc, Pc + "D:", Pc + "D:/docs" } ) );
    }
    void newConnectionReadsAgain()
    {
        Tree T;
        const auto Server = QStringLiteral( "sftp://33333333-3333-4333-8333-333333333333/" );
        T.one_->watch_ = false;
        T.model_.SetPlaces( { { Server, "빌드 서버", false, T.one_ } } );
        T.Expand( Server );
        T.one_->Reply( Server, {}, true, "link.failed" );
        QCOMPARE( T.model_.LinkOf( Server ), RemoteLink::Failed );
        T.model_.SetSource( Server, T.two_ );
        QCOMPARE( T.two_->Count( Server ), 1 );
        T.two_->Reply( Server, { "var/" } );
        QCOMPARE( T.Rows( Server ), QStringList( { "var" } ) );
        QTest::qWait( 400 );
        QVERIFY( T.two_->watches_.isEmpty() );
    }
};
QTEST_MAIN( TstRemoteTree )
#include "tstRemoteTree.moc"
