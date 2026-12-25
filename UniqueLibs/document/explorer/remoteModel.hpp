#pragma once

/// 모듈
#include "explorerModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractItemModel>
#include <QElapsedTimer>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <vector>

namespace hc::document::explorer
{
    /// 원격 위치의 마지막 이름. 화면에 보일 글자로 푼다.
    [[nodiscard]] QString               RemoteName( const QString& Uri );
    /// 원격 위치의 PC · 서버 뿌리("hc://<id>/"). 원격이 아니면 빈 문자열.
    [[nodiscard]] QString               RemoteRootOf( const QString& Uri );

    /// 원격 항목 하나. 작업 스레드에서 만들어 모델로 옮긴다.
    struct RemoteItem
    {
        QString                         name_;
        QString                         uri_;           // 정규 위치(hc:// · sftp://)
        bool                            folder_ = false;
        bool                            link_ = false;
        quint32                         attributes_ = 0;
        qint64                          size_ = 0;
        qint64                          modifiedMs_ = 0;
        QByteArray                      expected_;      // 목록에서 본 바로 그 항목(다른 PC)
        std::optional< QCollatorSortKey > order_;
    };

    struct RemotePage
    {
        std::vector< RemoteItem >       items_;
        bool                            end_ = false;
        QString                         error_;         // 오류 코드. 비면 성공
    };

    /// 받는 쪽에서 찾은 항목. relative_ 는 찾은 폴더 기준이고 '/' 로 나눈다.
    struct RemoteFound
    {
        QString                         relative_;
        bool                            folder_ = false;
        quint32                         attributes_ = 0;
        qint64                          size_ = 0;
        qint64                          modifiedMs_ = 0;
    };

    struct RemoteFindPage
    {
        std::vector< RemoteFound >      items_;
        qint64                          checked_ = 0;
        bool                            end_ = false;
        int                             reason_ = 0;    // remote::find::Reason
        QString                         error_;
    };

    /// 위로 up_ 단계 올라간 폴더에 저장된 작업 공간.
    struct RemoteAncestor
    {
        int                             up_ = 0;
        bool                            editor_ = true;     // 아니면 MultiRoot reST Editor
        qint64                          savedMs_ = 0;
        int                             documents_ = 0;
    };

    struct RemoteOptions
    {
        bool                            allFiles_ = false;
        bool                            hidden_ = false;
        QStringList                     excluded_;
        QSet< QString >                 suffixes_;      // 소문자, 점 없음. 비면 모든 파일
        bool                            operator==( const RemoteOptions& ) const = default;
    };

    enum class RemoteLink { Idle, Connecting, Ready, Retrying, Failed };

    /// 원격 트리의 통신. 부르는 함수는 모두 UI 스레드에서 바로 돌아오고, 결과는 Owner 의 스레드로 온다.
    /// Stop 이 걸린 뒤의 결과는 오지 않거나 모델이 버린다. 비밀번호와 연결은 이 뒤에서만 다룬다.
    class RemoteSource
    {
    public:
        virtual                         ~RemoteSource() = default;
        virtual void                    List( QObject* Owner, const QString& Folder, std::stop_token Stop, std::function< void( RemotePage ) > Receive ) = 0;
        /// 감시가 알려 준 이름만 다시 읽는다. 없어진 것은 결과에 없다.
        virtual void                    Stat( QObject* Owner, const QStringList& Uris, std::stop_token Stop, std::function< void( RemotePage ) > Receive ) = 0;
        /// 바뀐 이름, 사라진 이름, 통째로 다시 읽어야 하는지, 감시가 끝났는지.
        using Changes = std::function< void( QStringList, QStringList, bool, bool ) >;
        [[nodiscard]] virtual bool      CanWatch() const { return false; }
        virtual void                    Watch( QObject*, const QString&, std::stop_token, Changes ) {}
        /// 지원하지 않으면 "permission.unsupported" 로 끝난다.
        virtual void                    Find( QObject* Owner, const QString& Folder, const QString& Text, const RemoteOptions& Options, std::stop_token Stop,
                                              std::function< void( RemoteFindPage ) > Receive );
        /// 지금 연결의 상태. 연결을 열지 않는다. 모르면 부르지 않는다.
        virtual void                    Health( QObject*, std::function< void( RemoteLink ) > ) {}
        /// 연결된 뒤에 한 번: 파일을 만들거나 바꿀 수 있는가.
        virtual void                    Writable( QObject*, std::function< void( bool ) > ) {}
        /// 여러 번 끊겨 멈춘 연결을 다시 허용한다.
        virtual void                    Retry() {}
        /// 이 폴더와 그 위 폴더 전체의 작업 공간을 요청 한 번으로 찾는다.
        virtual void                    Ancestors( QObject* Owner, const QString& Folder, std::stop_token Stop,
                                                   std::function< void( std::vector< RemoteAncestor >, QString Error ) > Receive );
        /// 파일 조작. 오류 코드가 비면 성공이고 바뀐 항목을 함께 준다. 기다리는 동안에도 화면은 움직인다.
        using Changed = std::function< void( QString Error, RemoteItem ) >;
        virtual void                    Create( QObject* Owner, const QString& Folder, const QString& Name, bool AsFolder, Changed Receive );
        virtual void                    Rename( QObject* Owner, const RemoteItem& Item, const QString& Name, Changed Receive );
        /// 다른 PC 는 그 PC 의 휴지통으로 보내고, SSH 서버는 영구 삭제한다.
        virtual void                    Remove( QObject* Owner, const RemoteItem& Item, Changed Receive );
    };

