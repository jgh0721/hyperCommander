#include "stdafx.h"
#include "processModel.hpp"

/// 고유 라이브러리
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/systemSessionService.hpp"

/// 내부 라이브러리
#include "UniqueLibs/nativeIconExtractor.hpp"

/// 프레임워크
#include <QApplication>
#include <QIconEngine>
#include <QFileInfo>
#include <QStyle>

#include <algorithm>
#include <functional>

namespace hc::sys {

namespace {
constexpr int HistoryLength = 60;

void Push( QVector<float>& History, float Value )
{
    if( History.size() >= HistoryLength )
        History.removeFirst();
    History.append( Value );
}

// Qtitan reserves the width reported by actualSize() when laying out the process name.
class ProcessListIcon final : public QIconEngine
{
public:
    explicit ProcessListIcon( const QIcon& Source ) : source_( Source ) {}

    ProcessListIcon* clone() const override { return new ProcessListIcon( *this ); }

    QSize actualSize( const QSize& Size, QIcon::Mode, QIcon::State ) override
    {
        return Size.boundedTo( QSize( 16, 16 ) );
    }

    void paint( QPainter* Painter, const QRect& Rect, QIcon::Mode Mode, QIcon::State State ) override
    {
        source_.paint( Painter, Rect, Qt::AlignCenter, Mode, State );
    }

private:
    QIcon source_;
};

QIcon GenericIcon( bool System )
{
    static const QIcon Program( new ProcessListIcon( QApplication::style()->standardIcon( QStyle::SP_FileIcon ) ) );
    static const QIcon Machine( new ProcessListIcon( QApplication::style()->standardIcon( QStyle::SP_ComputerIcon ) ) );
    return System ? Machine : Program;
}
} // namespace

ProcessTreeModel::ProcessTreeModel( QObject* Parent )
    : QAbstractItemModel( Parent ), settings_( Settings::Load() ), currentSid_( QString::fromStdWString( hc::system::CurrentUserSid() ) )
{
    updateColors();
}

void ProcessTreeModel::updateColors()
{
    for( int Index = 0; Index < 8; ++Index )
        colors_[Index] = CategoryColor( Category( Index ), settings_.colors );
    dim_ = DimColor();
}

ProcessTreeModel::~ProcessTreeModel() = default;

void ProcessTreeModel::SetSettings( const Settings& Value )
{
    const bool Interrupts = settings_.showInterrupts != Value.showInterrupts;
    settings_ = Value;
    if( Interrupts && interrupts_ && !Value.showInterrupts && interrupts_->parent )
        detach( interrupts_.get() );
    RefreshColors();
}

void ProcessTreeModel::SetServices( const QHash<quint32, QStringList>& ByPid )
{
    QSet<quint32> Changed;
    for( auto It = ByPid.cbegin(); It != ByPid.cend(); ++It )
        if( services_.value( It.key() ) != It.value() ) Changed.insert( It.key() );
    for( auto It = services_.cbegin(); It != services_.cend(); ++It )
        if( !ByPid.contains( It.key() ) ) Changed.insert( It.key() );
    services_ = ByPid;
    if( Changed.isEmpty() )
        return;
    QVector<hc::system::ProcessKey> Updated;
    emit sigBatchStarted();
    for( const auto Pid : Changed )
        if( auto* Node = byPid_.value( Pid ); Node && Node->row >= 0 )
        {
            ++Node->detailsRevision;
            Updated.append( Node->key );
            emit dataChanged( indexOfNode( Node, 0 ), indexOfNode( Node, ColumnCount - 1 ) );
        }
    emit sigBatchFinished();
    if( !Updated.isEmpty() ) emit sigDetailsLoaded( Updated );
}

void ProcessTreeModel::RefreshColors()
{
    updateColors();
    emit sigBatchStarted();
    std::function<void( const ProcessNode* )> Notify = [&]( const ProcessNode* Parent ) {
        const auto& List = siblings( Parent );
        if( List.isEmpty() )
            return;
        emit dataChanged( createIndex( 0, 0, List.first() ), createIndex( int( List.size() ) - 1, ColumnCount - 1, List.last() ),
                          { Qt::BackgroundRole, Qt::ForegroundRole } );
        for( const auto* Child : List )
            if( !Child->children.isEmpty() )
                Notify( Child );
    };
    Notify( nullptr );
    emit sigBatchFinished();
}

QModelIndex ProcessTreeModel::index( int Row, int Column, const QModelIndex& Parent ) const
{
    if( Column < 0 || Column >= ColumnCount || ( Parent.isValid() && Parent.column() != 0 ) )
        return {};
    const auto* Owner = Parent.isValid() ? static_cast<const ProcessNode*>( Parent.internalPointer() ) : nullptr;
    const auto& List = siblings( Owner );
    if( Row < 0 || Row >= List.size() )
        return {};
    return createIndex( Row, Column, List[Row] );
}

QModelIndex ProcessTreeModel::indexOfNode( const ProcessNode* Node, int Column ) const
{
    if( !Node )
        return {};
    return createIndex( Node->row, Column, const_cast<ProcessNode*>( Node ) );
}

QModelIndex ProcessTreeModel::parent( const QModelIndex& Child ) const
{
    if( !Child.isValid() )
        return {};
    const auto* Node = static_cast<const ProcessNode*>( Child.internalPointer() );
    return Node && Node->parent ? indexOfNode( Node->parent ) : QModelIndex{};
}

int ProcessTreeModel::rowCount( const QModelIndex& Parent ) const
{
    if( Parent.isValid() && Parent.column() != 0 )
        return 0;
    const auto* Owner = Parent.isValid() ? static_cast<const ProcessNode*>( Parent.internalPointer() ) : nullptr;
    return int( siblings( Owner ).size() );
}

int ProcessTreeModel::columnCount( const QModelIndex& ) const { return ColumnCount; }

Qt::ItemFlags ProcessTreeModel::flags( const QModelIndex& Index ) const
{
    return Index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
}

const ProcessNode* ProcessTreeModel::Node( const QModelIndex& Index ) const
{
    return Index.isValid() ? static_cast<const ProcessNode*>( Index.internalPointer() ) : nullptr;
}

const ProcessNode* ProcessTreeModel::Find( const hc::system::ProcessKey& Key ) const
{
    const auto Found = nodes_.find( Key );
    return Found != nodes_.end() ? Found->second.get() : nullptr;
}

QModelIndex ProcessTreeModel::IndexOf( const hc::system::ProcessKey& Key, int Column ) const
{
    return indexOfNode( Find( Key ), Column );
}

QVector<const ProcessNode*> ProcessTreeModel::Descendants( const hc::system::ProcessKey& Root ) const
{
    QVector<const ProcessNode*> Result;
    const auto* Start = Find( Root );
    if( !Start )
        return Result;
    std::function<void( const ProcessNode* )> Visit = [&]( const ProcessNode* Node ) {
        for( const auto* Child : Node->children )
            if( !Child->pseudo && !Child->exiting )
                Visit( Child );
        Result.append( Node );
    };
    if( flat_ )
    {
        // 목록 모드에서도 부모 PID 관계로 하위를 찾는다.
        std::function<void( const ProcessNode* )> Walk = [&]( const ProcessNode* Node ) {
            for( const auto& [Key, Item] : nodes_ )
                if( !Item->pseudo && !Item->exiting && Item->sample.parentPid == Node->key.pid && Item->key.createTime >= Node->key.createTime && Item.get() != Node )
                    Walk( Item.get() );
            Result.append( Node );
        };
        Walk( Start );
        return Result;
    }
    Visit( Start );
    return Result;
}

Category ProcessTreeModel::CategoryOf( const ProcessNode& Node ) const
{
    if( Node.pseudo || Node.key.pid <= 4 )
        return Category::System;
    if( Node.exiting )
        return Category::Exiting;
    if( Node.newCycles > 0 )
        return Category::New;
    if( Node.sample.suspended )
        return Category::Suspended;
    if( ( servicesPid_ && Node.sample.parentPid == servicesPid_ ) || services_.contains( Node.key.pid ) )
        return Category::Service;
    if( Node.packaged )
        return Category::Packaged;
    if( !Node.userSid.isEmpty() && Node.userSid == currentSid_ )
        return Category::Own;
    return Category::None;
}

ProcessNode* ProcessTreeModel::desiredParent( const ProcessNode* Node ) const
{
    if( flat_ )
        return nullptr;
    if( Node->pseudo )
        return byPid_.value( 0 );
    if( Node->key.pid == 0 || Node->sample.parentPid == 0 )
        return nullptr;
    auto* Parent = byPid_.value( Node->sample.parentPid );
    // 부모가 끝나 PID가 재사용되었으면 최상위로 올린다(생성 시각이 자식보다 늦은 부모).
    if( !Parent || Parent == Node || Parent->exiting || Parent->key.createTime > Node->key.createTime )
        return nullptr;
    for( auto* Up = Parent; Up; Up = Up->parent )
        if( Up == Node )
            return nullptr;
    return Parent;
}

void ProcessTreeModel::detach( ProcessNode* Node )
{
    auto& List = siblings( Node->parent );
    const int Row = Node->row;
    if( Row < 0 || Row >= List.size() || List[Row] != Node )
        return;
    beginRemoveRows( indexOfNode( Node->parent ), Row, Row );
    List.removeAt( Row );
    for( int Index = Row; Index < List.size(); ++Index )
        List[Index]->row = Index;
    endRemoveRows();
    Node->parent = nullptr;
    Node->row = -1;
}

void ProcessTreeModel::attach( ProcessNode* Node, ProcessNode* Parent )
{
    auto& List = siblings( Parent );
    const int Row = int( List.size() );
    beginInsertRows( indexOfNode( Parent ), Row, Row );
    List.append( Node );
    Node->parent = Parent;
    Node->row = Row;
    endInsertRows();
}

void ProcessTreeModel::removeNode( ProcessNode* Node )
{
    // 자식은 최상위로 올린다(부모가 끝난 프로세스와 같은 규칙).
    const auto Children = Node->children;
    for( auto* Child : Children )
    {
        detach( Child );
        attach( Child, nullptr );
    }
    detach( Node );
    if( byPid_.value( Node->key.pid ) == Node )
        byPid_.remove( Node->key.pid );
    nodes_.erase( Node->key );
}

void ProcessTreeModel::SetFlat( bool Flat )
{
    if( flat_ == Flat )
        return;
    beginResetModel();
    flat_ = Flat;
    roots_.clear();
    for( auto& [Key, Node] : nodes_ )
    {
        Node->children.clear();
        Node->parent = nullptr;
    }
    if( interrupts_ )
    {
        interrupts_->children.clear();
        interrupts_->parent = nullptr;
        interrupts_->row = -1;
    }
    QVector<ProcessNode*> Ordered;
    for( auto& [Key, Node] : nodes_ )
        Ordered.append( Node.get() );
    std::sort( Ordered.begin(), Ordered.end(), []( const ProcessNode* L, const ProcessNode* R ) { return L->key.createTime < R->key.createTime; } );
    if( interrupts_ && settings_.showInterrupts && !flat_ )
        Ordered.append( interrupts_.get() );
    for( auto* Node : Ordered )
    {
        auto* Parent = desiredParent( Node );
        auto& List = siblings( Parent );
        Node->parent = Parent;
        Node->row = int( List.size() );
        List.append( Node );
    }
    endResetModel();
}

QString ProcessTreeModel::DescriptionText( const ProcessNode& Node ) const
{
    if( Node.name.compare( "svchost.exe", Qt::CaseInsensitive ) != 0 ) return Node.description;
    const auto Names = Services( Node.key.pid );
    if( Names.isEmpty() ) return Node.description;
    return ( Node.description.isEmpty() ? Node.name : Node.description ) + " (" + Names.join( ", " ) + ")";
}

QString ProcessTreeModel::searchText( const ProcessNode& Node ) const
{
    return Node.name + '\n' + DescriptionText( Node ) + '\n' + Node.commandLine + '\n' + Node.user + '\n'
           + QString::number( Node.key.pid );
}

void ProcessTreeModel::Apply( const hc::system::Snapshot& Value )
{
    emit sigBatchStarted();
    totals_ = Value.totals;
    QSet<ProcessNode*> Seen;
    QVector<ProcessNode*> Created;
    for( const auto& Entry : Value.processes )
    {
        const auto& Key = Entry.sample.key;
        auto Found = nodes_.find( Key );
        ProcessNode* Node = nullptr;
        if( Found == nodes_.end() )
        {
            auto Item = std::make_unique<ProcessNode>();
            Item->key = Key;
            Item->name = QString::fromStdWString( hc::system::ProcessDisplayName( Entry.sample ) );
            Item->newCycles = firstApply_ ? 0 : settings_.highlightCycles;
            Item->row = -1;
            Node = Item.get();
            nodes_.emplace( Key, std::move( Item ) );
            Created.append( Node );
        }
        else
        {
            Node = Found->second.get();
            // 보이는 값이 바뀐 행만 알린다. 대부분의 프로세스는 한 표본 동안 그대로다.
            const auto& Old = Node->sample;
            const auto Mark = [Node]( Column Key, bool Changed ) {
                if( Changed ) Node->changedColumns |= quint32( 1 ) << Key;
            };
            // 작은 변화도 누적되면 표시 경계를 넘는다. 정렬은 표시 문자열과 무관하게 원시 값을 쓴다.
            Mark( Cpu, Node->cpu != Entry.cpu );
            Mark( Io, Node->io != Entry.ioPerSec );
            Mark( PrivateBytes, Old.privateBytes != Entry.sample.privateBytes );
            Mark( WorkingSet, Old.workingSet != Entry.sample.workingSet );
            Mark( Threads, Old.threadCount != Entry.sample.threadCount );
            Mark( Handles, Old.handleCount != Entry.sample.handleCount );
            Mark( Session, Old.sessionId != Entry.sample.sessionId );
            Mark( Priority, !Node->priorityClass && Old.basePriority != Entry.sample.basePriority );
            Node->styleChanged = Node->newCycles == 1 || Old.suspended != Entry.sample.suspended;
            if( Node->newCycles > 0 )
                --Node->newCycles;
        }
        Node->sample = Entry.sample;
        Node->cpu = Entry.cpu;
        Node->io = Entry.ioPerSec;
        if( !Value.baseline )
        {
            Push( Node->cpuHistory, float( std::max( 0.0, Entry.cpu ) ) );
            Push( Node->privateHistory, float( Entry.sample.privateBytes ) );
            if( Entry.ioPerSec >= 0 ) Push( Node->ioHistory, float( Entry.ioPerSec ) );
            else Node->ioHistory.clear();
        }
        else Node->ioHistory.clear();
        Seen.insert( Node );
        if( Entry.sample.imageName.size() == 12 && _wcsicmp( Entry.sample.imageName.c_str(), L"services.exe" ) == 0 )
            servicesPid_ = Key.pid;
    }
    // 끝난 프로세스는 강조 주기 동안 남긴 뒤 지운다.
    QVector<ProcessNode*> Removed;
    for( auto& [Key, Node] : nodes_ )
    {
        if( Seen.contains( Node.get() ) )
            continue;
        if( !Node->exiting )
        {
            Node->changedColumns |= quint32( 1 ) << Cpu;
            Node->styleChanged = true;
            Node->exiting = true;
            Node->exitCycles = settings_.highlightCycles;
            Node->cpu = -1.0;
        }
        else
            --Node->exitCycles;
        if( Node->exitCycles <= 0 )
            Removed.append( Node.get() );
    }
    for( auto* Node : Removed )
        removeNode( Node );
    for( auto* Node : Created )
        if( !byPid_.contains( Node->key.pid ) || byPid_.value( Node->key.pid )->exiting )
            byPid_.insert( Node->key.pid, Node );
    for( auto& [Key, Node] : nodes_ )
        if( !Node->exiting )
            byPid_.insert( Key.pid, Node.get() );
    // 부모가 먼저 붙도록 생성 시각 순서로 붙인다.
    std::sort( Created.begin(), Created.end(), []( const ProcessNode* L, const ProcessNode* R ) { return L->key.createTime < R->key.createTime; } );
    for( auto* Node : Created )
        attach( Node, desiredParent( Node ) );
    if( settings_.showInterrupts && !flat_ )
    {
        if( !interrupts_ )
        {
            interrupts_ = std::make_unique<ProcessNode>();
            interrupts_->pseudo = true;
            interrupts_->row = -1;
            interrupts_->description = tr( "하드웨어 인터럽트·DPC" );
        }
        const double CpuValue = Value.baseline ? -1.0 : totals_.interruptCpu;
        if( interrupts_->cpu != CpuValue ) interrupts_->changedColumns |= quint32( 1 ) << Cpu;
        interrupts_->cpu = CpuValue;
        if( !Value.baseline )
            Push( interrupts_->cpuHistory, float( totals_.interruptCpu ) );
        if( !interrupts_->parent && byPid_.value( 0 ) )
            attach( interrupts_.get(), byPid_.value( 0 ) );
    }
    // 값이 바뀐 행만 이어진 구간으로 묶어 알린다.
    emitDirty( nullptr );
    emit sigBatchFinished();
    QVector<hc::system::ProcessKey> Keys;
    for( const auto* Node : Created )
        Keys.append( Node->key );
    firstApply_ = false;
    if( !Keys.isEmpty() )
    {
        emit sigNodesInserted( Keys );
        RequestDetails( Keys );
    }
    emit sigTotalsChanged();
}

void ProcessTreeModel::emitDirty( const ProcessNode* Parent )
{
    const auto& List = siblings( Parent );
    for( int First = 0; First < List.size(); )
    {
        const auto Mask = List[First]->changedColumns;
        if( !Mask ) { ++First; continue; }
        int Last = First;
        while( Last + 1 < List.size() && List[Last + 1]->changedColumns == Mask ) ++Last;
        // 숫자 표본이 바뀐 열만 다시 그린다. 이름과 다른 정렬 키는 유지한다.
        for( int Col = 0; Col < ColumnCount; )
        {
            if( !( Mask & ( quint32( 1 ) << Col ) ) ) { ++Col; continue; }
            const int Start = Col++;
            while( Col < ColumnCount && ( Mask & ( quint32( 1 ) << Col ) ) ) ++Col;
            emit dataChanged( createIndex( First, Start, List[First] ), createIndex( Last, Col - 1, List[Last] ), { Qt::DisplayRole, SortRole } );
        }
        First = Last + 1;
    }
    for( auto* Child : List )
    {
        Child->changedColumns = 0;
        if( std::exchange( Child->styleChanged, false ) )
            emit dataChanged( indexOfNode( Child, 0 ), indexOfNode( Child, ColumnCount - 1 ),
                              { Qt::ForegroundRole, Qt::BackgroundRole, CategoryRole } );
        if( !Child->children.isEmpty() )
            emitDirty( Child );
    }
}

void ProcessTreeModel::RequeryRestricted()
{
    QVector<hc::system::ProcessKey> Keys;
    for( auto& [Key, Node] : nodes_ )
        if( Node->detailsLoaded && Key.pid > 4 && ( !Node->opened || Node->userSid.isEmpty() ) )
        {
            Node->detailsRequested = false;
            Keys.append( Key );
        }
    RequestDetails( Keys );
}

void ProcessTreeModel::RequestDetails( const QVector<hc::system::ProcessKey>& Keys )
{
    for( const auto& Key : Keys )
    {
        auto Found = nodes_.find( Key );
        if( Found == nodes_.end() || Found->second->detailsRequested || Key.pid <= 4 )
            continue;
        Found->second->detailsRequested = true;
        pendingDetails_.append( Key );
    }
    startDetails();
}

void ProcessTreeModel::startDetails()
{
    if( detailsPaused_ || detailsRunning_ || pendingDetails_.isEmpty() )
        return;
    detailsRunning_ = true;
    const auto Batch = pendingDetails_.mid( 0, 48 );
    pendingDetails_.remove( 0, Batch.size() );
    QSet<QString> KnownIcons;
    for( auto It = icons_.cbegin(); It != icons_.cend(); ++It )
        KnownIcons.insert( It.key() );
    RunAsync( this,
              [Batch, KnownIcons, Versions = versions_] {
                  QVector<DetailResult> Results;
                  QSet<QString> Extracted = KnownIcons;
                  for( const auto& Key : Batch )
                  {
                      DetailResult Result;
                      Result.key = Key;
                      Result.found = ReadProcessDetails( Key, Result.details );
                      if( Result.found && !Result.details.imagePath.empty() )
                      {
                          const auto Path = QString::fromStdWString( Result.details.imagePath );
                          // 모델마다 작업자가 한 번에 한 배치만 읽는다. 탭을 닫아도 마지막 배치까지 캐시를 유지한다.
                          const QFileInfo File( Path );
                          const auto Modified = File.lastModified().toMSecsSinceEpoch();
                          const auto Cached = Versions->constFind( Path );
                          if( Cached != Versions->cend() && Modified && Cached->modified == Modified && Cached->size == File.size() )
                              Result.version = Cached->info;
                          else if( hc::system::ReadVersionInfo( Result.details.imagePath, Result.version ) && Modified )
                          {
                              if( Versions->size() >= 1024 ) Versions->clear();
                              Versions->insert( Path, CachedVersion{ File.size(), Modified, Result.version } );
                          }
                          if( !Extracted.contains( Path.toLower() ) )
                          {
                              hc::icons::Request Request;
                              Request.kind_ = hc::icons::Kind::Item;
                              Request.path_ = Path;
                              Request.pixels_ = 32;
                              Result.icon = hc::icons::ExtractNativeIcon( Request ).image_;
                              Extracted.insert( Path.toLower() );
                          }
                      }
                      Results.append( std::move( Result ) );
                  }
                  return Results;
              },
              [this, Generation = AdminSession().Generation()]( const QVector<DetailResult>& Results ) {
                  applyDetails( Results );
                  if( Generation != AdminSession().Generation() && AdminSessionConnected() ) RequeryRestricted();
                  detailsRunning_ = false;
                  startDetails();
              } );
}

void ProcessTreeModel::applyDetails( const QVector<DetailResult>& Results )
{
    emit sigBatchStarted();
    QVector<hc::system::ProcessKey> Updated;
    for( const auto& Result : Results )
    {
        auto Found = nodes_.find( Result.key );
        if( Found == nodes_.end() )
            continue;
        auto* Node = Found->second.get();
        Updated.append( Node->key );
        ++Node->detailsRevision;
        Node->detailsLoaded = true;
        Node->opened = Result.found && Result.details.opened;
        if( Result.found )
        {
            const auto& Details = Result.details;
            Node->image = QString::fromStdWString( Details.imagePath );
            Node->commandLine = QString::fromStdWString( Details.commandLine );
            Node->user = QString::fromStdWString( Details.userName );
            Node->userSid = QString::fromStdWString( Details.userSid );
            Node->integrity = Details.integrity;
            Node->priorityClass = Details.priorityClass;
            Node->elevated = Details.elevated;
            Node->wow64 = Details.wow64;
            Node->packaged = Details.packaged;
            Node->package = QString::fromStdWString( Details.packageName );
            Node->critical = Details.critical;
            Node->protectedProcess = Details.protectedProcess;
            Node->description = QString::fromStdWString( Result.version.description );
            Node->company = QString::fromStdWString( Result.version.company );
            Node->version = QString::fromStdWString( Result.version.version );
            const auto IconKey = Node->image.toLower();
            if( !Result.icon.isNull() )
            {
                const QIcon Detail( QPixmap::fromImage( Result.icon ) );
                icons_.insert( IconKey, { Detail, QIcon( new ProcessListIcon( Detail ) ) } );
            }
            const auto Icons = icons_.value( IconKey );
            Node->icon = Icons.detail;
            Node->listIcon = Icons.list;
        }
        if( Node->row >= 0 )
            emit dataChanged( indexOfNode( Node, 0 ), indexOfNode( Node, ColumnCount - 1 ) );
    }
    emit sigBatchFinished();
    if( !Updated.isEmpty() ) emit sigDetailsLoaded( Updated );
}

QVariant ProcessTreeModel::headerData( int Section, Qt::Orientation Orientation, int Role ) const
{
    if( Orientation != Qt::Horizontal || Role != Qt::DisplayRole )
        return {};
    switch( Section )
    {
        case Name:         return tr( "프로세스" );
        case Pid:          return tr( "PID" );
        case Cpu:          return tr( "CPU" );
        case PrivateBytes: return tr( "개인 바이트" );
        case WorkingSet:   return tr( "작업 집합" );
        case User:         return tr( "사용자" );
        case Description:  return tr( "설명" );
        case Company:      return tr( "회사" );
        case Threads:      return tr( "스레드" );
        case Handles:      return tr( "핸들" );
        case Session:      return tr( "세션" );
        case Priority:     return tr( "우선순위" );
        case Integrity:    return tr( "무결성" );
        case CommandLine:  return tr( "명령줄" );
        case ImagePath:    return tr( "이미지 경로" );
        case Io:           return tr( "I/O" );
        default:           return {};
    }
}

QVariant ProcessTreeModel::data( const QModelIndex& Index, int Role ) const
{
    const auto* Node = this->Node( Index );
    if( !Node )
        return {};
    const int Column = Index.column();
    switch( Role )
    {
        case Qt::DisplayRole:
        case Qt::EditRole:
            if( Node->pseudo )
            {
                if( Column == Name ) return tr( "Interrupts" );
                if( Column == Cpu ) return FormatCpu( Node->cpu );
                if( Column == Description ) return Node->description;
                return {};
            }
            switch( Column )
            {
                case Name:         return Node->name;
                case Pid:          return QString::number( Node->key.pid );
                case Cpu:          return FormatCpu( Node->cpu );
                case PrivateBytes: return Node->key.pid == 0 ? QString{} : FormatBytes( Node->sample.privateBytes );
                case WorkingSet:   return Node->key.pid == 0 ? QString{} : FormatBytes( Node->sample.workingSet );
                case User:         return Node->user;
                case Description:  return Node->key.pid == 4 ? tr( "NT Kernel & System" ) : DescriptionText( *Node );
                case Company:      return Node->company;
                case Threads:      return QString::number( Node->sample.threadCount );
                case Handles:      return QString::number( Node->sample.handleCount );
                case Session:      return QString::number( Node->sample.sessionId );
                case Priority:     return Node->priorityClass ? PriorityText( Node->priorityClass ) : QString::number( Node->sample.basePriority );
                case Integrity:    return IntegrityText( Node->integrity );
                case CommandLine:  return Node->commandLine;
                case ImagePath:    return Node->image;
                case Io:           return FormatRate( Node->io );
                default:           return {};
            }
        case SortRole:
            switch( Column )
            {
                case Pid:          return qlonglong( Node->key.pid );
                case Cpu:          return Node->cpu;
                case PrivateBytes: return qulonglong( Node->sample.privateBytes );
                case WorkingSet:   return qulonglong( Node->sample.workingSet );
                case Threads:      return qulonglong( Node->sample.threadCount );
                case Handles:      return qulonglong( Node->sample.handleCount );
                case Session:      return qulonglong( Node->sample.sessionId );
                case Io:           return Node->io;
                case Name:         return Node->pseudo ? QString() : Node->name.toLower();
                default:           return data( Index, Qt::DisplayRole ).toString().toLower();
            }
        case Qt::TextAlignmentRole:
            switch( Column )
            {
                case Pid: case Cpu: case PrivateBytes: case WorkingSet: case Threads: case Handles: case Session: case Io:
                    return int( Qt::AlignRight | Qt::AlignVCenter );
                default: return int( Qt::AlignLeft | Qt::AlignVCenter );
            }
        // 명령줄과 경로는 코드 글꼴로 그린다. 글자 폭이 고르면 행끼리 어디가 다른지 눈에 띈다.
        case Qt::FontRole:
            return Column == CommandLine || Column == ImagePath ? QVariant( hc::theme::CodeFont() ) : QVariant();
        case Qt::DecorationRole:
            if( Column != Name ) return {};
            if( !Node->listIcon.isNull() ) return Node->listIcon;
            return GenericIcon( Node->pseudo || Node->key.pid <= 4 || Node->protectedProcess );
        case Qt::BackgroundRole:
        {
            const auto& Color = colors_[int( CategoryOf( *Node ) )];
            return Color.isValid() ? QVariant( Color ) : QVariant();
        }
        case Qt::ForegroundRole:
            if( Node->sample.suspended && !Node->exiting ) return dim_;
            return {};
        case Qt::ToolTipRole:
        {
            if( Column != Name || Node->pseudo ) return {};
            QStringList Lines;
            if( !Node->image.isEmpty() ) Lines << Node->image;
            if( !Node->commandLine.isEmpty() ) Lines << tr( "명령줄: %1" ).arg( Node->commandLine.left( 1024 ) );
            const auto Hosted = services_.value( Node->key.pid );
            if( !Hosted.isEmpty() ) Lines << tr( "서비스: %1" ).arg( Hosted.join( ", " ) );
            if( Node->detailsLoaded && !Node->opened ) Lines << tr( "표준 권한으로 상세 정보를 읽을 수 없습니다." );
            return Lines.join( '\n' );
        }
        case PidRole:        return qulonglong( Node->key.pid );
        case CreateTimeRole: return QString::number( Node->key.createTime );
        case CategoryRole:   return int( CategoryOf( *Node ) );
        case ImagePathRole:  return Node->image;
        case SearchRole:     return Node->pseudo ? QString{} : searchText( *Node );
        case DimRole:        return false;
        default:             return {};
    }
}

/////////////////////////////////////////////////////////////////////////////
/// ProcessFilterProxy

ProcessFilterProxy::ProcessFilterProxy( QObject* Parent ) : QSortFilterProxyModel( Parent )
{
    setRecursiveFilteringEnabled( true );
    // 매 표본의 값 변경으로 다시 거르지 않는다. 입력이나 일치하는 행이 바뀔 때만 다시 거른다.
    setDynamicSortFilter( false );
}

void ProcessFilterProxy::setSourceModel( QAbstractItemModel* Model )
{
    for( const auto& Connection : connections_ ) disconnect( Connection );
    connections_.clear();
    matches_.clear();
    visibleCount_ = -1;
    if( Model )
    {
        // 프록시가 새 행을 평가하기 전에 캐시를 채운다. 노드 삭제 시 주소도 즉시 지운다.
        connections_ << connect( Model, &QAbstractItemModel::rowsInserted, this,
            [this, Model]( const QModelIndex& Parent, int First, int Last ) {
                visibleCount_ = -1;
                if( !Filtering() ) return;
                for( int I = First; I <= Last; ++I ) topologyChanged_ |= updateMatch( Model->index( I, 0, Parent ) );
            } );
        connections_ << connect( Model, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this, Model]( const QModelIndex& Parent, int First, int Last ) {
                visibleCount_ = -1;
                for( int I = First; I <= Last; ++I )
                    topologyChanged_ |= matches_.remove( static_cast<const ProcessNode*>( Model->index( I, 0, Parent ).internalPointer() ) );
            } );
        if( auto* Processes = qobject_cast<ProcessTreeModel*>( Model ) )
            connections_ << connect( Processes, &ProcessTreeModel::sigBatchFinished, this, [this] {
                if( std::exchange( topologyChanged_, false ) && Filtering() && keepAncestors_ ) invalidateFilter();
            } );
        connections_ << connect( Model, &QAbstractItemModel::modelReset, this, &ProcessFilterProxy::rebuild );
        connections_ << connect( Model, &QObject::destroyed, this, [this] { matches_.clear(); visibleCount_ = -1; } );
    }
    QSortFilterProxyModel::setSourceModel( Model );
    rebuild();
    invalidateFilter();
}

