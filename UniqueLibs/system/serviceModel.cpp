#include "stdafx.h"
#include "serviceModel.hpp"

/// 고유 라이브러리
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/systemSessionService.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 프레임워크
#include <QApplication>
#include <QStyle>

/// 플랫폼
#include <winsvc.h>

namespace hc::sys {

using hc::system::ServiceState;
using hc::system::StartType;

ServiceListModel::ServiceListModel( QObject* Parent ) : QAbstractTableModel( Parent ), settings_( Settings::Load() )
{
    configNotice_.setSingleShot( true );
    configNotice_.setInterval( 300 );
    connect( &configNotice_, &QTimer::timeout, this, [this] {
        emit sigCountsChanged();
        emit sigConfigLoaded();
    } );
}

int ServiceListModel::rowCount( const QModelIndex& Parent ) const { return Parent.isValid() ? 0 : int( rows_.size() ); }
int ServiceListModel::columnCount( const QModelIndex& Parent ) const { return Parent.isValid() ? 0 : ColumnCount; }

int ServiceListModel::IndexOfName( const QString& Name ) const { return index_.value( Name.toLower(), -1 ); }

bool ServiceListModel::IsProblem( const ServiceRow& Row ) const
{
    if( Row.status.state != ServiceState::Stopped || !Row.configLoaded || Row.trigger )
        return false;
    if( Row.start != StartType::Auto && !( Row.start == StartType::AutoDelayed && !settings_.problemExcludesDelayed ) )
        return false;
    return Row.status.win32ExitCode != 0;
}

int ServiceListModel::Count( Filter Value ) const
{
    if( !countsValid_ )
    {
        counts_.fill( 0 );
        counts_[int( Filter::All )] = int( rows_.size() );
        for( const auto& Row : rows_ )
        {
            counts_[int( Filter::Running )] += Row.status.state == ServiceState::Running;
            counts_[int( Filter::Stopped )] += Row.status.state == ServiceState::Stopped;
            counts_[int( Filter::Problem )] += IsProblem( Row );
            counts_[int( Filter::Disabled )] += Row.start == StartType::Disabled;
        }
        countsValid_ = true;
    }
    return size_t( Value ) < counts_.size() ? counts_[size_t( Value )] : 0;
}

QHash<quint32, QStringList> ServiceListModel::ServicesByPid() const
{
    QHash<quint32, QStringList> Result;
    for( const auto& Row : rows_ )
        if( Row.status.pid )
            Result[Row.status.pid].append( QString::fromStdWString( Row.status.name ) );
    return Result;
}

void ServiceListModel::Apply( std::vector<hc::system::ServiceStatusInfo> List )
{
    // 드라이버를 함께 보는지에 따라 이름 앞의 아이콘이 나타나거나 사라진다.
    const bool Drivers = std::any_of( List.begin(), List.end(), []( const auto& Item ) { return Item.driver; } );
    const bool IconsChanged = std::exchange( hasDrivers_, Drivers ) != Drivers;
    // 처음 채울 때는 한 번에 초기화한다. 행을 하나씩 넣으면 표가 행마다 다시 배치·정렬한다.
    if( rows_.isEmpty() )
    {
        beginResetModel();
        QStringList Added;
        for( auto& Info : List )
        {
            ServiceRow Item;
            Item.status = std::move( Info );
            index_.insert( QString::fromStdWString( Item.status.name ).toLower(), int( rows_.size() ) );
            Added.append( QString::fromStdWString( Item.status.name ) );
            rows_.append( std::move( Item ) );
        }
        countsValid_ = false;
        endResetModel();
        if( !Added.isEmpty() )
            ReloadConfig( Added );
        emit sigCountsChanged();
        return;
    }
    emit sigBatchStarted();
    bool Changed = false;
    QHash<QString, int> Incoming;
    for( int Index = 0; Index < int( List.size() ); ++Index )
        Incoming.insert( QString::fromStdWString( List[Index].name ).toLower(), Index );
    // 사라진 서비스: 뒤에서부터 지운다.
    for( int Row = int( rows_.size() ) - 1; Row >= 0; --Row )
    {
        if( Incoming.contains( QString::fromStdWString( rows_[Row].status.name ).toLower() ) )
            continue;
        Changed = true;
        beginRemoveRows( {}, Row, Row );
        rows_.removeAt( Row );
        endRemoveRows();
    }
    index_.clear();
    for( int Row = 0; Row < rows_.size(); ++Row )
        index_.insert( QString::fromStdWString( rows_[Row].status.name ).toLower(), Row );
    QStringList Added;
    for( auto& Info : List )
    {
        const auto Key = QString::fromStdWString( Info.name ).toLower();
        const int Row = index_.value( Key, -1 );
        if( Row >= 0 )
        {
            auto& Current = rows_[Row].status;
            const bool NameChanged = Current.displayName != Info.displayName;
            const bool StateChanged = Current.state != Info.state || Current.win32ExitCode != Info.win32ExitCode;
            const bool PidChanged = Current.pid != Info.pid;
            const bool TypeChanged = Current.type != Info.type;
            const bool DriverChanged = Current.driver != Info.driver;
            Changed |= NameChanged || StateChanged || PidChanged || TypeChanged || DriverChanged
                || Current.controlsAccepted != Info.controlsAccepted || Current.serviceExitCode != Info.serviceExitCode;
            if( NameChanged || Current.name != Info.name ) rows_[Row].search.clear();
            Current = std::move( Info );
            if( NameChanged )
                emit dataChanged( index( Row, DisplayName ), index( Row, DisplayName ), { Qt::DisplayRole, SortRole, SearchRole } );
            if( StateChanged )
                emit dataChanged( index( Row, State ), index( Row, State ), { Qt::DisplayRole, Qt::ToolTipRole, Qt::ForegroundRole, SortRole, StateRole, ProblemRole } );
            if( PidChanged )
                emit dataChanged( index( Row, Pid ), index( Row, Pid ), { Qt::DisplayRole, SortRole } );
            if( TypeChanged )
                emit dataChanged( index( Row, Type ), index( Row, Type ), { Qt::DisplayRole, SortRole } );
            if( DriverChanged ) {
                emit dataChanged( index( Row, Name ), index( Row, Name ), { Qt::DecorationRole } );
                emit dataChanged( index( Row, Account ), index( Row, Account ), { Qt::DisplayRole, SortRole } );
            }
            continue;
        }
        const int Insert = int( rows_.size() );
        beginInsertRows( {}, Insert, Insert );
        ServiceRow Item;
        Item.status = std::move( Info );
        rows_.append( std::move( Item ) );
        index_.insert( Key, Insert );
        endInsertRows();
        Added.append( QString::fromStdWString( rows_.last().status.name ) );
    }
    if( Changed || !Added.isEmpty() ) countsValid_ = false;
    if( IconsChanged && !rows_.isEmpty() ) emit dataChanged( index( 0, Name ), index( int( rows_.size() ) - 1, Name ), { Qt::DecorationRole } );
    emit sigBatchFinished();
    if( !Added.isEmpty() )
        ReloadConfig( Added );
    if( Changed || !Added.isEmpty() ) emit sigCountsChanged();
}

void ServiceListModel::ReloadMissingConfig()
{
    QStringList Names;
    for( const auto& Row : rows_ )
        if( !Row.configLoaded )
            Names.append( QString::fromStdWString( Row.status.name ) );
    if( !Names.isEmpty() )
        ReloadConfig( Names );
}

void ServiceListModel::ReloadConfig( const QStringList& Names )
{
    if( Names.isEmpty() )
        for( const auto& Row : rows_ )
            pendingConfig_.append( QString::fromStdWString( Row.status.name ) );
    else
        pendingConfig_.append( Names );
    pendingConfig_.removeDuplicates();
    startConfig();
}

void ServiceListModel::startConfig()
{
    if( configPaused_ || configRunning_ || pendingConfig_.isEmpty() )
        return;
    configRunning_ = true;
    const auto Batch = pendingConfig_.mid( 0, 48 );
    pendingConfig_.remove( 0, Batch.size() );
    RunAsync( this,
              [Batch, Helper = AdminSessionConnected()] {
                  QVector<QPair<QString, hc::system::ServiceConfig>> Result;
                  for( const auto& Name : Batch )
                  {
                      hc::system::ServiceConfig Config;
                      uint32_t Error = 0;
                      if( hc::system::QueryServiceConfiguration( Name.toStdWString(), Config, &Error ) )
                          Result.append( { Name, std::move( Config ) } );
                      else if( Helper && Error == ERROR_ACCESS_DENIED )
                      {
                          // 표준 권한으로 읽지 못한 구성은 연결된 관리자 도우미에 묻는다.
                          const auto Reply = AdminSession().RequestIfConnected( "service.query", { { "name", Name } } );
                          if( Reply["outcome"].toString() != "Completed" )
                              continue;
                          const auto Start = Reply["startType"].toString();
                          using hc::system::StartType;
                          Config.start = Start == "auto" ? StartType::Auto : Start == "autoDelayed" ? StartType::AutoDelayed : Start == "manual" ? StartType::Manual
                                       : Start == "disabled" ? StartType::Disabled : Start == "boot" ? StartType::Boot : Start == "system" ? StartType::System : StartType::Unknown;
                          Config.triggerStart = Reply["trigger"].toBool();
                          Config.account = Reply["account"].toString().toStdWString();
                          Config.description = Reply["description"].toString().toStdWString();
                          Config.resolvedImage = Reply["image"].toString().toStdWString();
                          Config.binaryPath = Reply["binaryPath"].toString().toStdWString();
                          Result.append( { Name, std::move( Config ) } );
                      }
                  }
                  return Result;
              },
              [this]( const QVector<QPair<QString, hc::system::ServiceConfig>>& Configs ) {
                  applyConfig( Configs );
                  configRunning_ = false;
                  startConfig();
              } );
}

void ServiceListModel::applyConfig( const QVector<QPair<QString, hc::system::ServiceConfig>>& Configs )
{
    bool Changed = false;
    emit sigBatchStarted();
    for( const auto& [Name, Config] : Configs )
    {
        const int Row = IndexOfName( Name );
        if( Row < 0 )
            continue;
        auto& Item = rows_[Row];
        const auto Account = QString::fromStdWString( Config.account );
        const auto Description = QString::fromStdWString( Config.description );
        const auto Image = QString::fromStdWString( Config.resolvedImage );
        const auto Binary = QString::fromStdWString( Config.binaryPath );
        if( Item.configLoaded && Item.start == Config.start && Item.trigger == Config.triggerStart
            && Item.account == Account && Item.description == Description && Item.image == Image && Item.binaryPath == Binary ) continue;
        Changed = true;
        Item.search.clear();
        countsValid_ = false;
        Item.configLoaded = true;
        Item.start = Config.start;
        Item.trigger = Config.triggerStart;
        Item.account = Account;
        Item.description = Description;
        Item.image = Image;
        Item.binaryPath = Binary;
        emit dataChanged( index( Row, State ), index( Row, ImagePath ), { Qt::DisplayRole, Qt::ToolTipRole, Qt::ForegroundRole, SortRole, SearchRole, StartTypeRole, ProblemRole } );
    }
    emit sigBatchFinished();
    // 행은 즉시 표시하고 전체 건수와 상세 창 갱신은 묶는다. 마지막 배치는 바로 알린다.
    if( pendingConfig_.isEmpty() && ( Changed || configNotice_.isActive() ) )
    {
        configNotice_.stop();
        emit sigCountsChanged();
        emit sigConfigLoaded();
    }
    else if( Changed && !configNotice_.isActive() ) configNotice_.start();
}

QVariant ServiceListModel::headerData( int Section, Qt::Orientation Orientation, int Role ) const
{
    if( Orientation != Qt::Horizontal || Role != Qt::DisplayRole )
        return {};
    switch( Section )
    {
        case Name:        return tr( "이름" );
        case DisplayName: return tr( "표시 이름" );
        case State:       return tr( "상태" );
        case StartType:   return tr( "시작 유형" );
        case Account:     return tr( "로그온" );
        case Pid:         return tr( "PID" );
        case Description: return tr( "설명" );
        case Type:        return tr( "유형" );
        case ImagePath:   return tr( "실행 파일" );
        default:          return {};
    }
}

QVariant ServiceListModel::data( const QModelIndex& Index, int Role ) const
{
    if( !Index.isValid() || Index.row() >= rows_.size() )
        return {};
    const auto& Row = rows_[Index.row()];
    const int Column = Index.column();
    switch( Role )
    {
        case Qt::DisplayRole:
        case Qt::EditRole:
            switch( Column )
            {
                case Name:        return QString::fromStdWString( Row.status.name );
                case DisplayName: return QString::fromStdWString( Row.status.displayName );
                case State:
                {
                    auto Text = ServiceStateText( Row.status.state );
                    if( IsProblem( Row ) ) Text += tr( " · 오류 %1" ).arg( Row.status.win32ExitCode );
                    return Text;
                }
                case StartType:   return Row.configLoaded ? StartTypeText( Row.start, Row.trigger ) : QString{};
                case Account:     return Row.configLoaded && !Row.status.driver ? AccountText( Row.account ) : QString{};
                case Pid:         return Row.status.pid ? QString::number( Row.status.pid ) : QString{};
                case Description: return Row.description;
                case Type:        return ServiceTypeText( Row.status.type );
                case ImagePath:   return Row.image;
                default:          return {};
            }
        case SortRole:
            if( Column == Pid ) return qulonglong( Row.status.pid );
            if( Column == State ) return int( Row.status.state );
            return data( Index, Qt::DisplayRole ).toString().toLower();
        case Qt::TextAlignmentRole:
            return Column == Pid ? int( Qt::AlignRight | Qt::AlignVCenter ) : int( Qt::AlignLeft | Qt::AlignVCenter );
        case Qt::ForegroundRole:
        {
            if( Column != State ) return {};
            using fm::style::Token;
            const auto& Colors = fm::style::ThemeManager::instance().colors();
            if( IsProblem( Row ) ) return Colors[Token::Danger];
            switch( Row.status.state )
            {
                // 실행 중은 가장 흔한 상태라 보통 글자로 둔다. 색은 눈여겨볼 상태에만 쓴다.
                case ServiceState::Running: return {};
                case ServiceState::Paused:  return Colors[Token::Paused];
                case ServiceState::Stopped: return Colors[Token::Fg3];
                default:                    return Colors[Token::AccentFg];
            }
        }
        case Qt::FontRole:
            return Column == ImagePath ? QVariant( hc::theme::CodeFont() ) : QVariant();
        case Qt::DecorationRole:
            // 서비스만 볼 때는 아이콘이 모두 같아 뜻이 없다. 드라이버를 함께 볼 때만 둘을 가른다.
            if( Column != Name || !hasDrivers_ ) return {};
            return QApplication::style()->standardIcon( Row.status.driver ? QStyle::SP_DriveHDIcon : QStyle::SP_ComputerIcon );
        case Qt::ToolTipRole:
            if( Column == State && IsProblem( Row ) ) return tr( "자동 시작 서비스가 오류로 중지되었습니다: %1" ).arg( Win32ErrorText( Row.status.win32ExitCode ) );
            if( Column == Description ) return Row.description;
            return {};
        case NameRole:      return QString::fromStdWString( Row.status.name );
        case StateRole:     return int( Row.status.state );
        case ProblemRole:   return IsProblem( Row );
        case StartTypeRole: return int( Row.start );
        case SearchRole:
            if( Row.search.isNull() )
                Row.search = QString::fromStdWString( Row.status.name ) + '\n' + QString::fromStdWString( Row.status.displayName ) + '\n' + Row.description + '\n' + Row.image;
            return Row.search;
        default: return {};
    }
}

ServiceFilterProxy::ServiceFilterProxy( QObject* Parent ) : QSortFilterProxyModel( Parent )
{
    setDynamicSortFilter( true );
}

void ServiceFilterProxy::SetText( const QString& Text )
{
    if( text_ == Text.trimmed() ) return;
    text_ = Text.trimmed();
    invalidateFilter();
}

void ServiceFilterProxy::SetFilter( ServiceListModel::Filter Value )
{
    if( filter_ == Value ) return;
    filter_ = Value;
    invalidateFilter();
}

bool ServiceFilterProxy::filterAcceptsRow( int Row, const QModelIndex& Parent ) const
{
    const auto* Model = qobject_cast<const ServiceListModel*>( sourceModel() );
    const auto* Item = Model ? Model->Row( Row ) : nullptr;
    if( !Item ) return false;
    switch( filter_ )
    {
        case ServiceListModel::Filter::Running:  if( Item->status.state != ServiceState::Running ) return false; break;
        case ServiceListModel::Filter::Stopped:  if( Item->status.state != ServiceState::Stopped ) return false; break;
        case ServiceListModel::Filter::Problem:  if( !Model->IsProblem( *Item ) ) return false; break;
        case ServiceListModel::Filter::Disabled: if( Item->start != StartType::Disabled ) return false; break;
        default: break;
    }
    if( text_.isEmpty() ) return true;
    return sourceModel()->index( Row, 0, Parent ).data( ServiceListModel::SearchRole ).toString().contains( text_, Qt::CaseInsensitive );
}

} // namespace hc::sys