    /// 등록한 PC · SSH 연결 · 원격 워크스페이스의 트리. 로컬 트리 뒤에 붙는다(OutsideProxy).
    ///
    /// * 자리(PC)를 보이는 것만으로는 통신하지 않는다. Open 이 처음 불릴 때 접속한다.
    /// * 폴더마다 취소와 세대가 있다. 접거나 다시 읽으면 늦게 온 결과를 버린다.
    /// * 화면에 펼쳐져 있는 폴더만 감시한다. 드라이브마다 동시에 두 개까지만 읽어 느린 드라이브가 나머지를 막지 않는다.
    /// * 모델 리셋을 쓰지 않는다. 다시 읽은 목록은 바뀐 줄만 고치므로 펼침과 선택이 남는다.
    class RemoteModel final : public QAbstractItemModel
    {
        Q_OBJECT

    public:
        struct Node;
        struct Station;                 // 자리 하나의 연결 상태
        enum class Kind { Place, Folder, File, Loading, Failure, Draft };
        enum Role { UriRole = Qt::UserRole + 40, KindRole };
        static constexpr int            WatchLimit = 24;
        static constexpr int            LoadsPerDrive = 2;

        struct Place
        {
            QString                     root_;          // "hc://<id>/" · "sftp://<id>/"
            QString                     name_;
            bool                        peer_ = true;
            std::shared_ptr< RemoteSource > source_;
            QByteArray                  charset_ = "UTF-8";
        };
        using Options = RemoteOptions;

        explicit                        RemoteModel( QObject* Parent = nullptr );
                                        ~RemoteModel() override;

        /// 맨 위에 보일 자리. 남은 자리의 펼침과 목록은 그대로 둔다.
        void                            SetPlaces( const QList< Place >& Places );
        /// 같은 자리를 새 연결로 읽는다. 끊겼던 자리는 다시 읽는다.
        void                            SetSource( const QString& Root, std::shared_ptr< RemoteSource > Source );
        [[nodiscard]] bool              HasPlace( const QString& Uri ) const;
        /// 비어 있지 않으면 이 폴더의 자식이 맨 위에 놓인다(워크스페이스). Base 는 그 폴더가 속한 자리다.
        void                            SetRoot( const QString& Uri, const Place& Base );
        [[nodiscard]] QString           Root() const;
        void                            SetOptions( const Options& Value );
        /// 탐색기가 보이는가 · 창이 활성인가. 숨으면 감시를 멈추고, 다시 보이면 펼친 폴더를 다시 읽는다.
        void                            SetShown( bool Shown );
        void                            SetActive( bool Active );
        /// 색 · 배율이 바뀌면 아이콘을 다시 만든다.
        void                            ResetIcons() { icons_.clear(); }

        /// 트리에서 펼치고 접은 것을 알린다.
        void                            Open( const QModelIndex& Index );
        void                            Close( const QModelIndex& Index );
        void                            Reload( const QString& Folder );
        void                            ReloadAll();
        void                            Retry( const QModelIndex& Index );
        void                            Retry( const QString& Uri );