bool ProcessFilterProxy::updateMatch( const QModelIndex& Index )
{
    const auto* Node = static_cast<const ProcessNode*>( Index.internalPointer() );
    if( !Node ) return false;
    if( owned( Index ) && Matches( Index ) )
    {
        if( matches_.contains( Node ) ) return false;
        matches_.insert( Node );
        return true;
    }
    return matches_.remove( Node );
}

void ProcessFilterProxy::rebuild()
{
    visibleCount_ = -1;
    matches_.clear();
    if( !Filtering() || !sourceModel() ) return;
    const auto Walk = [&]( auto&& Self, const QModelIndex& Parent ) -> void {
        const int Rows = sourceModel()->rowCount( Parent );
        for( int Row = 0; Row < Rows; ++Row )
        {
            const auto Index = sourceModel()->index( Row, 0, Parent );
            updateMatch( Index );
            Self( Self, Index );
        }
    };
    Walk( Walk, {} );
}

bool ProcessFilterProxy::RefreshDetails( const QVector<hc::system::ProcessKey>& Keys )
{
    if( !Filtering() || ( !ownOnly_ && !( scopes_ & ( ScopeDescription | ScopeCommandLine | ScopeUser ) ) ) ) return false;
    auto* Model = qobject_cast<ProcessTreeModel*>( sourceModel() );
    if( !Model ) return false;
    bool Changed = false;
    for( const auto& Key : Keys ) Changed |= updateMatch( Model->IndexOf( Key ) );
    if( Changed )
    {
        visibleCount_ = -1;
        invalidateFilter();
    }
    return Changed;
}