        /// 이 위치까지 펼치고 고를 수 있게 한다. 읽는 동안 기다렸다가 Revealed 로 알린다.
        void                            Reveal( const QString& Uri );
        void                            StopReveal() { reveal_.clear(); }
        [[nodiscard]] QModelIndex       Find( const QString& Uri ) const;
        /// 펼친 폴더를 기억해 두고 나중에 되살린다.
        [[nodiscard]] QStringList       Expanded() const;
        void                            RestoreExpanded( const QStringList& Uris );

        /// 필터. 범위 폴더 아래만 본다. 받는 쪽이 찾을 수 있으면 맞는 경로만 받고, 아니면 읽은 항목 안에서 찾는다.
        void                            SetFilter( const QString& Text, const QString& Scope );
        [[nodiscard]] bool              IsFiltering() const { return !matcher_.IsEmpty(); }
        [[nodiscard]] bool              FindsRemotely() const { return bool( found_ ); }

        /// 이름을 정하는 동안만 있는 줄. 원격에는 아직 아무것도 없다.
        QModelIndex                     BeginDraft( const QString& Folder, bool AsFolder, const QString& Name );
        void                            EndDraft();
        [[nodiscard]] bool              IsLoaded( const QString& Folder ) const;
        [[nodiscard]] QStringList       Names( const QString& Folder ) const;
        /// 요청이 끝난 뒤 목록을 다시 읽지 않고 바로 맞춘다.
        void                            Added( const QString& Folder, const RemoteItem& Item );
        void                            Renamed( const QString& From, const RemoteItem& To );
        void                            Removed( const QString& Uri );

        [[nodiscard]] Kind              KindOf( const QModelIndex& Index ) const;
        [[nodiscard]] QString           Uri( const QModelIndex& Index ) const;
        [[nodiscard]] const RemoteItem* Item( const QModelIndex& Index ) const;
        [[nodiscard]] bool              IsFolder( const QModelIndex& Index ) const;
        [[nodiscard]] bool              IsOpen( const QModelIndex& Index ) const;
        [[nodiscard]] bool              IsMatch( const QModelIndex& Index ) const;
        [[nodiscard]] RemoteLink        LinkOf( const QString& Uri ) const;
        [[nodiscard]] std::shared_ptr< RemoteSource > Source( const QString& Uri ) const;
        [[nodiscard]] bool              IsPeer( const QString& Uri ) const { return Uri.startsWith( QLatin1String( "hc://" ) ); }
        [[nodiscard]] bool              Writable( const QString& Uri ) const;
        /// 보던 중에 끊긴 자리. 여럿이면 문서가 있는 쪽을 먼저 준다. 없으면 빈 문자열.
        [[nodiscard]] QString           Lost( const QString& Prefer ) const;
        /// 끊긴 동안의 줄. 예전 내용을 흐리게 보인다.
        [[nodiscard]] bool              IsStale( const QModelIndex& Index ) const;
        /// 실패한 줄의 오류 코드. 접속에 실패한 자리의 줄이면 Connection 이 참이다.
        [[nodiscard]] QString           Error( const QModelIndex& Index, bool* Connection = nullptr ) const;
        [[nodiscard]] int               Watched() const { return watched_; }

        /// 실패한 줄의 글자와 아이콘은 화면 쪽이 정한다.
        std::function< QString( const QString& Uri, const QString& Code, bool Connection ) > explain_;
        /// 드라이브는 Suffix 가 ":" 인 폴더로 묻는다(확장자에는 ':' 가 올 수 없다).
        std::function< QIcon( Kind, const QString& Suffix, bool Peer ) > icon_;
        [[nodiscard]] QIcon             IconFor( Kind Type, const QString& Suffix, bool Peer ) const;

        QModelIndex                     index( int Row, int Column, const QModelIndex& Parent = {} ) const override;
        QModelIndex                     parent( const QModelIndex& Index ) const override;
        int                             rowCount( const QModelIndex& Parent = {} ) const override;
        int                             columnCount( const QModelIndex& = {} ) const override { return 1; }
        bool                            hasChildren( const QModelIndex& Parent = {} ) const override;
        QVariant                        data( const QModelIndex& Index, int Role = Qt::DisplayRole ) const override;
        Qt::ItemFlags                   flags( const QModelIndex& Index ) const override;
        /// 프록시가 자기 인덱스의 id 로 이 모델의 인덱스를 되찾는다.
        [[nodiscard]] QModelIndex       At( quintptr Id ) const { return indexOf( reinterpret_cast< const Node* >( Id ) ); }

    signals:
        void                            ExpandRequested( const QModelIndex& Index );
        void                            CollapseRequested( const QModelIndex& Index );
        void                            Revealed( const QModelIndex& Index );
        void                            LinkChanged( const QString& PlaceRoot );
        void                            WritableChanged( const QString& PlaceRoot );
        void                            FilterProgress( int Matches, qint64 Checked, bool Running, int Reason );

    private:
        using Nodes = std::vector< std::unique_ptr< Node > >;

        [[nodiscard]] Node*             nodeOf( const QModelIndex& Index ) const;
        [[nodiscard]] QModelIndex       indexOf( const Node* Item ) const;
        [[nodiscard]] static int        rowOf( const Node& Above, const Node& Item );
        [[nodiscard]] Node*             locate( const QString& Uri, bool Exact ) const;
        [[nodiscard]] bool              visible( const Node* Item ) const;
        [[nodiscard]] bool              accepts( const Node& Item ) const;
        [[nodiscard]] bool              matches( const Node& Item ) const;
        [[nodiscard]] static bool       inside( const QString& Uri, const QString& Folder, bool Peer );
        void                            show( Node& Folder, const std::vector< Node* >& Wanted );
        void                            refresh( Node& Folder );
        void                            refreshAll();
        void                            activate( Node& Folder );
        void                            deactivate( Node& Folder );
        void                            load( Node& Folder );
        void                            pump();
        void                            receive( const std::shared_ptr< struct RemoteLoad >& Load, RemotePage Page );
        void                            merge( Node& Folder, std::vector< RemoteItem > Items, quint64 Pass );
        void                            changed( Node& Folder, const QStringList& Names, const QStringList& Gone );
        void                            notice( Node& Folder, std::optional< Kind > Type, const QString& Code = {} );
        void                            watch();
        void                            unwatch( Node& Folder );
        void                            cancel( Node& Folder );
        void                            retire( Node& Folder );
        void                            later();
        void                            askWritable( Station& Where );
        void                            poll();
        void                            setLink( Station& Where, RemoteLink Link );
        void                            continueReveal();
        void                            restore( Node& Folder );
        void                            startFind();
        void                            endFind();
        void                            addFound( const std::vector< RemoteFound >& Items );
        void                            erase( Node& Folder, const std::function< bool( const Node& ) >& Drop );
        void                            each( Node& Folder, const std::function< void( Node& ) >& Visit );

        std::unique_ptr< Node >         places_;        // 자식이 자리다
        std::unique_ptr< Node >         empty_;         // 뿌리를 바꾸는 동안의 빈 트리
        std::unique_ptr< Node >         root_;          // 워크스페이스 폴더
        std::unique_ptr< Node >         found_;         // 받는 쪽에서 찾은 결과. 범위 폴더 대신 보인다
        Node*                           top_ = nullptr;
        std::vector< std::shared_ptr< Station > > stations_;
        std::shared_ptr< Station >      base_;
        Options                         options_;
        NameMatcher                     matcher_;
        QString                         scope_;
        std::shared_ptr< std::stop_source > finding_;
        QTimer                          findDelay_;
        int                             matches_ = 0;
        bool                            local_ = false;     // 받는 쪽이 찾지 못해 읽은 항목 안에서 찾는다
        QString                         reveal_;
        QSet< QString >                 restore_;
        QStringList                     before_;        // 필터를 걸기 전에 펼쳐 있던 폴더
        QStringList                     placesOpen_;    // 워크스페이스를 열기 전에 펼쳐 있던 자리
        QList< std::shared_ptr< struct RemoteLoad > > queue_;
        QHash< QString, int >           running_;
        QTimer                          poll_;
        QTimer                          settle_;            // 감시를 고르는 일을 모아서 한 번에
        int                             watched_ = 0;
        bool                            shown_ = true;
        bool                            active_ = true;
        quint64                         pass_ = 0;
        mutable QHash< QString, QIcon > icons_;
        std::unique_ptr< Node >         draft_;
    };
}