bool ProcessFilterProxy::SetText( const QString& Text )
{
    const auto Next = Text.trimmed();
    if( text_ == Next ) return false;
    const bool PreviouslyFiltered = Filtering();
    const auto Old = std::move( matches_ );
    text_ = Next;
    rebuild();
    if( PreviouslyFiltered == Filtering() && Old == matches_ ) return false;
    invalidateFilter();
    return true;
}

void ProcessFilterProxy::SetScopes( int Scopes )
{
    if( scopes_ == Scopes )
        return;
    scopes_ = Scopes ? Scopes : ScopeName;
    rebuild();
    invalidateFilter();
}

void ProcessFilterProxy::SetKeepAncestors( bool Keep )
{
    if( keepAncestors_ == Keep )
        return;
    keepAncestors_ = Keep;
    visibleCount_ = -1;
    setRecursiveFilteringEnabled( Keep );
    invalidateFilter();
}

bool ProcessFilterProxy::Matches( const QModelIndex& SourceIndex ) const
{
    if( text_.isEmpty() )
        return true;
    const auto* Model = qobject_cast<const ProcessTreeModel*>( sourceModel() );
    const auto* Node = Model ? Model->Node( SourceIndex.siblingAtColumn( 0 ) ) : nullptr;
    if( !Node || Node->pseudo )
        return false;
    if( ( scopes_ & ScopeName ) && Node->name.contains( text_, Qt::CaseInsensitive ) ) return true;
    if( ( scopes_ & ScopeDescription ) && Model->DescriptionText( *Node ).contains( text_, Qt::CaseInsensitive ) ) return true;
    if( ( scopes_ & ScopeCommandLine ) && Node->commandLine.contains( text_, Qt::CaseInsensitive ) ) return true;
    if( ( scopes_ & ScopeUser ) && Node->user.contains( text_, Qt::CaseInsensitive ) ) return true;
    if( ( scopes_ & ScopePid ) && QString::number( Node->key.pid ) == text_ ) return true;
    return false;
}

int ProcessFilterProxy::visibleMatches( const QModelIndex& Parent ) const
{
    int Count = rowCount( Parent );
    const int Rows = Count;
    for( int I = 0; I < Rows; ++I ) Count += visibleMatches( index( I, 0, Parent ) );
    return Count;
}

int ProcessFilterProxy::MatchCount() const
{
    if( text_.isEmpty() || !sourceModel() ) return 0;
    if( keepAncestors_ ) return int( matches_.size() );
    // 상위 유지 끔에서는 일치해도 탈락한 부모 아래의 행은 보이지 않는다.
    if( visibleCount_ < 0 ) visibleCount_ = visibleMatches( {} );
    return visibleCount_;
}

void ProcessFilterProxy::SetOwnOnly( bool OwnOnly )
{
    if( ownOnly_ == OwnOnly )
        return;
    ownOnly_ = OwnOnly;
    rebuild();
    invalidateFilter();
}

bool ProcessFilterProxy::owned( const QModelIndex& SourceIndex ) const
{
    if( !ownOnly_ )
        return true;
    const auto* Model = qobject_cast<const ProcessTreeModel*>( sourceModel() );
    const auto* Node = Model ? Model->Node( SourceIndex ) : nullptr;
    if( !Node )
        return true;
    if( Node->pseudo )
        return false;
    return !Node->detailsLoaded || ( !Node->userSid.isEmpty() && Node->userSid == Model->CurrentSid() );
}

bool ProcessFilterProxy::filterAcceptsRow( int Row, const QModelIndex& Parent ) const
{
    return !Filtering() || matches_.contains( static_cast<const ProcessNode*>( sourceModel()->index( Row, 0, Parent ).internalPointer() ) );
}

QVariant ProcessFilterProxy::data( const QModelIndex& Index, int Role ) const
{
    if( ( !text_.isEmpty() || ownOnly_ ) && keepAncestors_ && ( Role == Qt::ForegroundRole || Role == Qt::BackgroundRole )
        && !matches_.contains( static_cast<const ProcessNode*>( mapToSource( Index ).internalPointer() ) ) )
        return Role == Qt::ForegroundRole ? QVariant( DimColor() ) : QVariant();
    return QSortFilterProxyModel::data( Index, Role );
}

} // namespace hc::sys
