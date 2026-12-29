#include "stdafx.h"
#include "UniqueLibs/gitColumns.hpp"
#include "builtInFsModel.hpp"
#include "git/core/gitTypes.hpp"
#include "../commonLibs/Qt/sha256.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "startupTrace.hpp"
#include <QtConcurrent/QtConcurrentTask>
#include "shellDriveSort.hpp"
#include "fileIconService.hpp"
#include "quickFindSettings.hpp"
#include "qtWorkspaceRestore.hpp"
#include "navigationError.hpp"
#include "errorPresentation.hpp"
#include "mappedDriveRecovery.hpp"
#include "everythingSearchSession.hpp"
#include "directoryRefreshOrder.hpp"
#include "columnNativeFields.hpp"
#include "indexFolderSizes.hpp"
#include "indexEngine.hpp"
#include "meta/metaService.hpp"
#include "nativeFileElevation.hpp"
#include "inputGate.hpp"
#include <QPromise>
#include <QPointer>
#include <QThreadPool>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QPainter>
#include <QStyle>
#include "columnPluginFields.hpp"
#include "plugin/wfxMount.hpp"
#include "plugin/wfxPictures.hpp"
#include "remote/peerWatch.hpp"
#include "recycle/recycleColumns.hpp"
#include "recycle/recycleProvider.hpp"
#include "commonLibs/columns/sortSnapshotSource.hpp"
#include "commonLibs/columns/luaColumns.hpp"
#include "commonLibs/columns/columnSort.hpp"

#include "commonLibs/cmnDateTime.hpp"
#include "cmnHCUtils.hpp"
#include "UniqueLibs/columnMgr.hpp"

#include <QtConcurrent>
#include <ObjectArray.h>
#include <Shlobj.h>
#include <commoncontrols.h>
#include <winioctl.h>


#include <QtConcurrent>
#include <numeric>
#include <Shlwapi.h>


#pragma comment( lib, "shlwapi" )

DECLARE_CMNLIBSV2_NAMESPACE

////////////////////////////////////////////////////////////////////////////////
///

void CFSIconGatherer::run()
{
    QFileIconProvider Provider;

    for( int row = 0; row < vecNode_.size(); ++row )
    {
        if( isInterruptionRequested() == true )
            break;

        CCmnMutexLocker Locker( lock_ );
        const auto& Item = vecNode_[ row ];

        if( Item->Icon.isNull() == false )
            continue;

        if( FlagOn( Item->Attributes_, FILE_ATTRIBUTE_DIRECTORY ) )
        {
            Item->Icon = Provider.icon( QAbstractFileIconProvider::Folder ).pixmap( 32, 32 ).scaledToWidth( 32, Qt::SmoothTransformation );
        }
        else
        {
            Item->Icon = Provider.icon( QFileInfo( currentPathWithRoot_ + Item->Name_ ) ).pixmap( 32, 32 ).scaledToWidth( 32, Qt::SmoothTransformation );
        }

        if( Item->Icon.isNull() == false )
            model_->dataChanged( model_->index( row, 0 ), model_->index( row, 0 ), QList<int>() << Qt::DecorationRole );
    }
}

////////////////////////////////////////////////////////////////////////////////
///

QString CFSModel::GetName( const QModelIndex& Index ) const
{
    if( Index.isValid() == false || Index.row() < 0 || Index.row() >= vecNode_.size() )
        return "";

    return vecNode_.at( Index.row() )->Name_;
}

QVector<nsHC::TySpFileSource> CFSModel::GetChildItems( const QString& RootWithPath, bool IncludeDotDot, quint32* FailureCode )
{
    WIN32_FIND_DATA Wfd = { 0, };
    QVector< nsHC::TySpFileSource > VecRet;

    if (FailureCode) *FailureCode = ERROR_SUCCESS;
    const auto Pattern = (RootWithPath + (RootWithPath.endsWith('\\') || RootWithPath.endsWith('/') ? "*" : "\\*")).toStdWString();
    const auto hFind = hc::storage::native::FindFirstCompatible([&](DWORD Flags) {
        return FindFirstFileExW(Pattern.c_str(), FindExInfoBasic, &Wfd, FindExSearchNameMatch, nullptr, Flags);
    }, {});

    if( hFind == INVALID_HANDLE_VALUE ) {
        if (FailureCode) *FailureCode = GetLastError();
        return {};
    }

    if( IncludeDotDot == true )
    {
        // NOTE: FindFirstFileExW 는 . 과 .. 를 반환하지 않는다.
        const auto Fs = std::make_shared< nsHC::CFileSourceT >();

        Fs->Name_       = "..";
        Fs->Attributes_ = FILE_ATTRIBUTE_DIRECTORY;

        VecRet.emplace_back( Fs );
    }

    do
    {
        if( ( wcscmp( Wfd.cFileName, L"." ) == 0 ) ||
            ( wcscmp( Wfd.cFileName, L".." ) == 0 ) )
            continue;

        const auto Fs = std::make_shared< nsHC::CFileSourceT >();

        Fs->Name_           = QString::fromWCharArray( Wfd.cFileName );
        Fs->Ext_            = nsCmn::nsCmnPath::GetFileExtension( Fs->Name_ );
        // Item.IsNormalizedByNFD = IsNormalizedString( NormalizationD, wfd.cFileName, -1 );
        // NOTE: OS 의 IsNormalizedString 의 정상적인 Latin1 문자열도 TRUE 를 반환한다. 
        if( hc::settings::FileColorRules::HasDecomposedName(Fs->Name_) )
            SetFlag( Fs->Flags_, nsHC::CFileSourceT::FS_FLAG_UNICODE_NFD );

        Fs->Attributes_     = Wfd.dwFileAttributes;
        Fs->Reserved0_      = Wfd.dwReserved0;
        Fs->Size_           = (static_cast< int64_t >( Wfd.nFileSizeHigh ) << 32) | ( Wfd.nFileSizeLow );

        Fs->Created_        = nsCmn::ConvertTo( Wfd.ftCreationTime, true );
        Fs->Modified_       = nsCmn::ConvertTo( Wfd.ftLastWriteTime, true );

        VecRet.emplace_back( Fs );

        if( QThread::currentThread()->isInterruptionRequested() == true )
            break;

    } while( FindNextFileW( hFind, &Wfd ) != FALSE );

    const auto EnumerationError = GetLastError();
    const auto Code = QThread::currentThread()->isInterruptionRequested() ? DWORD(ERROR_OPERATION_ABORTED) : EnumerationError;
    if (FailureCode && Code != ERROR_NO_MORE_FILES) *FailureCode = Code;
    FindClose( hFind );
    return VecRet;
}

TyOsError CFSModel::InsertChildItem( const QString& NewName )
{
    QString Name = NewName;

    // 하위 디렉토리 생성이 포함되었다 하더라도 현재 디렉토리 기준으로 1단계 밑의 디렉토리가 화면에 표시되므로 해당 디렉토리 이름을 추출한다. 
    if( IsContainPathSeps( NewName ) == true )
        Name = NewName.split( QRegularExpression( "(\\|/)" ), Qt::SkipEmptyParts )[ 0 ];

    // TODO: Refresh 함수에서 파일 추가, 디렉토리 추가를 별도 함수로 만든 후 이곳에 추가한다.
    const auto Item = nsHC::TySpFileSource( new nsHC::CFileSourceT );

    Item->Name_         = Name;
    Item->Attributes_   = FILE_ATTRIBUTE_DIRECTORY;
    Item->Created_      = QDateTime::currentDateTime();

    // 컬럼에 대한 데이터 생성
    createBuiltFsValues( QVector< nsHC::TySpFileSource >() << Item );
    
    const auto Row = rowCount();

    beginInsertRows( QModelIndex(), Row, Row );

    vecNode_.push_back( Item );
    refreshNameSortRanks();
    directoryCount_++;

    if( FsIconGatherer_ != nullptr )
        FsIconGatherer_->requestInterruption();

    endInsertRows();

    refreshDisplayIcons(int(Row));

    return { TyOsError::OS_WIN32_ERROR, ERROR_SUCCESS };
}

void CFSModel::SetColumnView(const ColumnView& View)
{
    beginResetModel();
    setColumnBinding(View);
    {
        CCmnMutexLocker Locker(&lock);
        setSortDefinitions({});
        createBuiltFsValues(vecNode_);
        refreshNameSortRanks();
    }
    endResetModel();
}

void CFSModel::setColumnBinding(const ColumnView& View)
{
    columnQueries_->SetLoader(hc::columns::WithLuaColumns(hc::wfx::WithFields(hc::columns::PluginFields::Instance().Loader()), View.profile_), false);
    CCmnMutexLocker Locker(&lock);
    columnView_ = View;
    setSortDefinitions(columnSorts_);
    scriptRevisions_.clear();
    for (const auto& Script : View.profile_.scripts_) {
        QJsonArray Outputs; for (const auto& Output : Script.outputs_) Outputs.append(QJsonArray{Output.name_, int(Output.type_)});
        const auto Revision = QJsonDocument(QJsonObject{{"source", Script.source_}, {"dependencies", QJsonArray::fromStringList(Script.dependencies_)}, {"outputs", Outputs}, {"cacheFile", Script.cacheFile_}}).toJson(QJsonDocument::Compact);
        scriptRevisions_[Script.id_] = QString::fromLatin1(hc::crypto::Sha256::Hash(Revision).toHex());
    }
}

// Visibility changes must request newly exposed lazy fields without resetting
// entries, selection or the directory snapshot.
void CFSModel::SetColumnLayoutMode(hc::columns::LayoutMode Mode)
{
    {
        CCmnMutexLocker Locker(&lock);
        if (columnView_.profile_.mode_ == Mode) return;
        columnView_.profile_.mode_ = Mode;
    }
    if (rowCount() && columnCount())
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::DisplayRole});
}

void CFSModel::SetClipboardCut(const QSet<QString>& Keys, const QString& Root)
{
    if (clipboardCutKeys_ == Keys && clipboardCutRoot_ == Root) return;
    clipboardCutKeys_ = Keys; clipboardCutRoot_ = Root;
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {ClipboardCutRole});
}

void CFSModel::SetNowPlaying(const QString& Key, int State)
{
    if (nowPlayingKey_ == Key && nowPlayingState_ == State) return;
    // 이전 곡과 새 곡의 행만 다시 그린다. 키 비교는 SelectionKey로 한다.
    const auto Old = nowPlayingKey_;
    nowPlayingKey_ = Key; nowPlayingState_ = State;
    if (!rowCount() || !columnCount()) return;
    for (int Row = 0; Row < rowCount(); ++Row) {
        const auto Item = GetFileInfo(index(Row, 0));
        if (!Item || !Item->storageEntry_) continue;
        const auto RowKey = hc::workspace::SelectionKey(*Item->storageEntry_);
        if ((!Old.isEmpty() && RowKey == Old) || (!Key.isEmpty() && RowKey == Key))
            emit dataChanged(index(Row, 0), index(Row, columnCount() - 1), {NowPlayingRole});
    }
}

hc::columns::GroupValue CFSModel::groupValue(const hc::columns::ColumnDefinition& Definition, const nsHC::TySpFileSource& Item) const
{
    using namespace hc::columns;
    if (const auto* Row = inlineRenameRow(Item))
        if (const auto Group = Row->groups_.constFind(Definition.id_); Group != Row->groups_.cend())
            return Group.value();
    const auto& Field = Definition.fieldId_;
    const auto Mode = groupingModes_.value(Definition.id_, QStringLiteral("value"));
    GroupValue Value;
    if (IsGroupingDate(Field) && Field != "file.recycle.deleted") {
        // These dates are already in the published row, including for non-native providers.
        // Group sort and group construction read them repeatedly without needing the row's path.
        const bool Modified = Field == "file.modified";
        const auto& Timestamp = Modified ? Item->Modified_ : Item->Created_;
        if (Mode == "relativeDate" && Timestamp.isValid()) {
            const auto* Entry = Item->storageEntry_ ? &*Item->storageEntry_ : nullptr;
            const auto SnapshotTime = Entry ? (Modified ? Entry->modifiedUtcMs_ : Entry->createdUtcMs_) : 0;
            const qint64 Epoch = SnapshotTime ? SnapshotTime : Timestamp.toMSecsSinceEpoch();
            if (const auto Existing = relativeDateGroups_.constFind(Epoch); Existing != relativeDateGroups_.cend())
                return Existing.value();
            Value = MakeGroupValue(Field, Mode, CellValue::Ready(Timestamp), groupingDate_, groupingZone_);
            // Each published timestamp feeds multiple grid roles. Keep repeated reads cheap and memory bounded.
            if (relativeDateGroups_.size() < 32768) relativeDateGroups_.insert(Epoch, Value);
            return Value;
        }
        const auto Cell = Timestamp.isValid() ? CellValue::Ready(Timestamp) : CellValue::Missing(ValueState::Empty);
        return MakeGroupValue(Field, Mode, Cell, groupingDate_, groupingZone_);
    }

    Value = MakeGroupValue(Field, Mode, readField(Item, Field, false), groupingDate_, groupingZone_);
    if (Field == hc::git::DifferenceColumn && Item->storageEntry_ && Item->storageEntry_->hints_.contains("git.path")) {
        // 표시 문구가 짧거나 추적 상태를 나타내더라도 원래 변경 종류로 묶는다.
        const auto& Hints = Item->storageEntry_->hints_;
        if (const auto It = Hints.find("git.group"); It != Hints.end()) {
            const auto Title = QString::fromStdString(It->second);
            Value = MakeGroupValue(Field, Mode, hc::columns::CellValue::Ready(Title), groupingDate_, groupingZone_);
            if (const auto Order = Hints.find("git.groupOrder"); Order != Hints.end())
                Value.order_ = QString::fromStdString(Order->second).toInt();
        }
    }
    if (IsFlatListing() && Field == "file.relativePath" && Definition.template_.isEmpty()) {
        const auto Folder = Value.order_.toString();
        if (flatGroupLeaf_ && !Folder.isEmpty()) Value.text_ = Value.text_.mid(Value.text_.lastIndexOf('\\') + 1);
        if (flatGroupRecent_) Value.order_ = -flatFolderLatest_.value(Folder);
    }
    return Value;
}

void CFSModel::multiData( const QModelIndex& index, QModelRoleDataSpan roleDataSpan ) const
{
    if( index.isValid() == false )
        return;

    const auto Row = index.row();
    const auto Col = index.column();

    if( Row < 0 || Row >= rowCount() )
        return;

    if( Col < 0 || Col >= columnView_.VecColumns.size() )
        return;

    CCmnMutexLocker Locker( &lock );

    if (roleDataSpan.size() == 1 && roleDataSpan[0].role() == GridSortRole) {
        roleDataSpan[0].setData(gridSortRank(Row, Col));
        return;
    }

    // Group roles are snapshot values and do not need file-color evaluation.
    const bool GroupOnly = std::all_of(roleDataSpan.begin(), roleDataSpan.end(), [](const auto& Role) {
        return Role.role() == GroupKeyRole || Role.role() == GroupOrderRole || Role.role() == GroupTextRole;
    });
    if (GroupOnly) {
        const auto& Definition = columnView_.VecColumns[Col].definition_;
        const auto Value = groupValue(Definition, vecNode_[Row]);
        for (auto& Role : roleDataSpan) Role.setData(Role.role() == GroupKeyRole ? QVariant(Value.key_)
            : Role.role() == GroupOrderRole ? Value.order_ : QVariant(Value.text_));
        return;
    }

    // Sorting, measuring columns and reading names must never evaluate colors.
    const bool NeedsStyle = std::any_of(roleDataSpan.begin(), roleDataSpan.end(), [](const auto& Role) {
        return Role.role() == Qt::ForegroundRole || Role.role() == Qt::BackgroundRole
            || Role.role() == Qt::FontRole || Role.role() == FileColorOverrideRole || Role.role() == FileEffectsRole;
    });
    const auto RuleStyle = NeedsStyle ? fileRuleStyle(Row) : hc::settings::FileRuleResult{};
    for( QModelRoleData& RoleWith : roleDataSpan )
    {
        const int Role = RoleWith.role();
        const auto& Item = vecNode_[ Row ];

        switch( Role )
        {
            case hc::columns::GroupEntryRole: RoleWith.setData(Item->Name_ != ".."); break;
            case hc::columns::GroupSizeRole: RoleWith.setData(readField(Item, "file.size", false).Raw()); break;
            case hc::columns::GroupLatestRole: RoleWith.setData(readField(Item, "file.modified", false).Raw()); break;
            case GroupKeyRole: case GroupOrderRole: case GroupTextRole: {
                const auto& Definition = columnView_.VecColumns[Col].definition_;
                const auto Value = groupValue(Definition, Item);
                RoleWith.setData(Role == GroupKeyRole ? QVariant(Value.key_) : Role == GroupOrderRole ? Value.order_ : QVariant(Value.text_));
            } break;
            case GridSortRole: RoleWith.setData(gridSortRank(Row, Col)); break;
            case ColumnStateRole: { RoleWith.setData(int(evaluateColumn(Item, columnView_.VecColumns[Col], false).State())); } break;
            case FlatTreeDepthRole: RoleWith.setData(FlatTree() ? flatDepth(Item) : 0); break;
            case FlatTreeExpanderRole: {
                if (FlatTree() && Col == 0 && Item->storageEntry_ && Item->storageEntry_->directory_)
                    RoleWith.setData(flatCollapsed_.contains(flatRelative(Item, true)) ? 1 : 0);
                else RoleWith.clearData();
            } break;
            case FlatPrefixRole: {
                RoleWith.setData(Col == 0 && IsFlatListing() && Item->storageEntry_
                    ? hc::flat::RelativeParent(flatBase_, QString::fromStdString(Item->storageEntry_->locator_.root_)) : QString{});
            } break;
            case Qt::ToolTipRole: {
                if (Col > 0 && Item->storageEntry_ && Item->storageEntry_->id_.providerId_.value_ == "git" &&
                    columnView_.VecColumns[Col].definition_.fieldId_ == hc::git::DifferenceColumn) {
                    const auto Values = property("hc.git.values").toHash().value(QString::fromStdString(Item->storageEntry_->locator_.root_)).toHash();
                    if (Values.value("untracked").toBool()) { RoleWith.setData(tr("파일은 남아 있지만 더는 Git이 추적하지 않습니다")); break; }
                    if (Values.value("unknown").toBool()) { RoleWith.setData(tr("변환 필터가 걸려 있어 내용이 같은지 확인하지 못했습니다")); break; }
                }
                if (Item->storageEntry_ && hc::columns::DisplayField(columnView_.profile_, columnView_.VecColumns[Col].definition_) == "file.size") {
                    const auto& Hints = Item->storageEntry_->hints_;
                    const auto Reason = Hints.find("hcIndexFolderSizeNote");
                    if (Reason != Hints.end()) { RoleWith.setData(QString::fromStdString(Reason->second)); break; }
                }
                if (recoveryLocation_ && navigationError_ && Item->Name_ == "..") {
                    const auto Text = hc::ui::DescribeNavigationError(*navigationError_, QString::fromStdString(recoveryLocation_->root_));
                    RoleWith.setData(tr("%1\n%2\n\nEnter 또는 두 번 클릭으로 상위 위치나 드라이브 목록으로 이동합니다.\n%3")
                        .arg(Text.summary_, Text.recovery_, Text.details_)); break;
                }
                const auto Value = evaluateColumn(Item, columnView_.VecColumns[Col], false);
                if (!Value.Error().isEmpty()) {
                    RoleWith.setData(Value.Error().startsWith("tag-") ? hc::ui::DescribeError(Value.Error()).Text() : Value.Error());
                    break;
                }
                if (Item->storageEntry_) {
                    QStringList Lines; const auto Values = index_.Metadata(*Item->storageEntry_);
                    for (auto It = Values.begin(); It != Values.end(); ++It) Lines.append(It.key() + ": " + It.value());
                    RoleWith.setData(Lines.join('\n'));
                }
            } break;
            case Qt::DisplayRole:
            case Qt::EditRole: {
                if (Col == 0 && Role == Qt::EditRole) { RoleWith.setData(Item->Name_); break; }
                if (Col == 0 && recoveryLocation_ && Item->Name_ == "..") {
                    RoleWith.setData(navigationError_ && navigationError_->category_ == hc::storage::ErrorCategory::Cancelled
                        ? tr("..   [취소]") : tr("..   [오류]")); break;
                }
                if (Col == 0 && Role == Qt::DisplayRole && Item->storageEntry_ && Item->storageEntry_->hints_.contains("damagedArchiveEntry")) {
                    RoleWith.setData(tr("%1   [손상]").arg(Item->Name_)); break;
                }
                if (Col == 0 && Role == Qt::DisplayRole && Item->storageEntry_ && Item->storageEntry_->hints_.contains("virtualArchiveRoot")) {
                    RoleWith.setData(QString::fromStdString(Item->storageEntry_->hints_.at("displayName"))); break;
                }
                if (Col == 0 && Role == Qt::DisplayRole && (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) && Item->Name_ != "..") {
                    const auto Style = displaySettings_["directoryStyle"].toString(hc::defaults::DefaultValue("general/directoryStyle").toString());
                    // 서버(SFTP · PC)의 링크는 이름 뒤에 가리키는 곳을 함께 적는다.
                    QString Target;
                    if (Item->storageEntry_ && hc::remote::panel::IsRemote(Item->storageEntry_->locator_))
                        if (const auto It = Item->storageEntry_->hints_.find("linkTarget"); It != Item->storageEntry_->hints_.end())
                            Target = QStringLiteral(" → ") + QString::fromStdString(It->second);
                    if (Style == "brackets") { RoleWith.setData("[" + Item->Name_ + "]" + Target); break; }
                    if (Style == "suffix") { RoleWith.setData(Item->Name_ + "\\" + Target); break; }
                }
                auto Binding = columnView_.VecColumns[Col];
                Binding.definition_.fieldId_ = hc::columns::DisplayField(columnView_.profile_, Binding.definition_);
                // A folder whose earlier size is known keeps showing it while it is re-measured.
                if (Role == Qt::DisplayRole && Binding.definition_.fieldId_ == "file.size" && Item->storageEntry_ && !Item->directorySize_
                    && directorySizePending_.contains(QString::fromStdString(hc::storage::Serialize(Item->storageEntry_->id_)))) {
                    RoleWith.setData(tr("계산 중…")); break;
                }
                const bool Visible = !Binding.definition_.widths_[int(columnView_.profile_.mode_)].hidden_;
                auto Value = evaluateColumn(Item, Binding, Visible && !loading_);
                if (Value.State() == hc::columns::ValueState::Pending && pendingDefaults_.contains(Binding.definition_.id_))
                    Value = pendingDefaults_.value(Binding.definition_.id_);
                RoleWith.setData(CColumnMgr::FormatValue(Binding.definition_, Value, Item.get()));
            } break;

            case Qt::DecorationRole: {
                if (Col == 0 && displaySettings_["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString()) != "none") RoleWith.setData(vecNode_[Row]->Icon);
                else RoleWith.clearData();
            } break;

            case FileEffectsRole: {
                if (Col > 0 && Item->storageEntry_ && Item->storageEntry_->id_.providerId_.value_ == "git" &&
                    columnView_.VecColumns[Col].definition_.fieldId_ == hc::git::DifferenceColumn) {
                    const auto Values = property("hc.git.values").toHash().value(QString::fromStdString(Item->storageEntry_->locator_.root_)).toHash();
                    const bool Deleted = Values.value("kind").toInt() == int(hc::git::ChangeKind::Deleted);
                    const bool Normal = (Deleted && Values.value("peer").toBool()) || Values.value("untracked").toBool();
                    const bool Muted = !Values.contains("kind") || Values.value("unknown").toBool();
                    const bool Missing = Deleted && !Normal && !Muted;
                    RoleWith.setData(QJsonObject{{"gitTone", Missing ? "missing" : Normal ? "normal" : Muted ? "same" : "changed"}});
                } else RoleWith.setData(RuleStyle.font_);
            } break;
            case FileColorOverrideRole: {
                RoleWith.setData(RuleStyle.matched_ || RuleStyle.pending_);
            } break;
            case Qt::ForegroundRole: {
                RoleWith.setData(RuleStyle.foreground_.isValid() ? RuleStyle.foreground_ : colorScheme_.FileList_FGColor);
            } break;
            case Qt::BackgroundRole: {
                RoleWith.setData(RuleStyle.background_.isValid() ? RuleStyle.background_ : colorScheme_.FileList_BGColor);
            } break;
            case Qt::FontRole: {
                RoleWith.setData( RuleStyle.Font(colorScheme_.FileList_Font) );

                if( Col == 0 )
                {
                    if( FlagOn( Item->Flags_, nsHC::CFileSourceT::FS_FLAG_UNICODE_NFD ) )
                    {
                        QFont under( RuleStyle.Font(colorScheme_.FileList_Font) );
                        under.setUnderline( true );
                        RoleWith.setData( under );
                    }
                }
            } break;

            case CFsModelT::USR_ROLE_SORT: {
                if (Col != 0) {
                    RoleWith.setData(evaluateColumn(Item, columnView_.VecColumns[Col], false, true).Raw());
                    break;
                }
                if (Col == 0 && nameSortRanks_.size() == vecNode_.size()) {
                    RoleWith.setData(nameSortRanks_[Row]);
                    break;
                }
                // 디렉토리 순으로 정렬하기 위해 디렉토리 이름 앞에 0 을 붙이고, 파일 이름 앞에는 1 을 붙인다.
                // 이로 인해 오름차순이나 내림차순으로 정렬하면 자연히 이에 따라 정렬된다.
                // QtitanDataGrid 에서 컬럼을 생성할 때 정렬에 사용할 Role 을 UserRole 로 지정한 컬럼만 적용된다.
                if( Col == 0 )
                {
                    if( Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY )
                    {
                        if( Item->Name_ == ".." || Item->Name_ == "." )
                            RoleWith.setData( "0_" + Item->Name_ );
                        else
                            RoleWith.setData( "1_" + Item->Name_ );
                    }
                    else
                    {
                        RoleWith.setData( "2_" + Item->Name_ );
                    }
                }
            } break;
            case CFsModelT::USR_ROLE_ATTRIBUTE: {
                RoleWith.setData( static_cast< quint32 >( Item->Attributes_ ) );
            } break;
            case CFsModelT::USR_ROLE_HIDDENOPACITY: {
                // Keep the shared opacity role neutral; file rules control dimming.
                RoleWith.setData( 1.0f );
            } break;
            case ClipboardCutRole: {
                RoleWith.setData(Item->Name_ != ".." && Item->storageEntry_
                    && ((!clipboardCutKeys_.isEmpty() && clipboardCutKeys_.contains(hc::workspace::SelectionKey(*Item->storageEntry_)))
                        || (!clipboardCutRoot_.isEmpty() && clipboardCutRoot_ == hc::workspace::LocationKey(WorkspaceLocation()))));
            } break;
            case NowPlayingRole: {
                RoleWith.setData(!nowPlayingKey_.isEmpty() && Item->storageEntry_
                    && hc::workspace::SelectionKey(*Item->storageEntry_) == nowPlayingKey_ ? nowPlayingState_ : 0);
            } break;
        }
    }
}

void CFSModel::doRefresh()
{
    if (searchResults_) { emit SearchRefreshRequested(); return; }
    if (recoveryLocation_) {
        if (!providerEnabled_ && GetRoot()) { recoveryLocation_.reset(); failedNavigationRetry_ = {}; }
        else { if (!RetryFailedNavigation()) emit RetryRequested(); return; }
    }
    if (placeholder_ && !GetRoot()) { emit RetryRequested(); return; }
    placeholder_.reset();
    if (const auto Root = GetRoot()) {
        // Folder navigation reuses the mounted archive index (including the
        // reader already prepared by EnterFile). An explicit refresh of the
        // published directory still discards it after archive mutations.
        if (!providerEnabled_ || property("hc.snapshotLocation").toString()
            == hc::workspace::LocationKey(Root->ReadLocation(retrieveRootWithPath()))) Root->RefreshReadProvider();
    }
    if (providerEnabled_)
    {
        refreshProvider();
        return;
    }
    navigationError_.reset();
    ++generation_;
    // Root + CurrentPath 의 대상이 압축파일인지 확인
    const auto Root = GetRoot();
    const auto Base = retrieveRootWithPath();
    const auto Fail = [this, Root, Base](DWORD Code) {
        using hc::storage::ErrorCategory;
        const auto Category = Code == ERROR_ACCESS_DENIED || Code == ERROR_LOGON_FAILURE ? ErrorCategory::AccessDenied
            : Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND ? ErrorCategory::NotFound
            : Code == ERROR_OPERATION_ABORTED ? ErrorCategory::Cancelled : ErrorCategory::Unavailable;
        navigationError_ = hc::storage::Error{Category, "win32:" + std::to_string(Code), {}, {}, true, "retry", Base.toStdString()};
        failedNavigationRetry_ = [this] { Refresh(); };
        publishNavigationFallback(Root->ReadLocation(Base));
        emit sigNavigationFailed(QString::fromStdString(navigationError_->code_));
        if (Category != ErrorCategory::Cancelled) emit DirectoryReadFailed(Base, !Root->IsRemote());
    };

    /*!
     * GetFileAttributes 함수
     *  Local 경로/파일 성공
     *  Remote(SMB) 경로/파일 성공
     *  Remote(SMB) \\Server 만 있을 때, ERROR_BAD_PATHNAME 반환
     *      => FindFirstFile 로 검색하면 Share 목록을 도출할 수 있음
     */

    int FileCount = 0;
    int DirectoryCount = 0;
    uint64_t TotalSize = 0;

    QVector< nsHC::TySpFileSource > VecItems;
    auto Attr = Root->GetCate() == nsHC::FS_CATE_VIRTUAL ? FILE_ATTRIBUTE_VIRTUAL : GetFileAttributesW( Base.toStdWString().c_str() );
    const auto AttributeError = Attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : DWORD(ERROR_SUCCESS);
    const bool ServerOnly = Root->GetCate() == nsHC::FS_CATE_REMOTE && Base.startsWith("\\\\") && Base.count('\\') == 2;
    if (!ServerOnly && !(Root->GetFeatures() & nsHC::FS_FEA_PACK)
        && (Attr == INVALID_FILE_ATTRIBUTES || !(Attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_VIRTUAL)))) {
        Fail(Attr == INVALID_FILE_ATTRIBUTES ? AttributeError : DWORD(ERROR_DIRECTORY)); return;
    }
    quint32 ListingError = ERROR_SUCCESS;
    if( Attr == INVALID_FILE_ATTRIBUTES || FlagOn( Root->GetFeatures(), nsHC::FS_FEA_PACK ) )
        Attr = 0;
    if( Root->GetCate() == nsHC::FS_CATE_REMOTE )
        Attr = FILE_ATTRIBUTE_DIRECTORY;
    
    // NOTE: 해당 스레드에서 기본적인 파일 목록을 완성한다.
    // NOTE: 추가적으로 폴더 크기, 아이콘 등은 배경 스레드를 통해 완성시킨다. 

    if( ( FlagOn( Attr, FILE_ATTRIBUTE_DIRECTORY ) ) ||
        ( FlagOn( Attr, FILE_ATTRIBUTE_VIRTUAL ) && Root->GetCate() == nsHC::FS_CATE_VIRTUAL ) )
    {
        // 파일 목록을 얻은 후, 스레드를 통해 아이콘 등을 획득한다.
        if( Root->GetCate() == nsHC::FS_CATE_REMOTE )
        {
            // NOTE: 서버 주소만 있다면 다른 방식으로 열거해야 한다.
            if( Base.startsWith( "\\\\" ) == true && Base.count( '\\' ) == 2 )
            {
                // 서버 주소, Share 열거해야 함
                VecItems += ( ( nsHC::CFSSmb* )Root.get() )->GetChildItems( Base, false );
            }
            else
            {
                if( FlagOn( Attr, FILE_ATTRIBUTE_DIRECTORY ) )
                    VecItems += GetChildItems( Base, true, &ListingError );
            }
        }
        else
        {
            if( FlagOn( Attr, FILE_ATTRIBUTE_DIRECTORY ) )
                VecItems += GetChildItems( Base, true, &ListingError );
            if( FlagOn( Attr, FILE_ATTRIBUTE_VIRTUAL ) && Root->GetCate() == nsHC::FS_CATE_VIRTUAL )
                VecItems += ( ( nsHC::CFSShell* )Root.get() )->GetChildItems( nullptr, false );
        }
    }
    else
    {
        // NOTE: 압축파일인지 확인6
        if( FlagOn( Root->GetFeatures(), nsHC::FS_FEA_PACK ) )
        {
            const auto Model = ( ( nsHC::CFSPack* )Root.get() )->Model();

            // 압축 파일을 빠져나가기 위해 .. 추가
            const auto Fs = std::make_shared< nsHC::CFileSourceT >();
            Fs->Name_ = "..";
            Fs->Attributes_ = FILE_ATTRIBUTE_DIRECTORY;
            VecItems.push_back( Fs );

            // A removed or damaged archive must still allow navigation out.
            if (Model)
            {
                Model->ChDir( Base );
                for( const auto& Item : Model->FindFiles( "*.*" ) )
                {
                    const auto Fs = std::make_shared< nsHC::CFileSourceT >();

                    Fs->Name_       = Item->FileName;
                    Fs->Ext_        = nsCmn::nsCmnPath::GetFileExtension( Fs->Name_ );
                    if( hc::settings::FileColorRules::HasDecomposedName(Fs->Name_) )
                        SetFlag( Fs->Flags_, nsHC::CFileSourceT::FS_FLAG_UNICODE_NFD );
                    Fs->Attributes_ = Item->Attributes;
                    Fs->Size_       = Item->UncompressedSize;

                    VecItems.push_back( Fs );
                }
            }
        }
    }

    if (ListingError) {
        const auto CurrentAttributes = ListingError == ERROR_FILE_NOT_FOUND ? GetFileAttributesW(qUtf16Printable(Base)) : INVALID_FILE_ATTRIBUTES;
        if (ListingError != ERROR_FILE_NOT_FOUND || CurrentAttributes == INVALID_FILE_ATTRIBUTES || !(CurrentAttributes & FILE_ATTRIBUTE_DIRECTORY))
        { Fail(ListingError); return; }
        auto Parent = std::make_shared<nsHC::CFileSourceT>(); Parent->Name_ = ".."; Parent->Attributes_ = FILE_ATTRIBUTE_DIRECTORY;
        VecItems = {Parent};
    }
    createBuiltFsValues( VecItems );

    for( qsizetype idx = 0; idx < VecItems.size(); ++idx )
    {
        const auto& Item = VecItems[ idx ];

        if( FlagOn( Item->Attributes_, FILE_ATTRIBUTE_DIRECTORY ) )
            DirectoryCount++;
        else
        {
            FileCount++;
            TotalSize += Item->Size_;
        }

    }

    {
        beginResetModel();
        if( FsIconGatherer_ != nullptr )
            FsIconGatherer_->requestInterruption();
        qSwap( VecItems, vecNode_ );
        qSwap( FileCount, fileCount_ );
        qSwap( DirectoryCount, directoryCount_ );
        qSwap( TotalSize, totalSize_ );
        refreshNameSortRanks();
        ++iconGeneration_; iconStop_.request_stop();
        endResetModel();
    }

    refreshDisplayIcons();


}

CFSModel::CFSModel()
{
    fileRuleDisplayClock_.start(); fileRuleDisplayTimer_.setSingleShot(true);
    connect(&fileRuleDisplayTimer_, &QTimer::timeout, this, [this] {
        const auto Now = fileRuleDisplayClock_.elapsed();
        qint64 Next = 0;
        for (const int Row : displayedFileRules_.keys()) {
            const auto* Previous = displayedFileRules_.object(Row);
            if (!Previous || !Previous->expiresAt_) continue;
            if (Previous->expiresAt_ > Now) {
                if (!Next || Previous->expiresAt_ < Next) Next = Previous->expiresAt_;
                continue;
            }
            displayedFileRules_.remove(Row);
            if (Row >= 0 && Row < rowCount() && columnCount()) emit dataChanged(index(Row, 0), index(Row, columnCount() - 1),
                {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole});
        }
        if (Next) fileRuleDisplayTimer_.start(int(qMax(qint64(1), Next - fileRuleDisplayClock_.elapsed())));
    });
    queryRefreshTimer_.setInterval(16);
    connect(&queryRefreshTimer_, &QTimer::timeout, this, &CFSModel::notifyResumedColumns);
    connect(this, &QAbstractItemModel::modelAboutToBeReset, this, [this] { queryRefreshTimer_.stop(); });
    fileRulePump_.setSingleShot(true);
    connect(&fileRulePump_, &QTimer::timeout, this, &CFSModel::pumpFileRules);
    fileRuleCompleteTimer_.setSingleShot(true);
    connect(&fileRuleCompleteTimer_, &QTimer::timeout, this, &CFSModel::completeFileRuleStyles);
    fileRuleGraceTimer_.setSingleShot(true);
    connect(&fileRuleGraceTimer_, &QTimer::timeout, this, &CFSModel::endFileRuleGrace);
    connect(this, &QAbstractItemModel::modelAboutToBeReset, this, &CFSModel::resetFileRules);
    iconApplyTimer_.setSingleShot(true); iconApplyTimer_.setInterval(0);
    connect(&hc::wfx::Pictures::Shared(), &hc::wfx::Pictures::Ready, this, [this](QObject* Owner) {
        if (Owner == this && !iconApplyTimer_.isActive()) iconApplyTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
    });
    connect(&iconApplyTimer_, &QTimer::timeout, this, [this] { applyRequestedIcons(); });
    hc::icons::FileIconService::Instance().Subscribe(this, [this] { if (!iconApplyTimer_.isActive()) iconApplyTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0); });
    auto& Cache = hc::columns::ValueCache::Shared();
    Cache.Configure(hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject());
    columnQueries_ = std::make_unique<hc::columns::QueryEngine>(hc::columns::WithLuaColumns(hc::wfx::WithFields(hc::columns::PluginFields::Instance().Loader()), columnView_.profile_), nullptr, &Cache);
    columnQueries_->SetTagLoader(hc::columns::PluginFields::Instance().TagLoader());
    collectTimer_.setInterval(16);
    connect(&collectTimer_, &QTimer::timeout, this, &CFSModel::pumpSort);
    rankApplyTimer_.setSingleShot(true);
    connect(&rankApplyTimer_, &QTimer::timeout, this, &CFSModel::applyDeferredRanks);
    connect(this, &QAbstractItemModel::modelAboutToBeReset, this, &CFSModel::resetSortWorker);
    columnQueries_->Changed = [this](const QSet<QString>& Paths) { columnResultsReady(Paths); };
    // Finished values wait while the user types or clicks, so navigation is never queued behind them.
    hc::ui::InputGate::SinceInput();
    columnQueries_->DeferWhile = [] { return hc::ui::InputGate::Busy(); };
    // 빈 목록은 바로 유효한 빈 색인이다. 평면 · 검색 결과는 빈 목록에서 시작해 묶음마다 이어 붙는다.
    connect(this, &QAbstractItemModel::modelReset, this, [this] {
        if (vecNode_.empty()) { queryRows_.Clear(); scriptRows_.clear(); queryRowsValid_ = true; }
        else queryRowsValid_ = false;
    });
    connect(this, &QAbstractItemModel::layoutChanged, this, [this] { queryRowsValid_ = false; });
    // 끝에 붙은 행은 바로 색인에 이어 붙인다(행당 해시 한 번). 값이 처음 도착할 때 300만 행을 한꺼번에 만들면
    // 1초 멈췄다. 그 밖의 삽입은 행 번호가 밀리므로 다음 조회 때 다시 만든다.
    connect(this, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex& Parent, int, int Last) {
        if (Parent.isValid() || Last != int(vecNode_.size()) - 1) queryRowsValid_ = false;
        else if (queryRowsValid_) extendQueryRows();
    });
    connect(this, &QAbstractItemModel::rowsRemoved, this, [this] { queryRowsValid_ = false; });
    connect(this, &QAbstractItemModel::rowsMoved, this, [this] { queryRowsValid_ = false; });
    connect(&hc::columns::PluginFields::Instance(), &hc::columns::PluginFields::Changed, this, [this] {
        queryRefreshTimer_.stop();
        columnQueries_->SetTagLoader(hc::columns::PluginFields::Instance().TagLoader());
        columnQueries_->SetLoader(hc::columns::WithLuaColumns(hc::wfx::WithFields(hc::columns::PluginFields::Instance().Loader()), columnView_.profile_)); clearRuleFields();
        if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
        refreshColumnSortRanks();
    });
    displaySettings_ = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    tracker_ = makeDirectoryTracker();
    connect(this, &CFSModel::sigRefreshCompleted, this, &CFSModel::updateDirectoryWatchBusy);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) {
        const auto Settings = hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject());
        windowWatchSuspended_ = Settings.pauseInBackground && State != Qt::ApplicationActive;
        tracker_->SetSuspended(windowWatchSuspended_ || !watchEnabled_);
        // 방금 끝난 파일 작업의 통지는 아직 모으는 중이거나 이름을 확인하는 중일 수 있다.
        // 감시를 멈추면 돌아올 때까지 옛 목록이 남으므로 결과를 직접 읽는다.
        if (windowWatchSuspended_ && watchedFileJob_.isValid() && (entryRefreshBusy_ || !watchedFileJob_.hasExpired(2000)))
            refreshWatchedDirectory();
        hc::icons::FileIconService::Instance().SetAutomaticRefresh(this, !Settings.Excludes(GetCurrentPathWithRoot())
            && (!Settings.pauseInBackground || State == Qt::ApplicationActive));
        if (State == Qt::ApplicationActive && !iconApplyTimer_.isActive()) iconApplyTimer_.start();
    });
    ApplyRefreshSettings();
}

void CFSModel::ApplyRefreshSettings()
{
    const auto Settings = hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject());
    tracker_->Configure(Settings);
    for (const auto& Directory : retainedDirectories_) Directory.tracker_->Configure(Settings);
    windowWatchSuspended_ = Settings.pauseInBackground && QGuiApplication::applicationState() != Qt::ApplicationActive;
    SetWatchEnabled(watchEnabled_, watchRetained_);
}

std::unique_ptr<QtDirectoryTracker> CFSModel::makeDirectoryTracker()
{
    auto Tracker = std::make_unique<QtDirectoryTracker>();
    Tracker->Configure(hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject()));
    Tracker->SetSuspended(windowWatchSuspended_ || !watchEnabled_);
    auto* Source = Tracker.get();
    connect(Source, &QtDirectoryTracker::RefreshRequired, this, [this, Source] {
        if (tracker_.get() == Source) refreshWatchedDirectory();
    });
    connect(Source, &QtDirectoryTracker::NamesChanged, this, [this, Source](const QStringList& Names) {
        if (tracker_.get() == Source) reconcileDirectoryNames(Names);
    });
    return Tracker;
}

void CFSModel::refreshWatchedDirectory()
{
    if (loading_ || !watchEnabled_ || !providerEnabled_ || HasPlaceholder()) return;
    invalidateDisplayIcons(false, 500);
    carryDirectorySizes_ = true; autoRefreshRequested_ = true; Refresh();
}

void CFSModel::retainDirectoryListing()
{
    const auto Key = property("hc.snapshotLocation").toString();
    if (Key.isEmpty() || Key != tracker_->LocationKey() || loading_ || entryRefreshBusy_ || searchResults_
        || elevatedDirectorySession_ || !acceptedProvider_ || !pageSource_ || navigationError_
        || tracker_->CoveredIdentity().empty()) return;
    // Keep the outgoing raw snapshot and its continuous watch together. A
    // second slot lets a history target survive parking the current directory.
    std::erase_if(retainedDirectories_, [&](const auto& Directory) { return Directory.key_ == Key; });
    if (retainedDirectories_.size() == 2) retainedDirectories_.erase(retainedDirectories_.begin());
    tracker_->SetSuspended(true);
    retainedDirectories_.push_back({Key, acceptedProvider_, pageSource_, std::move(tracker_)});
    tracker_ = makeDirectoryTracker();
}

hc::storage::Locator CFSModel::WorkspaceLocation() const
{
    if (recoveryLocation_) return *recoveryLocation_;
    if (placeholder_) return *placeholder_;
    const auto Root = GetRoot();
    if (!Root) return {};
    auto At = Root->ReadLocation(GetCurrentPathWithRoot());
    if (At.kind_ == hc::storage::LocatorKind::Archive && !At.nesting_.empty()) {
        if (auto Mount = hc::remote::panel::ParsePath(Root->property("hc.remoteMount").toString()); Mount && !Mount->nesting_.empty()) {
            auto Member = At.nesting_.back().entry_;
            if (Member.size() > 1 && Member.starts_with('/')) Member.erase(0, 1);
            Mount->nesting_.back().entry_ = Member;
            return *Mount;
        }
    }
    return At;
}

void CFSModel::NotifyComputerChange()
{
    if (hc::ui::IsDriveList(WorkspaceLocation())) tracker_->Invalidate();
}

void CFSModel::NotifyNetworkChange()
{
    const auto Location = WorkspaceLocation();
    if ((Location.kind_ == hc::storage::LocatorKind::Smb && Location.root_ == "\\")
        || (Location.kind_ == hc::storage::LocatorKind::Shell && Location.root_ == "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}"))
        tracker_->Invalidate();
}


void CFSModel::SetSelectionInputActive(bool Active)
{
    if (selectionInputActive_ == Active) return;
    selectionInputActive_ = Active;
    // Keep native notifications pending until a held selection key is released.
    updateDirectoryWatchBusy();
}

void CFSModel::SetWatchEnabled(bool Enabled, bool RetainCoverage)
{
    // 숨은 탭은 다른 PC의 알림을 받지 않는다. 다시 보일 때 그 사이의 변화를 읽는다.
    const bool Peer = hc::remote::panel::IsPeer(WorkspaceLocation());
    if (!Enabled && (Peer ? watchEnabled_ : !RetainCoverage && tracker_->NotificationsAvailable())) directoryWatchGap_ = true;
    watchEnabled_ = Enabled;
    watchRetained_ = RetainCoverage;
    tracker_->SetSuspended(windowWatchSuspended_ || !Enabled);
    if (!Enabled && !RetainCoverage) {
        tracker_->SetLocation({});
        retainedDirectories_.clear();
    }
    if (!loading_) configureDirectoryWatch(WorkspaceLocation());
    if (Enabled && !loading_ && std::exchange(directoryWatchGap_, false)) {
        if (Peer || tracker_->NotificationsAvailable()) tracker_->Invalidate();
        else if (const auto Coverage = tracker_->Coverage()) Coverage->needsBaseline_ = true;
    }
}

void CFSModel::updateDirectoryWatchBusy()
{
    tracker_->SetBusy(loading_ || pageBusy_ || selectionInputActive_ || entryRefreshBusy_);
}

bool CFSModel::UsesDetailedDirectoryWatch() const
{
    // 휴지통 보기에서는 $R 하나의 변화가 $I 와 짝을 이룬다. 이름 하나씩 고치지 않고 목록을 다시 만든다( $I 는 다시 읽지 않는다 ).
    return watchEnabled_ && tracker_->NotificationsAvailable() && !elevatedDirectorySession_ && !searchResults_ && !IsRecycleView();
}

bool CFSModel::ApplyWatchedFileJob(const QStringList& RemovedNames, bool ChangesMetadata)
{
    if ((!watchEnabled_ && !watchRetained_) || elevatedDirectorySession_ || searchResults_ || IsRecycleView() || !tracker_->CoversNames()
        || (ChangesMetadata && !tracker_->CoversMetadata()) || !pageSource_) return false;
    // 다른 프로그램을 쓰는 동안에는 감시가 멈춰 있어 통지가 목록에 반영되지 않는다.
    // 숨은 탭은 다시 선택할 때 모아 둔 통지를 처리하므로 여기서 읽지 않는다.
    if (windowWatchSuspended_ && watchEnabled_) { refreshWatchedDirectory(); return true; }
    watchedFileJob_.start();
    // The native feed is armed throughout the job. Confirm visible removals
    // promptly from its result as well, without losing concurrent external changes.
    const auto Location = WorkspaceLocation();
    const auto Prefix = Location.root_ + (Location.root_.ends_with('\\') ? "" : "\\");
    QStringList Pending;
    for (const auto& Name : RemovedNames) {
        hc::storage::EntrySnapshot Entry;
        Entry.locator_ = {Location.kind_, Prefix + Name.toStdString()};
        if (index_.Row(hc::workspace::SelectionKey(Entry)) >= 0) Pending.append(Name);
    }
    tracker_->VerifyNames(Pending);
    return true;
}

void CFSModel::configureDirectoryWatch(const hc::storage::Locator& Location)
{
    const auto Root = GetRoot();
    using hc::storage::LocatorKind;
    const auto Path = watchedFolder(Location);
    const auto Parts = QDir::fromNativeSeparators(Path).split('/', Qt::SkipEmptyParts);
    const bool NativeKind = Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb;
    const bool SharePath = Path.startsWith("\\\\") && Parts.size() >= 2;
    const bool DrivePath = Path.size() >= 3 && Path[1] == ':' && Path[2] == '\\';
    const auto Native = Root && NativeKind && Location.nesting_.empty() && (SharePath || DrivePath) ? Path : QString{};
    const bool Remote = !Native.isEmpty() && (Root->IsRemote() || isNetworkLocation(Location));
    if ((watchEnabled_ || watchRetained_) && Root && providerEnabled_ && !searchResults_)
        tracker_->SetLocation(hc::workspace::LocationKey(Location), Native, Path, Remote);
    else tracker_->SetLocation({});
    // 다른 PC의 폴더는 그 PC가 변화를 알린다. 보이는 탭만 구독한다.
    using hc::remote::panel::PeerWatch;
    const bool Peer = watchEnabled_ && Root && !searchResults_ && hc::remote::panel::IsPeer(Location);
    if (Peer && !peerWatch_)
        peerWatch_ = new PeerWatch(this, [this](bool Armed) { tracker_->SetNotified(Armed); }, [this] { tracker_->Invalidate(); });
    if (peerWatch_) peerWatch_->Follow(Peer ? std::optional(Location) : std::nullopt);
}

void CFSModel::reconcileDirectoryNames(const QStringList& Names)
{
    using namespace hc::storage;
    if (!UsesDetailedDirectoryWatch() || !pageSource_ || !pageView_ || !acceptedProvider_) {
        if (watchEnabled_ && GetRoot()) tracker_->Invalidate();
        return;
    }
    const auto Location = WorkspaceLocation();
    const auto Prefix = Location.root_ + (Location.root_.ends_with('\\') ? "" : "\\");
    struct KnownRow {
        std::optional<EntrySnapshot> entry_, preceding_, following_;
        bool hasOrder_ = false;
    };
    std::map<std::string, KnownRow, std::less<>> Known;
    for (const auto& Name : Names) {
        if (Name.isEmpty() || Name == "." || Name == ".." || Name.contains(QChar(0))
            || Name.contains('\\') || Name.contains('/') || Name.contains(':') || Name.contains('*') || Name.contains('?')) {
            tracker_->Invalidate(); return;
        }
        auto Path = Prefix + Name.toStdString();
        EntrySnapshot Lookup;
        Lookup.locator_ = {Location.kind_, Path};
        const int Row = index_.Row(hc::workspace::SelectionKey(Lookup));
        const auto ModelRow = Row + rowCount() - int(pageView_->Count());
        KnownRow Previous;
        if (Row >= 0 && ModelRow >= 0 && ModelRow < vecNode_.size()) {
            const auto& Candidate = vecNode_[ModelRow]->storageEntry_;
            if (Candidate && Candidate->locator_ == Lookup.locator_) {
                Previous.entry_ = *Candidate;
                if (Names.size() == 1 && UsesIndexedOrder() && pageSorts_ == columnSorts_) {
                    if (ModelRow > 0) Previous.preceding_ = vecNode_[ModelRow - 1]->storageEntry_;
                    if (ModelRow + 1 < vecNode_.size()) Previous.following_ = vecNode_[ModelRow + 1]->storageEntry_;
                    Previous.hasOrder_ = true;
                } else if (Names.size() == 1 && !UsesIndexedOrder() && columnSortRanks_.size() == vecNode_.size()
                    && completedSorts_ == columnSorts_ && !columnSorts_.isEmpty()) {
                    const auto Rank = columnSortRanks_[ModelRow];
                    if (const auto Before = columnSortRanks_.indexOf(Rank - 1); Before >= 0)
                        Previous.preceding_ = vecNode_[Before]->storageEntry_;
                    if (const auto After = columnSortRanks_.indexOf(Rank + 1); After >= 0)
                        Previous.following_ = vecNode_[After]->storageEntry_;
                    Previous.hasOrder_ = true;
                }
            }
        }
        Known.emplace(std::move(Path), std::move(Previous));
    }
    const auto Source = pageSource_, View = pageView_;
    const auto Provider = acceptedProvider_;
    const auto Navigation = generation_, PageGeneration = pageGeneration_;
    const auto Sorts = columnSorts_;
    const auto TextOptions = sortTextOptions();
    const auto Query = pageQuery_, Match = pageMatch_;
    const bool ShowHidden = pageShowHidden_, Indexed = UsesIndexedOrder();
    const auto RefreshSettings = hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject());
    const bool Append = RefreshSettings.appendNewEntries, AlreadyAppended = appendOrder_;
    auto Compare = pageComparison(GetCurrentPathWithRoot());
    const bool Fast = canReplaceEntryRows() && Compare.HasValue() && (Append || !AlreadyAppended);
    const bool DiffRows = canApplyListingDelta() && Indexed && !Append;
    const bool PrepareRanks = hasPlainNameColumn(columnView_);
    if (!Compare.HasValue()) Compare = pageComparison({}, true);
    OperationContext Context;
    Context.stopToken_ = entryRefreshStop_.get_token();
    Context.workerRead_ = true;
    Context.directoryEntryName_ = true;
    const auto Rules = fileColorRules_;
    const auto RuleGeneration = fileRuleLoadGeneration_;
    const bool Dark = colorScheme_.IsDarkMode;
    entryRefreshBusy_ = true;
    updateDirectoryWatchBusy();

    struct UpdatedListing {
        PagedEntryIndex::Changes replacements_;
        std::shared_ptr<PagedEntryIndex> source_, view_;
        std::vector<EntrySnapshot> entries_;
        std::vector<hc::settings::FileRuleResult> styles_;
        PreparedListing prepared_;
    };
    using UpdateResult = Result<UpdatedListing>;
    auto* Watcher = new QFutureWatcher<UpdateResult>(this);
    connect(Watcher, &QFutureWatcher<UpdateResult>::finished, this,
        [this, Watcher, Names, Source, View, Navigation, PageGeneration, Sorts, TextOptions, Query, Match, ShowHidden, Append, RuleGeneration, Dark] {
        auto Result = Watcher->future().takeResult();
        Watcher->deleteLater();
        auto Apply = [this, Result = std::move(Result), Names, Source, View, Navigation, PageGeneration,
            Sorts, TextOptions, Query, Match, ShowHidden, Append, RuleGeneration, Dark]() mutable {
            if (Navigation != generation_) return;
            entryRefreshBusy_ = false;
            updateDirectoryWatchBusy();
            if (!watchEnabled_ || windowWatchSuspended_) {
                if (watchRetained_ || watchEnabled_) tracker_->VerifyNames(Names);
                return;
            }
            if (Source != pageSource_ || View != pageView_ || PageGeneration != pageGeneration_ || Sorts != columnSorts_
                || TextOptions != sortTextOptions() || Query != pageQuery_ || Match != pageMatch_ || ShowHidden != pageShowHidden_) {
                tracker_->VerifyNames(Names);
                return;
            }
            if (!Result.HasValue()) { tracker_->Invalidate(); return; }
            auto& Update = Result.Value();
            if (!Update.source_ && !canReplaceEntryRows()) { tracker_->VerifyNames(Names); return; }
            automaticRefresh_ = true;
            const auto Finish = qScopeGuard([this] { automaticRefresh_ = false; });
            if (!Update.source_) {
                if (Update.replacements_.empty()) return;
                hc::startup::Span Trace("listing.publishEntries");
                pageSource_ = Source->ReplaceEntries(Update.replacements_);
                pageView_ = Source == View ? pageSource_ : View->ReplaceEntries(Update.replacements_);
                applyEntryReplacements(Update.replacements_);
                emit PageChanged();
                emit sigRefreshCompleted();
            } else {
                carryDirectorySizes_ = true;
                pageSource_ = std::move(Update.source_);
                pageView_ = std::move(Update.view_);
                appendOrder_ = Append;
                if (Update.prepared_.delta_ && canApplyListingDelta() && UsesIndexedOrder()
                    && rowCount() == Update.prepared_.delta_->previousCount_ + 1 && !Update.prepared_.nameRanks_.isEmpty())
                    applyListingDelta(std::move(Update.entries_), std::move(Update.prepared_));
                else
                    publishProvider(std::move(Update.entries_), fileRuleSeedsUsable(RuleGeneration, Dark)
                        ? std::move(Update.styles_) : std::vector<hc::settings::FileRuleResult>{}, std::move(Update.prepared_));
                emit PageChanged();
                emit sigRefreshCompleted();
            }
        };
        applyListingWhenIdle(std::move(Apply), Navigation);
    });
    Watcher->setFuture(QtConcurrent::run([Source, View, Provider, Context, Location, Known = std::move(Known),
        Compare, Query, Match, ShowHidden, Indexed, Fast, DiffRows, PrepareRanks, TextOptions, Append, AlreadyAppended, Rules, Dark]() mutable -> UpdateResult {
        try {
            UpdatedListing Update;
            auto& Changes = Update.replacements_;
            const auto Visible = [&](const EntrySnapshot& Entry) {
                return (ShowHidden || !(Entry.attributes_ & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                    && hc::workspace::DirectoryIndex{}.Matches(Entry, Query, Match);
            };
            bool SameRows = Fast, SamePaths = true, Removed = false;
            {
                hc::startup::Span Trace("listing.resolveChangedEntries");
                for (const auto& [Path, Previous] : Known) {
                    const auto& Old = Previous.entry_;
                    if (const auto Failure = Context.Check(Provider->Id())) return *Failure;
                    auto Entry = Provider->Resolve({Location.kind_, Path}, Context).get();
                    if (!Entry.HasValue()) {
                        if (Entry.Failure().category_ != ErrorCategory::NotFound) return Entry.Failure();
                        Changes.try_emplace(Path, std::nullopt);
                        SameRows = SamePaths = false;
                        Removed = true;
                        continue;
                    }
                    auto& Next = Entry.Value();
                    if (Next.locator_.root_ != Path) {
                        Changes.try_emplace(Path, std::nullopt);
                        SameRows = SamePaths = false;
                    }
                    if (!Old) SamePaths = false;
                    if (!Old || Old->directory_ != Next.directory_ || (Indexed && !Visible(Next))) SameRows = false;
                    if (SameRows && !Append && Compare.Value()) {
                        const auto& Less = Compare.Value();
                        const bool OrderChanged = Less(*Old, Next) || Less(Next, *Old);
                        if (OrderChanged && (!Previous.hasOrder_
                            || (Previous.preceding_ && Less(Next, *Previous.preceding_))
                            || (Previous.following_ && Less(*Previous.following_, Next)))) SameRows = false;
                    }
                    // An existing revision can be unchanged after notification.
                    // Keep the probe so row-level presentation caches can be invalidated.
                    auto Canonical = Next.locator_.root_;
                    Changes.insert_or_assign(std::move(Canonical), std::move(Next));
                }
            }
            if (Removed) {
                auto ParentContext = Context; ParentContext.directoryEntryName_ = false;
                auto Parent = Provider->Resolve(Location, ParentContext).get();
                if (!Parent.HasValue()) return Parent.Failure();
                if (!Parent.Value().directory_) return Error{ErrorCategory::NotFound, "directory-change-parent"};
            }
            const bool Sparse = SamePaths && Source->ReplacementCount() + Changes.size() <= 1024;
            if (SameRows && Sparse) return Update;
            hc::startup::Span Trace("listing.mergeChangedEntries");
            auto NewSource = Sparse ? Result<std::shared_ptr<PagedEntryIndex>>(Source->ReplaceEntries(Changes))
                : Source->Reconcile(std::move(Changes), Context);
            if (!NewSource.HasValue()) return NewSource.Failure();
            if (Append) {
                auto Ordered = AlreadyAppended ? Source : View;
                if (!AlreadyAppended && !Indexed) {
                    auto Sorted = Source->Project(Compare.Value(), {}, Context, {});
                    if (!Sorted.HasValue()) return Sorted.Failure();
                    Ordered = std::move(Sorted.Value());
                }
                NewSource = hc::refresh::AppendNewEntries(NewSource.Value(), Ordered, {}, Context);
                if (!NewSource.HasValue()) return NewSource.Failure();
            }
            auto NewView = NewSource;
            if (NewSource.Value()->Count() > IndexedOrderThreshold)
                NewView = NewSource.Value()->Project(Append ? hc::refresh::ArrivalOrder() : Compare.Value(), Visible, Context, {});
            if (!NewView.HasValue()) return NewView.Failure();
            auto Page = NewView.Value()->Read(0, (std::numeric_limits<std::size_t>::max)(), Context);
            if (!Page.HasValue()) return Page.Failure();
            Update.entries_ = std::move(Page.Value().entries_);
            Update.prepared_ = prepareListing(Update.entries_, PrepareRanks, TextOptions, Context.stopToken_);
            if (DiffRows && !Context.stopToken_.stop_requested()) {
                const auto Previous = View->Read(0, (std::numeric_limits<std::size_t>::max)(), Context);
                if (Previous.HasValue()) Update.prepared_.delta_ = prepareListingDelta(Previous.Value().entries_, Update.entries_);
            }
            if (!Update.prepared_.delta_) Update.styles_ = seedFileRuleStyles(Rules, Update.entries_, Dark, Context.stopToken_);
            Update.source_ = std::move(NewSource.Value());
            Update.view_ = std::move(NewView.Value());
            return Update;
        } catch (const std::exception&) { return Error{ErrorCategory::Internal, "directory-change-worker"}; }
    }));
}

void CFSModel::applyEntryReplacements(const hc::storage::PagedEntryIndex::Changes& Updates)
{
    QModelIndexList ChangedDirectories;
    QSet<QString> Families;
    for (const auto& Binding : columnView_.VecColumns) Families.unite(bindingFamilies(Binding));
    for (const auto& Script : columnView_.profile_.scripts_) {
        Families.insert(hc::columns::ScriptPrefix(Script).chopped(1));
        for (const auto& Field : Script.dependencies_) Families.insert(hc::columns::QueryFamily(Field));
    }
    for (const auto& Field : fileColorRules_.RequiredFields()) {
        const auto Family = hc::columns::QueryFamily(Field);
        if (!Family.isEmpty()) Families.insert(Family);
    }
    for (const auto& [Path, Entry] : Updates) {
        if (!Entry) continue;
        const int Row = index_.Row(hc::workspace::SelectionKey(*Entry)) + rowCount() - int(pageView_->Count());
        if (Row < 0 || Row >= vecNode_.size()) continue;
        const auto Previous = vecNode_[Row];
        if (!Previous->storageEntry_ || Previous->storageEntry_->locator_ != Entry->locator_) continue;
        auto Item = makePreparedItem(*Entry, prepareFileRow(*Entry));
        Item->Icon = Previous->Icon;
        if (Entry->directory_) {
            if (Previous->directorySize_) {
                directorySizeStale_.remove(QString::fromStdString(hc::storage::Serialize(Previous->storageEntry_->id_)));
                directorySizeStale_.insert(QString::fromStdString(hc::storage::Serialize(Entry->id_)));
                Item->directorySize_ = Previous->directorySize_;
                Item->Size_ = Previous->Size_;
            }
            ChangedDirectories.append(index(Row, 0));
        } else {
            totalSize_ -= Previous->Size_;
            totalSize_ += Item->Size_;
        }
        const auto QueryPath = queryPath(Previous);
        if (Previous->Attributes_ != Item->Attributes_) {
            hc::icons::FileIconService::Instance().InvalidatePaths({QDir::toNativeSeparators(QueryPath)}, 500);
            if (!iconApplyTimer_.isActive()) iconApplyTimer_.start();
        }
        for (const auto& Family : Families) {
            columnQueries_->InvalidateFamily(QueryPath, Family);
            ruleFieldRequests_.remove(QueryPath + QChar(0) + Family);
        }
        ruleFields_.remove(QueryPath);
        ruleFieldsStale_.remove(QueryPath);
        if (auto* Style = displayedFileRules_.object(Row); Style && !Style->style_.pending_) {
            Style->item_ = Item;
            if (!Style->expiresAt_) {
                Style->expiresAt_ = fileRuleDisplayClock_.elapsed() + 500;
                if (!fileRuleDisplayTimer_.isActive()) fileRuleDisplayTimer_.start(500);
            }
        } else displayedFileRules_.remove(Row);
        index_.Replace(*Entry);
        vecNode_[Row] = Item;
        if (querySort_ && !sortStopped_) {
            if (Row < collector_.Count()) {
                networkSkipped_.remove(Row);
                collector_.Retry(Row);
            }
            columnQueries_->SetCollecting(true);
            collectTimer_.start();
        }
        createBuiltFsValues(Item, -1);
        if (columnCount()) emit dataChanged(index(Row, 0), index(Row, columnCount() - 1));
    }
    if (!ChangedDirectories.isEmpty()) RequestDirectorySizes(ChangedDirectories, true);
}

void CFSModel::SetPlaceholder(const hc::storage::Locator& Location, const QString& Reason, bool Pending)
{
    if (Pending && tracker_->LocationKey() != hc::workspace::LocationKey(Location)) retainDirectoryListing();
    automaticRefresh_ = autoRefreshRequested_ = false;
    elevatedDirectorySession_.reset();
    CancelNavigation(); tracker_->SetLocation({});
    columnQueries_->Reset(); clearRuleFields();
    beginResetModel(); vecNode_.clear(); fileCount_ = directoryCount_ = 0; totalSize_ = 0;
    vecFs_.clear(); acceptedRoots_.clear(); acceptedProvider_.reset(); path_.clear(); acceptedPath_.clear();
    placeholder_ = Location; recoveryLocation_.reset(); index_.Publish({}); setProperty("hc.snapshotLocation", QString{});
    pageSource_.reset(); pageView_.reset();
    endResetModel();
    emit PageChanged();
    // Connection preparation is not a terminal failure. Publishing it would
    // consume the command correlation before the actual navigation completes.
    if (Pending) { navigationError_.reset(); return; }
    navigationError_ = hc::storage::Error{hc::storage::ErrorCategory::Unavailable, Reason.toStdString(), {}, {}, true, "retry"};
    publishNavigationFallback(Location);
    emit sigNavigationFailed(Reason); emit sigRefreshCompleted();
}

void CFSModel::ClearPlaceholder() { placeholder_.reset(); recoveryLocation_.reset(); navigationError_.reset(); }

void CFSModel::publishNavigationFallback(const hc::storage::Locator& Location)
{
    // A failed first listing still needs a selectable escape route. Keep this
    // synthetic parent outside the provider snapshot and every file operation.
    tracker_->SetLocation({}); columnQueries_->Reset(); clearRuleFields();
    pageSource_.reset(); pageView_.reset(); index_.Publish({});
    beginResetModel();
    recoveryLocation_ = Location;
    auto Parent = std::make_shared<nsHC::CFileSourceT>();
    Parent->Name_ = ".."; Parent->Attributes_ = FILE_ATTRIBUTE_DIRECTORY;
    vecNode_ = {Parent};
    fileCount_ = directoryCount_ = 0; totalSize_ = 0;
    nameSortRanks_.clear(); columnSortRanks_.clear();
    createBuiltFsValues(vecNode_);
    endResetModel(); emit PageChanged();
}

void CFSModel::ChangeDirectory(const QString& Child)
{
    if (const auto Root = GetRoot(); Root && Root->property("hc.git.mount").isValid()) {
        if (Child != ".." || !IsRoot() || vecFs_.size() < 2) { CFsModelT::ChangeDirectory(Child); return; }
        setProperty("hc.parentNavigation", true);
        setProperty("hc.parentFocusName", Root->property("hc.git.member"));
        SetCurrentPath(Root->property("hc.git.return").toString());
        vecFs_.removeLast();
        Refresh();
        return;
    }
    if (const auto Root = GetRoot(); !recoveryLocation_ && !placeholder_ && Root && Root->GetRoot().startsWith("git://")) {
        // 표시 이름이 UTF-8이 아닐 수도 있어 원본 주소의 조각만 이동한다.
        auto Relative = QDir::fromNativeSeparators(GetCurrentPath());
        if (!Relative.endsWith('/')) Relative += '/';
        if (Child.startsWith('/') || Child.startsWith('\\')) Relative = QDir::fromNativeSeparators(Child);
        else {
            if (Child == ".") return;
            for (const auto& Part : QDir::fromNativeSeparators(Child).split('/', Qt::SkipEmptyParts)) {
                if (Part == ".") continue;
                if (Part != "..") { Relative += QString::fromLatin1(QUrl::toPercentEncoding(Part)) + '/'; continue; }
                if (Relative == "/") continue;
                Relative.chop(1);
                if (Child == "..") setProperty("hc.parentFocusName", QUrl::fromPercentEncoding(Relative.section('/', -1).toLatin1()));
                Relative.truncate(Relative.lastIndexOf('/') + 1);
            }
        }
        setProperty("hc.parentNavigation", Child == "..");
        setProperty("hc.restoreTicket", {});
        SetCurrentPath(Relative.replace('/', '\\'));
        Refresh();
        return;
    }
    if (const auto Root = GetRoot(); !recoveryLocation_ && !placeholder_ && Root && hc::remote::panel::IsRemote(Root->GetRoot())) {
        const auto At = WorkspaceLocation();
        if (At.kind_ == hc::storage::LocatorKind::Archive && Root->property("hc.remoteMount").isValid()) {
            // The mounted archive is its own root. Inside it the folders work like those of a local archive.
            if (Child != ".." || !IsRoot() || vecFs_.size() < 2) { CFsModelT::ChangeDirectory(Child); return; }
            auto Name = hc::remote::panel::LastSegment(At, hc::settings::AppSettings().CommittedObject()["connections"].toObject());
            if (Name.endsWith('!')) Name.chop(1);
            setProperty("hc.restoreTicket", {});
            setProperty("hc.parentNavigation", true);
            setProperty("hc.parentFocusName", Name);
            SetCurrentPath(static_cast<nsHC::CFSPack*>(Root.get())->GetParent());
            vecFs_.removeLast();
            Refresh();
            return;
        }
        const auto Path = hc::remote::panel::Path(At);
        std::optional<hc::remote::Location> Next;
        if (Child == "..") Next = hc::remote::panel::UpVisible(At);
        else if (Child.startsWith('/') || Child.startsWith('\\'))
            Next = hc::remote::panel::ParsePath(Root->GetRoot() + QString(Child).replace('\\', '/'));
        else if (Child.isEmpty()) Next = At;
        else Next = hc::remote::panel::ParsePath(Path + (Path.endsWith('/') ? "" : "/") + Child);
        if (!Next) return;
        auto Leaving = Child == ".." ? hc::remote::panel::LastSegment(At,
            hc::settings::AppSettings().CommittedObject()["connections"].toObject()) : QString{};
        // 다른 PC에서 연 압축 파일의 맨 위에서 나간다.
        if (At.kind_ == hc::storage::LocatorKind::Archive && At.nesting_.back().entry_ == "/" && Leaving.endsWith('!')) Leaving.chop(1);
        setProperty("hc.restoreTicket", {});
        setProperty("hc.parentNavigation", Child == "..");
        setProperty("hc.parentFocusName", Leaving);
        SetCurrentPath(hc::remote::panel::Path(*Next).mid(Root->GetRoot().size()).replace('/', '\\'));
        Refresh();
        return;
    }
    if (recoveryLocation_ && hc::remote::panel::IsRemote(*recoveryLocation_) && Child != "..") {
        const auto At = hc::remote::panel::Path(*recoveryLocation_);
        auto Next = hc::remote::panel::ParsePath(At + (At.endsWith('/') ? "" : "/") + Child);
        if (Next) {
            hc::workspace::TabState Target; Target.location_ = *Next;
            RestoreWorkspaceLocation(this, Target);
        }
        return;
    }
    if (Child == ".." && recoveryLocation_) {
        hc::workspace::TabState Target;
        Target.location_ = hc::workspace::RecoveryParentLocation(*recoveryLocation_);
        if (!providerEnabled_ && Target.location_.kind_ == hc::storage::LocatorKind::Shell) {
            // The compatibility reader needs CFSShell's native item enumeration.
            const bool Desktop = Target.location_.root_ == "::{00021400-0000-0000-C000-000000000046}";
            ClearPlaceholder(); failedNavigationRetry_ = {};
            SetRoot(nsHC::TySpFileSystem(new nsHC::CFSShell(Desktop ? FOLDERID_Desktop : FOLDERID_ComputerFolder)));
            SetCurrentPath("\\"); Refresh();
            return;
        }
        RestoreWorkspaceLocation(this, Target);
        return;
    }
    const auto Leaving = Child == ".." && !recycleRaw_ ? hc::recycle::Locate(GetCurrentPathWithRoot()) : hc::recycle::Place{};
    if (Leaving.kind_ == hc::recycle::Place::Kind::Item && recycleFromAllDrives_) {
        SetRoot(nsHC::TySpFileSystem(new nsHC::CFSShell(FOLDERID_RecycleBinFolder)));
        SetCurrentPath("\\");
        setProperty("hc.parentFocusName", hc::recycle::LeafName(Leaving.item_)); setProperty("hc.parentNavigation", true);
        setProperty("hc.parentFocusPath", Leaving.item_);
        Refresh();
        return;
    }
    CFsModelT::ChangeDirectory(Child);
    // 목록의 이름은 원래 이름이라 디스크 이름으로는 떠난 폴더를 찾지 못한다.
    if (Leaving.kind_ == hc::recycle::Place::Kind::Item) setProperty("hc.parentFocusPath", Leaving.item_);
}

bool CFSModel::IsRecycleView() const
{
    return !searchResults_ && !placeholder_ && !recoveryLocation_ && hc::recycle::IsViewProvider(acceptedProvider_.get());
}

void CFSModel::SetRecycleRaw(bool Raw)
{
    if (recycleRaw_ == Raw) return;
    recycleRaw_ = Raw; if (Raw) recycleOthers_ = false;
    Refresh();
}

void CFSModel::SetRecycleOthers(bool Others)
{
    if (recycleOthers_ == Others) return;
    recycleOthers_ = Others; if (Others) recycleRaw_ = false;
    Refresh();
}

void CFSModel::OpenRecycleOthers(std::shared_ptr<hc::permissions::DirectoryElevationSession> Session)
{
    recycleOthers_ = true; recycleRaw_ = false;
    elevatedDirectorySession_ = std::move(Session);
    Refresh();
}

std::shared_ptr<hc::storage::IStorageProvider> CFSModel::recycleProvider(const hc::storage::Locator& At) const
{
    using namespace hc::recycle;
    if (recycleRaw_ || (At.kind_ != hc::storage::LocatorKind::Local && At.kind_ != hc::storage::LocatorKind::Shell)) return {};
    const auto Folder = At.kind_ == hc::storage::LocatorKind::Local && At.nesting_.empty() ? Locate(QString::fromStdString(At.root_)) : Place{};
    const bool Everywhere = IsShellBin(At);
    if (!Everywhere && Folder.kind_ != Place::Kind::Root && Folder.kind_ != Place::Kind::User) return {};
    if (!hc::settings::AppSettings().CommittedObject()["options"].toObject()["recycleView"].toBool(hc::defaults::DefaultValue("options/recycleView").toBool())) return {};
    if (recycleOthers_) return OtherUsersProvider();
    return Everywhere || Folder.IsView() ? ViewProvider() : nullptr;
}

QString CFSModel::columnPolicyPath(const hc::storage::Locator& At) const
{
    const auto Path = QString::fromStdString(At.root_);
    if (recycleProvider(At)) return hc::recycle::IsShellBin(At) ? QStringLiteral("*\\$Recycle.Bin") : hc::recycle::Locate(Path).RootPath();
    return recycleRaw_ && hc::recycle::Locate(Path).kind_ == hc::recycle::Place::Kind::Root ? Path + QStringLiteral("\\.") : Path;
}

QString CFSModel::watchedFolder(const hc::storage::Locator& At) const
{
    const auto Path = QDir::toNativeSeparators(QString::fromStdString(At.root_));
    if (hc::recycle::IsShellBin(At) || recycleOthers_ || !recycleProvider(At)) return Path;
    const auto Own = hc::recycle::OwnFolder(hc::recycle::Locate(Path).volume_);
    // 아직 아무것도 지우지 않은 드라이브에는 내 폴더가 없다. 상위 폴더를 보고 있으면 생기는 순간을 안다.
    return QFileInfo::exists(Own) ? Own : Path;
}

void CFSModel::normalizeRecyclePath()
{
    using hc::recycle::Place;
    const auto Root = GetRoot();
    if (!Root || (Root->GetFeatures() & nsHC::FS_FEA_PACK)) return;
    const auto At = Root->ReadLocation(retrieveRootWithPath());
    if (hc::recycle::IsShellBin(At)) { recycleRaw_ = false; recycleFromAllDrives_ = false; return; }
    const auto Folder = At.kind_ == hc::storage::LocatorKind::Local ? hc::recycle::Locate(QString::fromStdString(At.root_)) : Place{};
    if (Folder.kind_ == Place::Kind::None) { recycleRaw_ = recycleOthers_ = recycleFromAllDrives_ = false; return; }
    if (Folder.kind_ == Place::Kind::Item || Folder.kind_ == Place::Kind::Inside) {
        // 읽는 동안 vecFs_ 는 이미 새 위치다. 떠나온 곳은 마지막으로 받아들인 위치에 남아 있다.
        if (!acceptedRoots_.isEmpty() && hc::recycle::IsViewProvider(acceptedProvider_.get()))
            recycleFromAllDrives_ = hc::recycle::IsShellBin(acceptedRoots_.back()->ReadLocation(acceptedPath_));
        return;
    }
    recycleFromAllDrives_ = false;
    // 내 SID 폴더는 휴지통 자체와 같은 목록이다. 한 단계로 보여 위로 가기가 드라이브 루트로 이어지게 한다.
    if (Folder.kind_ == Place::Kind::User && (Folder.Own() || recycleOthers_) && recycleProvider(At))
        SetCurrentPath(Folder.RootPath().mid(Root->GetRoot().size()));
}

void CFSModel::watchRecycleFolders(const hc::storage::Locator& At)
{
    const bool Watched = watchEnabled_ && hc::recycle::IsShellBin(At) && recycleProvider(At);
    if (!Watched) { recycleWatch_.reset(); return; }
    const auto Folders = hc::recycle::LastSummary(At).folders_;
    if (recycleWatch_ && recycleWatch_->directories() == Folders) return;
    recycleWatch_ = std::make_unique<QFileSystemWatcher>();
    if (!Folders.isEmpty()) recycleWatch_->addPaths(Folders);
    connect(recycleWatch_.get(), &QFileSystemWatcher::directoryChanged, this, [this] { tracker_->Invalidate(); });
}

bool CFSModel::PutMetadata(const hc::storage::EntrySnapshot& Entry, const QMap<QString, QString>& Values, quint64 Generation)
{
    if (!index_.Put(Entry, Values, Generation)) return false;
    emit MetadataChanged(); return true;
}

CFSModel::~CFSModel()
{
    snapshotStop_.request_stop();
    fileRuleStop_.request_stop();
    hc::icons::FileIconService::Instance().Unsubscribe(this);
    everythingSession_.reset();
    flatSession_.reset(); flatRescan_.reset(); sortWorker_.reset(); stopFlatWatch();
    navigationStop_.request_stop(); iconStop_.request_stop(); pageStop_.request_stop(); directorySizeStop_.request_stop();
    entryRefreshStop_.request_stop();
    if (FsIconGatherer_)
    {
        if (FsIconGatherer_) FsIconGatherer_->requestInterruption();
        QThreadPool::globalInstance()->waitForDone();
        delete FsIconGatherer_;
    }
}

void CFSModel::CancelNavigation(bool Superseding)
{
    rereading_ = false;
    automaticRefresh_ = autoRefreshRequested_ = false;
    failedNavigationRetry_ = {};
    directorySizeStop_.request_stop(); directorySizeStop_ = std::stop_source{}; directorySizePending_.clear();
    setProperty("hc.restoreTicket", QString{}); setProperty("hc.restorePending", false);
    emit NavigationCancelled();
    navigationStop_.request_stop();
    const auto Generation = ++generation_;
    pageStop_.request_stop(); ++pageGeneration_; pageBusy_ = false;
    entryRefreshStop_.request_stop();
    entryRefreshStop_ = {};
    if (std::exchange(entryRefreshBusy_, false) && !Superseding) tracker_->Invalidate();
    updateDirectoryWatchBusy();
    if (!loading_) return;
    if (!Superseding)
    {
        loading_ = false;
        configureDirectoryWatch(WorkspaceLocation());
        navigationError_ = hc::storage::Error{hc::storage::ErrorCategory::Cancelled, "cancelled"};
        emit sigNavigationFailed("cancelled");
        emit sigRefreshCompleted();
        return;
    }
    // A superseding request starts in this same call. Publishing a cancelled
    // listing in between would flash a failure notice and consume a pending
    // selection restore, so only the request's outcome is reported now; the
    // panel settles as cancelled only if no request has arrived by the next turn.
    emit sigNavigationFailed("cancelled");
    QTimer::singleShot(0, this, [this, Generation] {
        if (generation_ != Generation || !loading_) return;
        loading_ = false;
        configureDirectoryWatch(WorkspaceLocation());
        navigationError_ = hc::storage::Error{hc::storage::ErrorCategory::Cancelled, "cancelled"};
        emit sigRefreshCompleted();
    });
}

void CFSModel::SetProviderEnabled(bool Enabled)
{
    if (providerEnabled_ == Enabled) return;
    CancelNavigation();
    // Legacy gatherers refer to model-owned rows. Drain them before changing modes.
    if (FsIconGatherer_)
    {
        if (FsIconGatherer_) FsIconGatherer_->requestInterruption();
        QThreadPool::globalInstance()->waitForDone();
    }
    providerEnabled_ = Enabled;
    pageSource_.reset(); pageView_.reset(); emit PageChanged();
    // The compatibility path performs synchronous legacy I/O. Automatic
    // rescans belong only to the asynchronous provider path.
    index_.Publish({}); SetWatchEnabled(watchEnabled_, watchRetained_);
    acceptedRoots_ = vecFs_;
    acceptedPath_ = path_;
    if (GetRoot()) Refresh();
}

bool CFSModel::RetryFailedNavigation(bool Elevated)
{
    auto Retry = std::exchange(failedNavigationRetry_, {});
    if (!Retry) return false;
    recoveryLocation_.reset();
    elevatedDirectoryRequest_ = Elevated;
    Retry();
    return true;
}

void CFSModel::DismissNavigationError()
{
    // Closing the dialog must not erase the only explanation and retry target
    // when there has never been a usable listing in this tab.
    if (recoveryLocation_) { emit sigRefreshCompleted(); return; }
    failedNavigationRetry_ = {};
    navigationError_.reset();
    emit sigRefreshCompleted();
}

void CFSModel::applyListingWhenIdle(std::function<void()> Apply, std::uint64_t Generation)
{
    auto* Timer = new QTimer(this);
    Timer->setInterval(16);
    QElapsedTimer Wait; Wait.start();
    connect(Timer, &QTimer::timeout, this, [this, Timer, Apply = std::move(Apply), Generation, Wait] {
        if (Generation == generation_ && Wait.elapsed() < hc::columns::QueryEngine::MaxDeferMs && hc::ui::InputGate::Busy()) return;
        Timer->stop(); Timer->deleteLater();
        if (Generation == generation_) Apply();
    });
    // A nonzero timer lets Windows drain native input ahead of a listing completion.
    Timer->start();
}

namespace
{
    using RawListing = hc::storage::Result<std::shared_ptr<hc::storage::PagedEntryIndex>>;

    // The index still receives every entry, including the initial visible batch.
    using FirstBatch = std::function<void(const std::vector<hc::storage::EntrySnapshot>&)>;
    class PreviewCursor final : public hc::storage::IEntryCursor
    {
      public:
        PreviewCursor(hc::storage::IEntryCursor &Source, FirstBatch Preview)
            : source_(Source), preview_(std::move(Preview)) {}
        hc::storage::Task<hc::storage::EntryPage> Next(size_t Count, hc::storage::OperationContext Context) override
        {
            if (!preview_) return source_.Next(Count, Context);
            return std::async(std::launch::deferred, [this, Count, Context] {
                auto Page = source_.Next(Count, Context).get();
                if (Page.HasValue() && !Page.Value().end_ && !Page.Value().entries_.empty())
                    std::exchange(preview_, {})(Page.Value().entries_);
                return Page;
            });
        }
      private:
        hc::storage::IEntryCursor &source_;
        FirstBatch preview_;
    };

    RawListing enumerateFolder(const std::shared_ptr<hc::storage::IStorageProvider>& Provider,
        const hc::storage::Locator& Location, const hc::storage::OperationContext& Context,
        const std::shared_ptr<hc::permissions::DirectoryElevationSession>& Session = {}, FirstBatch Preview = {})
    {
        hc::startup::Span Trace("listing.enumerate");
        auto Cursor = Session ? Session->Enumerate(QString::fromStdString(Location.root_), Context, Provider)
            : Provider->Enumerate(Location, Context).get();
        if (!Cursor.HasValue()) return Cursor.Failure();
        if (Preview) {
            PreviewCursor Stream(*Cursor.Value(), std::move(Preview));
            return hc::storage::PagedEntryIndex::Build(Stream, Context);
        }
        return hc::storage::PagedEntryIndex::Build(*Cursor.Value(), Context);
    }

    struct FolderRead : std::enable_shared_from_this<FolderRead> {
        using Cancellation = std::stop_callback<std::function<void()>>;
        QFuture<RawListing> future_;
        std::stop_source stop_;

        bool AddConsumer(std::stop_token Token) {
            {
                std::lock_guard Lock(mutex_);
                if (started_ || stop_.stop_requested()) return false;
                consumers_.push_back(Token);
            }
            cancellations_.push_back(std::make_unique<Cancellation>(Token, [Weak = weak_from_this()] {
                if (auto Read = Weak.lock()) Read->cancelIfUnused();
            }));
            return true;
        }
        void Start() {
            std::lock_guard Lock(mutex_);
            started_ = true;
        }
    private:
        void cancelIfUnused() {
            std::lock_guard Lock(mutex_);
            if (std::all_of(consumers_.begin(), consumers_.end(), [](const auto& Token) { return Token.stop_requested(); }))
                stop_.request_stop();
        }
        std::mutex mutex_;
        std::vector<std::stop_token> consumers_;
        std::vector<std::unique_ptr<Cancellation>> cancellations_;
        bool started_ = false;
    };

    // Coalesce the panels' requests queued for the same read. Once it starts,
    // a new subscriber may have missed an event before arming its own watcher.
    std::shared_ptr<FolderRead> shareFolderRead(const std::shared_ptr<hc::storage::IStorageProvider>& Provider,
        const hc::storage::Locator& Location, hc::storage::OperationContext Context)
    {
        using Key = QPair<quintptr, QString>;
        static QHash<Key, std::weak_ptr<FolderRead>> Reads;
        for (auto It = Reads.begin(); It != Reads.end();)
            if (It.value().expired()) It = Reads.erase(It); else ++It;
        const Key Scope{reinterpret_cast<quintptr>(Provider.get()), hc::workspace::LocationKey(Location)};
        auto Read = std::make_shared<FolderRead>();
        if (const auto Found = Reads.value(Scope).lock(); Found && Found->AddConsumer(Context.stopToken_)) return Found;
        Read->AddConsumer(Context.stopToken_);
        Context.stopToken_ = Read->stop_.get_token();
        // Projection workers may wait for this result. Keep reads in their own pool.
        static auto* FolderIoPool = [] {
            auto* Pool = new QThreadPool;
            Pool->setMaxThreadCount(2);
            return Pool;
        }();
        Read->future_ = QtConcurrent::run(FolderIoPool, [Read, Provider, Location, Context] {
            Read->Start();
            return enumerateFolder(Provider, Location, Context);
        });
        Reads.insert(Scope, Read);
        return Read;
    }
}

void CFSModel::refreshProvider()
{
    hc::startup::Span Trace("listing.dispatch");
    automaticRefresh_ = std::exchange(autoRefreshRequested_, false);
    const bool Elevated = std::exchange(elevatedDirectoryRequest_, false);
    failedNavigationRetry_ = {};
    directorySizeStop_.request_stop(); directorySizeStop_ = std::stop_source{}; directorySizePending_.clear();
    resetSortWorker();
    const bool PageWasBusy = pageBusy_;
    pageStop_.request_stop(); ++pageGeneration_; pageBusy_ = false;
    requestOnlyValues_ = false; columnQueries_->SetLoader(hc::columns::WithLuaColumns(hc::wfx::WithFields(hc::columns::PluginFields::Instance().Loader()), columnView_.profile_));
    using namespace hc::storage;
    navigationStop_.request_stop();
    navigationStop_ = std::stop_source{};
    const auto Generation = ++generation_;
    normalizeRecyclePath();
    const auto TargetRoots = vecFs_;
    const auto TargetPath = path_;
    const auto TargetFullPath = retrieveRootWithPath();
    const auto Root = GetRoot();
    if (!Root) return;
    const auto Location = Root->ReadLocation(retrieveRootWithPath());
    const auto Bin = recycleProvider(Location);
    const auto Provider = Bin ? Bin : Root->ReadProvider();
    const auto WatchedFolder = watchedFolder(Location);
    // 다른 PC의 압축 파일은 그 PC가 매번 새로 연다. 바꿔 낄 읽기 도구가 여기에는 없다.
    const bool ReusedArchive = Location.kind_ == LocatorKind::Archive && Provider == acceptedProvider_ && !hc::remote::panel::IsPeer(Location);
    const auto Session = Location.kind_ == LocatorKind::Local && elevatedDirectorySession_ && !Bin
        && elevatedDirectorySession_->Contains(QString::fromStdString(Location.root_)) ? elevatedDirectorySession_ : nullptr;
    const auto Key = hc::workspace::LocationKey(Location);
    rereading_ = hc::remote::panel::IsRemote(Location) && !HasPlaceholder() && property("hc.snapshotLocation").toString() == Key;
    if (tracker_->LocationKey() != Key) retainDirectoryListing();
    std::shared_ptr<PagedEntryIndex> CachedSource;
    std::string CachedIdentity;
    if (!automaticRefresh_ && !Elevated && !Session && Location.kind_ == LocatorKind::Local && !Root->IsRemote()
        && watchEnabled_ && property("hc.historyTarget").isValid()) {
        const auto Cached = std::find_if(retainedDirectories_.begin(), retainedDirectories_.end(),
            [&](const auto& Directory) { return Directory.key_ == Key && Directory.provider_ == Provider; });
        if (Cached != retainedDirectories_.end()) {
            CachedIdentity = Cached->tracker_->CoveredIdentity();
            if (!CachedIdentity.empty()) {
                CachedSource = std::move(Cached->source_);
                tracker_ = std::move(Cached->tracker_);
            }
            retainedDirectories_.erase(Cached);
        }
    }
    configureDirectoryWatch(Location);
    directoryWatchGap_ = false;
    watchedFileJob_.invalidate();
    entryRefreshStop_.request_stop();
    entryRefreshStop_ = {};
    entryRefreshBusy_ = false;
    if (!acceptedRoots_.isEmpty())
    {
        vecFs_ = acceptedRoots_;
        path_ = acceptedPath_;
    }
    navigationError_.reset();
    loading_ = true;
    tracker_->SetBusy(true);
    tracker_->SetSuspended(windowWatchSuspended_ || !watchEnabled_);
    if (!CachedSource) emit DirectoryReadStarted(TargetFullPath, Location.kind_ == LocatorKind::Archive);
    OperationContext Context;
    Context.requestId_ = std::to_string(Generation);
    Context.stopToken_ = navigationStop_.get_token();
    Context.freshEnumerationMetadata_ = true;
    Context.allowUnavailableChildMetadata_ = true;
    const auto RemoteCoverage = tracker_->Coverage();
    const auto SharedRead = !CachedSource && Location.kind_ == LocatorKind::Local && Provider && !Root->IsRemote()
        && !Session && !Elevated && !automaticRefresh_ && tracker_->NotificationsAvailable()
        && property("hc.snapshotLocation").toString() != hc::workspace::LocationKey(Location)
        ? shareFolderRead(Provider, Location, Context) : std::shared_ptr<FolderRead>{};
    struct Listing { std::shared_ptr<PagedEntryIndex> source_, view_; EntryPage page_; std::shared_ptr<hc::permissions::DirectoryElevationSession> session_; std::vector<hc::settings::FileRuleResult> styles_; PreparedListing prepared_;
        std::optional<DirectoryColumns> columns_; QVector<hc::columns::SortDefinition> sorts_; bool fallback_;
    };
    using ReadResult = Result<Listing>;
    const auto Rules = fileColorRules_; const auto RuleGeneration = fileRuleLoadGeneration_; const bool Dark = colorScheme_.IsDarkMode;
    DirectoryColumnSelector Select;
    if (!automaticRefresh_ && (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb || Bin))
        emit PrepareDirectoryColumns(columnPolicyPath(Location), Select);
    auto Compare = pageComparison(TargetFullPath);
    bool Fallback = !Compare.HasValue();
    if (Fallback) Compare = pageComparison(TargetFullPath, true);
    auto Sorts = columnSorts_; const auto Display = displaySettings_;
    const auto RefreshSettings = hc::refresh::Settings::FromJson(hc::settings::AppSettings().CommittedObject()["general"].toObject()["refresh"].toObject());
    const bool Append = automaticRefresh_ && RefreshSettings.appendNewEntries && pageSource_
        && property("hc.snapshotLocation").toString() == hc::workspace::LocationKey(Location);
    auto Previous = Append && UsesIndexedOrder() ? pageSource_ : std::shared_ptr<PagedEntryIndex>{};
    const bool SortPrevious = Previous && !appendOrder_;
    std::vector<EntrySnapshot> PreviousRows;
    if (Append && !Previous) {
        QVector<int> Order;
        for (int Row = 0; Row < vecNode_.size(); ++Row) if (vecNode_[Row]->storageEntry_) Order.append(Row);
        const auto& Ranks = columnSortRanks_.size() == vecNode_.size() ? columnSortRanks_ : nameSortRanks_;
        if (Ranks.size() == vecNode_.size()) std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return Ranks[A] < Ranks[B]; });
        for (const auto Row : Order) PreviousRows.push_back(*vecNode_[Row]->storageEntry_);
    }
    const auto Query = pageQuery_; const auto Match = pageMatch_; const auto ShowHidden = pageShowHidden_;
    const bool Native = Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb || Bin;
    const auto TextOptions = sortTextOptions();
    bool PrepareNameRanks = Native && hasPlainNameColumn(columnView_);
    const auto DeltaBase = automaticRefresh_ && !PageWasBusy && Location.kind_ == LocatorKind::Local
        && !Root->IsRemote() && !Append && !Fallback && Query.isEmpty() && UsesIndexedOrder() && canApplyListingDelta()
        && Sorts == pageSorts_ && property("hc.snapshotLocation").toString() == hc::workspace::LocationKey(Location)
        ? pageView_ : std::shared_ptr<PagedEntryIndex>{};
    QElapsedTimer Response;
    if (hc::remote::panel::IsRemote(Location)) {
        Response.start();
        setProperty("hc.responseMs", {});
    }
    auto* Watcher = new QFutureWatcher<ReadResult>(this);
    connect(Watcher, &QFutureWatcher<ReadResult>::finished, this, [this, Watcher, Response, Generation, TargetRoots, TargetPath, Provider, Location, Query, Match, ShowHidden, Display, Append, RuleGeneration, Dark, ReusedArchive, DeltaBase, TextOptions, CachedIdentity, InBin = bool(Bin)] {
        auto Result = Watcher->future().takeResult();
        if (Generation == generation_ && Response.isValid() && Result.HasValue() && !property("hc.responseMs").isValid())
            setProperty("hc.responseMs", Response.elapsed());
        Watcher->deleteLater();
        const bool Defer = Result.HasValue() && Result.Value().page_.entries_.size() > IndexedOrderThreshold;
        auto Apply = [this, Result = std::move(Result), Generation, TargetRoots, TargetPath, Provider, Location, Query, Match,
            ShowHidden, Display, Append, RuleGeneration, Dark, ReusedArchive, DeltaBase, TextOptions, CachedIdentity, InBin]() mutable {
            if (Generation != generation_) return;
            const auto EndAutomatic = qScopeGuard([this] { automaticRefresh_ = false; });
            loading_ = false;
            if (!CachedIdentity.empty() && (tracker_->CoveredIdentity() != CachedIdentity
                || (!Result.HasValue() && Result.Failure().category_ != ErrorCategory::Cancelled))) {
                // A parked handle can still point at a directory that was renamed
                // away. Reopen the path and establish a new baseline before use.
                tracker_->SetLocation({});
                vecFs_ = TargetRoots; path_ = TargetPath;
                refreshProvider();
                return;
            }
            if (!Result.HasValue())
            {
                // A changed container invalidates the mounted index. Retry once
                // with a new reader; old published entries retain their old reader.
                if (ReusedArchive && Result.Failure().category_ == ErrorCategory::StaleRevision) {
                    vecFs_ = TargetRoots; path_ = TargetPath;
                    GetRoot()->RefreshReadProvider(); refreshProvider(); return;
                }
                navigationError_ = Result.Failure();
                failedNavigationRetry_ = [this, TargetRoots, TargetPath] {
                    vecFs_ = TargetRoots;
                    path_ = TargetPath;
                    Refresh();
                };
                if (acceptedRoots_.isEmpty()) publishNavigationFallback(Location);
                else configureDirectoryWatch(WorkspaceLocation());
                emit sigNavigationFailed(QString::fromStdString(Result.Failure().code_));
                emit sigRefreshCompleted();
                if (Result.Failure().category_ != ErrorCategory::Cancelled)
                    emit DirectoryReadFailed(QString::fromStdString(Location.root_), Location.kind_ == LocatorKind::Local
                        && !TargetRoots.isEmpty() && !TargetRoots.back()->IsRemote());
                return;
            }
            const auto& Columns = Result.Value().columns_;
            const auto& Sorts = Result.Value().sorts_;
            const bool Fallback = Result.Value().fallback_;
            const auto* AppliedColumns = Columns && Columns->begin_() ? &*Columns : nullptr;
            auto& Prepared = Result.Value().prepared_;
            if (TextOptions != sortTextOptions() || !hasPlainNameColumn(AppliedColumns ? *AppliedColumns->view_ : columnView_)) Prepared.nameRanks_.clear();
            const bool Delta = Prepared.delta_ && DeltaBase == pageView_ && !AppliedColumns && canApplyListingDelta()
                && rowCount() == Prepared.delta_->previousCount_ + 1 && !Prepared.nameRanks_.isEmpty()
                && Result.Value().source_->Count() > IndexedOrderThreshold && Query == pageQuery_ && Match == pageMatch_
                && ShowHidden == pageShowHidden_ && Sorts == columnSorts_ && Display == displaySettings_;
            recoveryLocation_.reset();
            vecFs_ = TargetRoots;
            path_ = TargetPath;
            acceptedRoots_ = TargetRoots;
            acceptedPath_ = TargetPath;
            acceptedProvider_ = Provider;
            // A tab retains its approved subtree session across refreshes and child
            // navigation. Publishing a location outside it releases the helper.
            if (!InBin || !recycleOthers_) elevatedDirectorySession_ = Result.Value().session_;
            pageSource_ = Result.Value().source_; pageView_ = Result.Value().view_;
            pageSorts_ = Sorts; completedSorts_ = Sorts;
            appendOrder_ = Append;
            const bool RejectedBinding = Columns && Columns->view_ && !AppliedColumns;
            const bool CancelSort = UsesIndexedOrder() && Fallback && !RejectedBinding;
            if (CancelSort) { setSortDefinitions({}); completedSorts_.clear(); pageSorts_.clear(); }
            if (Delta) applyListingDelta(std::move(Result.Value().page_.entries_), std::move(Prepared));
            else publishProvider(std::move(Result.Value().page_.entries_), fileRuleSeedsUsable(RuleGeneration, Dark) ? std::move(Result.Value().styles_) : std::vector<hc::settings::FileRuleResult>{}, std::move(Prepared), AppliedColumns, CancelSort);
            if (CancelSort && !AppliedColumns) emit ColumnSortCancelled();
            setProperty("hc.snapshotLocation", hc::workspace::LocationKey(Location));
            SetWatchEnabled(watchEnabled_, watchRetained_);
            tracker_->CompleteListing();
            watchRecycleFolders(Location);
            emit PageChanged();
            emit sigRefreshCompleted();
            const auto Notify = IsRoot() && (GetRoot()->GetFeatures() & nsHC::FS_FEA_PACK)
                ? GetRoot()->GetRoot() : GetCurrentPathWithRoot();
            const auto At = WorkspaceLocation();
            emit sigChangedDirectory(At.root_.starts_with("git://") ? QString::fromStdString(At.root_) : hc::remote::panel::IsRemote(At) ? hc::remote::panel::Path(At)
                : QDir::toNativeSeparators(QDir::cleanPath(Notify)));
            if (UsesIndexedOrder() && (Query != pageQuery_ || Match != pageMatch_ || ShowHidden != pageShowHidden_
                || (!CancelSort && (Sorts != columnSorts_ || RejectedBinding)) || Display != displaySettings_)) requestPage(0, true);
        };
        if (Defer) applyListingWhenIdle(std::move(Apply), Generation);
        else Apply();
    });
    FirstBatch Preview;
    // 받아 둔 목록을 새로 읽을 때는 전체를 받은 뒤 한 번에 바꾼다. 먼저 온 묶음만 보이면 선택과 스크롤을 잃는다.
    if (hc::remote::panel::IsRemote(Location) && !automaticRefresh_
        && property("hc.snapshotLocation").toString() != hc::workspace::LocationKey(Location)) {
        Preview = [Started = Response, Guard = QPointer<CFSModel>(this), TargetRoots, TargetPath, Provider, Generation, Context, TextOptions, ShowHidden, Query, Match](auto Entries) {
            std::erase_if(Entries, [&](const EntrySnapshot& Item) {
                return (!ShowHidden && (Item.attributes_ & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                    || !hc::workspace::DirectoryIndex{}.Matches(Item, Query, Match);
            });
            auto Prepared = prepareListing(Entries, false, TextOptions, Context.stopToken_);
            if (Context.stopToken_.stop_requested()) return;
            QMetaObject::invokeMethod(qApp, [Started, Guard, Generation, TargetRoots, TargetPath, Provider, Entries = std::move(Entries), Prepared = std::move(Prepared)]() mutable {
                if (!Guard || Guard->generation_ != Generation || !Guard->loading_) return;
                Guard->setProperty("hc.responseMs", Started.elapsed());
                Guard->vecFs_ = Guard->acceptedRoots_ = TargetRoots;
                Guard->path_ = Guard->acceptedPath_ = TargetPath;
                Guard->acceptedProvider_ = Provider;
                Guard->pageSource_.reset();
                Guard->pageView_.reset();
                Guard->publishProvider(std::move(Entries), {}, std::move(Prepared));
                emit Guard->PageChanged();
            }, Qt::QueuedConnection);
        };
    }
    Watcher->setFuture(QtConcurrent::run([Preview = std::move(Preview), Provider, Location, Context, Compare, Query, Match, ShowHidden, Elevated, Session, Append, Previous, SortPrevious, Rules, Dark, DeltaBase, TextOptions, PrepareNameRanks, Select = std::move(Select), TargetFullPath, Sorts, Fallback, SharedRead, CachedSource, CachedIdentity, WatchedFolder, RemoteCoverage, PreviousRows = std::move(PreviousRows)]() mutable -> ReadResult {
        // Only provider ownership and immutable values enter this worker.
        try
        {
            if (!Provider) return Error{ErrorCategory::Unsupported, "provider-not-available"};
            auto ActiveSession = Session;
            if (Elevated && Location.kind_ == LocatorKind::Local && !ActiveSession) {
                auto Open = hc::permissions::OpenElevatedDirectorySession(QString::fromStdString(Location.root_), Context);
                if (!Open.HasValue()) return Open.Failure();
                ActiveSession = std::move(Open.Value());
            }
            if (RemoteCoverage) RemoteCoverage->WaitForWatch(Context.stopToken_);
            if (CachedSource) {
                if (const auto Failure = Context.Check(Provider->Id())) return *Failure;
                if (!QtDirectoryTracker::HasDirectoryIdentity(WatchedFolder, CachedIdentity))
                    return Error{ErrorCategory::StaleRevision, "history-directory-identity"};
            }
            auto Source = CachedSource ? RawListing(CachedSource)
                : SharedRead ? SharedRead->future_.result() : enumerateFolder(Provider, Location, Context, ActiveSession, std::move(Preview));
            if (!Source.HasValue()) return Source.Failure();
            auto Columns = Select ? Select(Source.Value(), Context) : std::optional<DirectoryColumns>{};
            if (Columns && Columns->view_) {
                const auto& Binding = *Columns->view_;
                Sorts = Binding.profile_.sorts_;
                Compare = listingComparison(TargetFullPath, Binding, Sorts, TextOptions, false);
                Fallback = !Compare.HasValue();
                if (Fallback) Compare = listingComparison(TargetFullPath, Binding, Sorts, TextOptions, true);
                PrepareNameRanks = hasPlainNameColumn(Binding);
            }
            if (Append) {
                if (SortPrevious) {
                    if (!Compare.HasValue()) return Compare.Failure();
                    auto Sorted = Previous->Project(Compare.Value(), [](const EntrySnapshot&) { return true; }, Context, {});
                    if (!Sorted.HasValue()) return Sorted.Failure();
                    Previous = Sorted.Value();
                }
                Source = hc::refresh::AppendNewEntries(Source.Value(), Previous, std::move(PreviousRows), Context);
                if (!Source.HasValue()) return Source.Failure();
            }
            auto View = Source;
            if (Source.Value()->Count() > IndexedOrderThreshold) {
                if (!Compare.HasValue()) return Compare.Failure();
                View = Source.Value()->Project(Append ? hc::refresh::ArrivalOrder() : Compare.Value(), [Query, Match, ShowHidden](const EntrySnapshot& Entry) {
                    return (ShowHidden || !(Entry.attributes_ & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) &&
                        hc::workspace::DirectoryIndex{}.Matches(Entry, Query, Match);
                }, Context, {});
                if (!View.HasValue()) return View.Failure();
            }
            auto Page = View.Value()->Read(0, (std::numeric_limits<std::size_t>::max)(), Context); if (!Page.HasValue()) return Page.Failure();
            if (const auto Failure = Context.Check(Provider->Id())) return *Failure;
            hc::startup::Span Trace("listing.prepare");
            auto Styles = seedFileRuleStyles(Rules, Page.Value().entries_, Dark, Context.stopToken_);
            auto Prepared = prepareListing(Page.Value().entries_, PrepareNameRanks, TextOptions, Context.stopToken_);
            if (DeltaBase && !Context.stopToken_.stop_requested()) {
                auto Before = DeltaBase->Read(0, (std::numeric_limits<std::size_t>::max)(), Context);
                if (Before.HasValue()) Prepared.delta_ = prepareListingDelta(Before.Value().entries_, Page.Value().entries_);
            }
            return Listing{Source.Value(), View.Value(), std::move(Page.Value()), std::move(ActiveSession), std::move(Styles), std::move(Prepared), std::move(Columns), std::move(Sorts), Fallback};
        }
        catch (const std::exception&) { return Error{ErrorCategory::Internal, "provider-exception"}; }
    }));
}

namespace {
QStringView StaticSortField(const Column& Binding)
{
    const auto& Definition = Binding.definition_;
    if (!Definition.sortField_.isEmpty()) return Definition.sortField_;
    return Definition.template_.isEmpty() ? QStringView(Definition.fieldId_) : QStringView{};
}

bool IsNameOrModifiedSort(const Column& Binding)
{
    const auto Field = StaticSortField(Binding);
    return Field == u"file.name" || Field == u"file.modified";
}
}

hc::storage::Result<hc::storage::PagedEntryIndex::Less> CFSModel::pageComparison(const QString& ParentPath, bool NameOnly, const ColumnView* Columns) const
{
    if (appendOrder_ && ParentPath.isEmpty() && !NameOnly) return hc::refresh::ArrivalOrder();
    const auto& View = Columns ? *Columns : columnView_;
    const auto Path = ParentPath.isEmpty() ? GetCurrentPathWithRoot() : ParentPath;
    auto Compare = listingComparison(Path, View,
        Columns ? View.profile_.sorts_ : columnSorts_, sortTextOptions(), NameOnly);
    if (!Compare.HasValue() || Columns || !columnSorts_.isEmpty() || inlineRenameOrder_.isEmpty() || Path != inlineRenamePath_) return Compare;
    // Without a grid sort column, display order comes directly from the listing.
    return hc::storage::PagedEntryIndex::Less([Order = inlineRenameOrder_, Less = std::move(Compare.Value())](const auto& A, const auto& B) {
        const auto Left = Order.constFind(inlineRenameKey(A.locator_));
        const auto Right = Order.constFind(inlineRenameKey(B.locator_));
        if (Left == Order.cend()) return Right == Order.cend() && Less(A, B);
        return Right == Order.cend() || Left->rank_ < Right->rank_;
    });
}

hc::storage::Result<hc::storage::PagedEntryIndex::Less> CFSModel::listingComparison(const QString& Parent, const ColumnView& View,
    const QVector<hc::columns::SortDefinition>& Sorts, hc::columns::SortTextOptions Options, bool NameOnly)
{
    using namespace hc::columns;
    QVector<Column> Bindings; QVector<Qt::SortOrder> Orders;
    for (const auto& Sort : Sorts) {
        if (NameOnly) break;
        for (const auto& Binding : View.VecColumns) if (Binding.definition_.id_ == Sort.columnId_) {
            auto Fields = Binding.compiled_.dependencies_;
            if (Binding.definition_.template_.isEmpty()) Fields = {Binding.definition_.fieldId_};
            if (!Binding.definition_.sortField_.isEmpty()) Fields = {Binding.definition_.sortField_};
            if (std::any_of(Fields.cbegin(), Fields.cend(), [](const auto& Field) { return !QueryFamily(Field).isEmpty() || IsVfsColumn(Field); })) {
                NameOnly = true;
                break;
            }
            Bindings.push_back(Binding); Orders.push_back(Sort.order_);
        }
    }
    if (Bindings.isEmpty()) { Column Name; Name.definition_.fieldId_ = "file.name"; Bindings.push_back(Name); Orders.push_back(Qt::AscendingOrder); }
    // 폴더를 가리키는 원격 링크는 directory_ 가 아니지만 목록에서는 폴더와 함께 놓는다.
    static constexpr auto Folder = [](const hc::storage::EntrySnapshot& Entry) { return Entry.directory_ || (Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY); };
    if (std::all_of(Bindings.begin(), Bindings.end(), IsNameOrModifiedSort)) {
        const auto TextOrder = TextCompare(Options.locale_, Options.numeric_, Options.case_);
        QVector<bool> Modified;
        for (const auto& Binding : Bindings) Modified.append(StaticSortField(Binding) == u"file.modified");
        // Downloads uses modified time then name. Both values are in the native
        // snapshot; compare them without constructing display and sort rows.
        return hc::storage::PagedEntryIndex::Less([TextOrder, Modified, Orders](const auto& A, const auto& B) {
            if (A.hints_.contains("virtualArchiveRoot") != B.hints_.contains("virtualArchiveRoot")) return A.hints_.contains("virtualArchiveRoot");
            if (const bool First = Folder(A), Second = Folder(B); First != Second) return First;
            for (int At = 0; At < Orders.size(); ++At) {
                int Order = 0;
                if (Modified[At]) {
                    const bool KnownA = A.modifiedUtcMs_ != 0, KnownB = B.modifiedUtcMs_ != 0;
                    if (KnownA != KnownB) return KnownA;
                    Order = (A.modifiedUtcMs_ > B.modifiedUtcMs_) - (A.modifiedUtcMs_ < B.modifiedUtcMs_);
                } else Order = TextOrder(QString::fromStdString(A.name_), QString::fromStdString(B.name_));
                if (Order) return Orders[At] == Qt::AscendingOrder ? Order < 0 : Order > 0;
            }
            return QString::compare(hc::workspace::SelectionKey(A), hc::workspace::SelectionKey(B), Qt::CaseSensitive) < 0;
        });
    }
    const auto Compare = SortLess(Orders, Options.locale_, Options.numeric_, Options.case_);
    // 형식 설명은 확장자별 캐시에서 읽는다. 형식으로 정렬할 때만 찾는다.
    const bool Types = std::any_of(Bindings.begin(), Bindings.end(), [](const auto& Binding) {
        const auto& Def = Binding.definition_;
        return Def.fieldId_ == u"file.type" || Def.sortField_ == u"file.type" || Def.template_.contains(u"file.type");
    });
    // 폴더 크기도 휴지통의 기록에서 온다. 일반 폴더를 정렬하면서 힌트를 찾지 않게 필요할 때만 읽는다.
    const bool Recycled = std::any_of(Bindings.begin(), Bindings.end(), [](const auto& Binding) {
        const auto& Def = Binding.definition_;
        return Def.fieldId_.startsWith(u"file.recycle.") || Def.sortField_.startsWith(u"file.recycle.") || Def.template_.contains(u"file.recycle.");
    }) || Parent.contains(QLatin1String(hc::recycle::ShellLocation), Qt::CaseInsensitive) || hc::recycle::Locate(Parent).IsView();
    const auto MakeRow = [Bindings, Parent, Types, Recycled](const hc::storage::EntrySnapshot& Entry) {
        FileSnapshot Item; Item.name_ = QString::fromStdString(Entry.name_); Item.attributes_ = Entry.attributes_;
        Item.directory_ = Folder(Entry); Item.parentPath_ = Parent;
        if (!Item.directory_) Item.size_ = Entry.size_;
        if (Entry.createdUtcMs_) Item.created_ = QDateTime::fromMSecsSinceEpoch(Entry.createdUtcMs_);
        if (Entry.modifiedUtcMs_) Item.modified_ = QDateTime::fromMSecsSinceEpoch(Entry.modifiedUtcMs_);
        if (const auto It = Entry.hints_.find("accessedUtcMs"); It != Entry.hints_.end()) {
            bool Ok = false; const auto Time = QString::fromStdString(It->second).toLongLong(&Ok);
            if (Ok) Item.accessed_ = QDateTime::fromMSecsSinceEpoch(Time);
        }
        if (Types) Item.typeDescription_ = hc::storage::NativeTypeDescription(Entry);
        if (Recycled) hc::recycle::FillColumns(Item, Entry);
        SortRow Row; Row.directory_ = Item.directory_; Row.id_ = hc::workspace::SelectionKey(Entry);
        for (const auto& Binding : Bindings) {
            const auto Resolve = [&](const QString& Field) { return hc::columns::Resolve(Field, Item); };
            const auto& Def = Binding.definition_;
            Row.values_.push_back(!Def.sortField_.isEmpty() ? Resolve(Def.sortField_) : Def.template_.isEmpty() ? Resolve(Def.fieldId_) : RenderTemplate(Binding.compiled_, Def.format_, Resolve));
        }
        return Row;
    };
    return hc::storage::PagedEntryIndex::Less([Compare, MakeRow](const auto& A, const auto& B) {
        if (A.hints_.contains("virtualArchiveRoot") != B.hints_.contains("virtualArchiveRoot")) return A.hints_.contains("virtualArchiveRoot");
        return Compare(MakeRow(A), MakeRow(B)); });
}

void CFSModel::SetPageFilter(const QString& Query, bool ShowHidden, const QString& Match)
{
    if (pageQuery_ == Query && pageShowHidden_ == ShowHidden && pageMatch_ == Match) return;
    pageQuery_ = Query; pageShowHidden_ = ShowHidden; pageMatch_ = Match;
    if (UsesIndexedOrder() && !loading_) requestPage(0, true);
}

hc::storage::Result<std::shared_ptr<hc::storage::ISelectionManifest>> CFSModel::SelectAllEntries() const
{
    if (!pageView_) return hc::storage::Error{hc::storage::ErrorCategory::Unavailable, "no-directory-snapshot"};
    auto Selected = pageView_->SelectAll(); if (!Selected.HasValue()) return Selected.Failure();
    class BoundSelection final : public hc::storage::ISelectionManifest
    {
        std::shared_ptr<hc::storage::ISelectionManifest> selection_;
        std::shared_ptr<hc::storage::IStorageProvider> provider_;
    public:
        BoundSelection(std::shared_ptr<hc::storage::ISelectionManifest> Selection, std::shared_ptr<hc::storage::IStorageProvider> Provider)
            : selection_(std::move(Selection)), provider_(std::move(Provider)) {}
        std::uint64_t Count() const override { return selection_->Count(); }
        std::shared_ptr<hc::storage::IStorageProvider> Provider() const override { return provider_; }
        hc::storage::Result<hc::storage::EntryPage> Read(std::uint64_t Offset, std::size_t MaxItems, const hc::storage::OperationContext& Context) const override
        { return selection_->Read(Offset, MaxItems, Context); }
    };
    return std::shared_ptr<hc::storage::ISelectionManifest>(new BoundSelection(Selected.Value(), acceptedProvider_));
}

void CFSModel::requestPage(std::uint64_t Offset, bool Rebuild)
{
    using namespace hc::storage;
    auto Compare = pageComparison();
    if (Rebuild && !Compare.HasValue()) return;
    pageStop_.request_stop(); pageStop_ = std::stop_source{};
    pageBusy_ = true;
    updateDirectoryWatchBusy();
    const auto Generation = ++pageGeneration_; const auto Navigation = generation_;
    const auto Source = pageSource_; const auto Current = pageView_;
    const auto Query = pageQuery_; const auto Match = pageMatch_; const auto ShowHidden = pageShowHidden_; const auto Metadata = index_;
    const auto Sorts = Rebuild ? columnSorts_ : pageSorts_;
    OperationContext Context; Context.stopToken_ = pageStop_.get_token();
    struct Listing { std::shared_ptr<PagedEntryIndex> view_; EntryPage page_; std::vector<hc::settings::FileRuleResult> styles_; PreparedListing prepared_; };
    using PageResult = Result<Listing>;
    const auto Rules = fileColorRules_; const auto RuleGeneration = fileRuleLoadGeneration_; const bool Dark = colorScheme_.IsDarkMode;
    const auto Kind = WorkspaceLocation().kind_;
    const bool PrepareNameRanks = (Kind == LocatorKind::Local || Kind == LocatorKind::Smb) && hasPlainNameColumn(columnView_);
    const auto TextOptions = sortTextOptions();
    auto* Watcher = new QFutureWatcher<PageResult>(this);
    emit ColumnQueryStatus(tr("목록을 준비하고 있습니다…"));
    connect(Watcher, &QFutureWatcher<PageResult>::finished, this, [this, Watcher, Generation, Navigation, Sorts, RuleGeneration, Dark, TextOptions] {
        auto Result = Watcher->future().takeResult(); Watcher->deleteLater();
        const bool Defer = Result.HasValue() && Result.Value().page_.entries_.size() > IndexedOrderThreshold;
        auto Apply = [this, Result = std::move(Result), Generation, Navigation, Sorts, RuleGeneration, Dark, TextOptions]() mutable {
            if (Generation != pageGeneration_ || Navigation != generation_) return;
            pageBusy_ = false;
            updateDirectoryWatchBusy();
            if (!Result.HasValue()) {
                setSortDefinitions(pageSorts_); completedSorts_ = pageSorts_; emit ColumnSortCancelled();
                emit ColumnQueryStatus(QString::fromStdString(Result.Failure().code_)); return;
            }
            if (TextOptions != sortTextOptions() || !hasPlainNameColumn(columnView_)) Result.Value().prepared_.nameRanks_.clear();
            pageView_ = Result.Value().view_; pageSorts_ = Sorts; completedSorts_ = Sorts;
            publishProvider(std::move(Result.Value().page_.entries_), fileRuleSeedsUsable(RuleGeneration, Dark) ? std::move(Result.Value().styles_) : std::vector<hc::settings::FileRuleResult>{}, std::move(Result.Value().prepared_));
            emit PageChanged(); emit sigRefreshCompleted(); refreshColumnStatus();
        };
        if (Defer) applyListingWhenIdle(std::move(Apply), Navigation);
        else Apply();
    });
    Watcher->setFuture(QtConcurrent::run([Source, Current, Offset, Rebuild, Compare, Query, Match, ShowHidden, Metadata, Context, Rules, Dark, PrepareNameRanks, TextOptions]() -> PageResult {
        try {
            auto View = Rebuild ? Source->Project(Compare.Value(), [Query, Match, ShowHidden, Metadata](const EntrySnapshot& Entry) {
                return (ShowHidden || !(Entry.attributes_ & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) && Metadata.Matches(Entry, Query, Match);
            }, Context, {}) : Result<std::shared_ptr<PagedEntryIndex>>(Current);
            if (!View.HasValue()) return View.Failure();
            auto Page = View.Value()->Read(0, (std::numeric_limits<std::size_t>::max)(), Context); if (!Page.HasValue()) return Page.Failure();
            hc::startup::Span Trace("listing.prepare");
            auto Styles = seedFileRuleStyles(Rules, Page.Value().entries_, Dark, Context.stopToken_);
            auto Prepared = prepareListing(Page.Value().entries_, PrepareNameRanks, TextOptions, Context.stopToken_);
            return Listing{View.Value(), std::move(Page.Value()), std::move(Styles), std::move(Prepared)};
        } catch (const std::exception&) { return Error{ErrorCategory::Internal, "page-worker-exception"}; }
    }));
}

std::vector<hc::settings::FileRuleResult> CFSModel::seedFileRuleStyles(const hc::settings::FileColorRules& Rules, const std::vector<hc::storage::EntrySnapshot>& Entries, bool Dark, std::stop_token Token)
{
    // Runs inside the listing worker while the rows are still private to it, so
    // the first paint already carries group colors. Pages above the threshold
    // are sorted, so the leading entries are the top of the view; rows past the
    // budget fall back to the pump.
    std::vector<hc::settings::FileRuleResult> Styles;
    if (!Rules.HasRules()) return Styles;
    // A seed reads no field values. Queried fields are still pending when the rows are published, so
    // such a seed matches the finished row's key; a list field would be read there, so no seeds.
    // Slow fields (zone and other queried families) stay asynchronous for every listing size: the
    // listing never waits for their I/O. Fields the attributes already decide (a folder's zone, a
    // link field without reparse data) are Empty here exactly as the finished row reads them; a
    // pending seed for them would never be re-evaluated, since no value ever arrives.
    for (const auto& Field : Rules.RequiredFields()) if (hc::columns::QueryFamily(Field).isEmpty()) return Styles;
    hc::settings::FileColorRules::EvaluationContext Context;
    QElapsedTimer Clock; Clock.start();
    const auto Limit = std::min<std::size_t>(Entries.size(), FileRuleSeedRows);
    Styles.reserve(Limit);
    const auto Reference = QDateTime::currentMSecsSinceEpoch();
    for (std::size_t At = 0; At < Limit; ++At) {
        if (Token.stop_requested() || Clock.elapsed() > FileRuleSeedBudgetMs) break;
        const auto& Entry = Entries[At];
        const bool Folder = (Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY) != 0;
        hc::settings::FileRuleInput Input{QString::fromStdString(Entry.name_), Entry.attributes_, Folder ? 0 : Entry.size_, Dark};
        if (Entry.modifiedUtcMs_) Input.modifiedUtcMs_ = hc::settings::FileColorRules::MetadataTime(Entry.modifiedUtcMs_);
        if (const auto Tag = Entry.hints_.find("reparseTag"); Tag != Entry.hints_.end()) {
            if (const auto Value = QString::fromStdString(Tag->second).toUInt()) Input.reparseTag_ = Value;
        }
        Input.fields_.reserve(Rules.RequiredFields().size());
        for (const auto& Field : Rules.RequiredFields()) Input.fields_.append(hc::columns::CellValue::Missing(seedFieldState(Entry, Field)));
        Input.referenceUtcMs_ = Reference;
        Styles.push_back(Rules.EvaluateStyle(Input, &Context));
    }
    return Styles;
}

hc::columns::ValueState CFSModel::seedFieldState(const hc::storage::EntrySnapshot& Entry, const QString& Field)
{
    using hc::columns::ValueState;
    // Match ruleFieldValue/queryPath: archive and other virtual entries cannot issue native
    // field queries. A Pending seed cached under their final Unsupported key would never
    // receive a completion and would keep the row's pending marker indefinitely.
    const bool NativeFields = !Entry.locator_.root_.empty()
        && (Entry.locator_.kind_ == hc::storage::LocatorKind::Local || Entry.locator_.kind_ == hc::storage::LocatorKind::Smb);
    if (!NativeFields) return ValueState::Unsupported;
    return KnownEmptyField(Entry.attributes_, Field, false) ? ValueState::Empty : ValueState::Pending;
}

bool CFSModel::seedMatchesFields(const hc::storage::EntrySnapshot& Entry, const hc::settings::FileRuleInput& Input) const
{
    // The finished row also reads what the worker cannot see: values the shared value cache kept from an
    // earlier listing (a refresh or a revisited folder reads them at once) and the network field setting.
    // Keyed by those, a pending seed would sit under the decided key; no value would arrive to re-key the
    // row, so its pending marker would never clear.
    const auto& Fields = fileColorRules_.RequiredFields();
    if (Input.fields_.size() != Fields.size()) return false;
    for (qsizetype Slot = 0; Slot < Fields.size(); ++Slot)
        if (Input.fields_[Slot].State() != seedFieldState(Entry, Fields[Slot])) return false;
    return true;
}

bool CFSModel::fileRuleSeedsUsable(quint64 RuleGeneration, bool Dark) const
{
    return RuleGeneration == fileRuleLoadGeneration_ && Dark == colorScheme_.IsDarkMode && fileColorRules_.HasRules();
}

namespace {
QThreadPool* DirectorySizePool()
{
    // Slow traversal/index I/O must not occupy the workers that read a new folder.
    static QPointer<QThreadPool> Pool;
    if (!Pool) { Pool = new QThreadPool(qApp); Pool->setMaxThreadCount(2); Pool->setObjectName("hc.directorySizePool"); }
    return Pool;
}

QThreadPool* FileRulePool()
{
    // Color batches are short; a lane of their own keeps the first batch from
    // queueing behind listing, column and search workers in the global pool.
    static QPointer<QThreadPool> Pool;
    if (!Pool) { Pool = new QThreadPool(qApp); Pool->setMaxThreadCount(1); Pool->setObjectName("hc.fileRulePool"); }
    return Pool;
}

QPixmap GenericIcon(bool Directory, int Pixels, bool Explorer = true)
{
    return hc::icons::FileIconService::Instance().DefaultIcon(Directory, Pixels, Explorer);
}
struct DisplayIconQueries {
    hc::icons::Request base_, overlay_;
    bool overlayEnabled_ = false;
};
DisplayIconQueries IconQueries(const nsHC::TySpFileSource& Item, const QJsonObject& Settings, int Pixels, const QString& LegacyBase = {})
{
    using namespace hc::icons;
    const bool Directory = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY;
    const auto Mode = Settings["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString());
    Request Base; Base.pixels_ = Pixels; Base.directory_ = Directory;
    Base.kind_ = Directory ? Kind::Folder : Mode == "standard" ? Kind::File : Kind::Associated;
    Base.extension_ = Base.kind_ == Kind::Associated ? QFileInfo(Item->Name_).suffix().toLower() : QString{};
    Request Specific; Specific.kind_ = Kind::Item; Specific.pixels_ = Pixels; Specific.directory_ = Directory;
    if (Item->storageEntry_ && Item->storageEntry_->locator_.nesting_.empty() && Item->Name_ != "..") {
        const auto& Entry = *Item->storageEntry_;
        Specific.remote_ = Entry.locator_.kind_ == hc::storage::LocatorKind::Smb;
        if (Entry.locator_.kind_ == hc::storage::LocatorKind::Local || Entry.locator_.kind_ == hc::storage::LocatorKind::Smb)
            Specific.path_ = QDir::toNativeSeparators(QString::fromStdString(Entry.locator_.root_));
        else if (Entry.locator_.kind_ == hc::storage::LocatorKind::Shell) {
            const auto* File = hc::storage::FilesystemPath(Entry); Specific.virtual_ = !File;
            Specific.path_ = QString::fromStdString(Specific.virtual_ ? Entry.locator_.root_ : *File);
        }
        Specific.revision_ = QString::number(Entry.modifiedUtcMs_) + ':' + QString::number(Entry.size_) + ':' + QString::number(Entry.attributes_);
    }
    if (!Item->storageEntry_ && !LegacyBase.isEmpty() && Item->Name_ != "..") {
        Specific.path_ = QDir::toNativeSeparators(QDir(LegacyBase).filePath(Item->Name_));
        Specific.revision_ = QString::number(Item->Modified_.toMSecsSinceEpoch()) + ':' + QString::number(Item->Size_) + ':' + QString::number(Item->Attributes_);
    }
    const auto Extension = QFileInfo(Item->Name_).suffix().toLower();
    const bool Individual = !Specific.path_.isEmpty() && (Specific.virtual_ ? Settings["virtualFolderIcons"].toBool(hc::defaults::DefaultValue("general/virtualFolderIcons").toBool())
        : Directory ? Settings["specialFolderIcons"].toBool(hc::defaults::DefaultValue("general/specialFolderIcons").toBool())
        : Mode == "all" && (Extension == "exe" || Extension == "lnk" || Extension == "ico"));
    DisplayIconQueries Queries{Individual ? Specific : Base, Specific, Settings["iconOverlays"].toBool(hc::defaults::DefaultValue("general/iconOverlays").toBool()) && !Specific.path_.isEmpty()};
    Queries.overlay_.kind_ = Kind::Overlay;
    return Queries;
}
QString LegacyIconBase(const CFSModel* Model)
{
    if (Model->ProviderEnabled() || !Model->GetRoot()) return {};
    const auto Location = Model->GetRoot()->ReadLocation(Model->GetCurrentPathWithRoot());
    return Location.nesting_.empty() && (Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb)
        ? QString::fromStdString(Location.root_) : QString{};
}
}

void CFSModel::StartEverythingSearch(const QString& Query, const QString& Match, int Interval)
{
    StopEverythingSearch(); StopFlatListing(true); CancelNavigation(); recoveryLocation_.reset(); navigationError_.reset();
    searchResults_ = true; resultSource_ = ResultSource::Everything; everythingQuery_ = Query;
    pageSource_.reset(); pageView_.reset(); index_.Publish({});
    columnQueries_->Reset(); clearRuleFields(); iconStop_.request_stop(); ++iconGeneration_;
    SetWatchEnabled(watchEnabled_, watchRetained_);
    if (!searchLocal_) searchLocal_ = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local);
    if (!searchSmb_) searchSmb_ = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Smb);
    resetSortWorker();
    beginResetModel(); vecNode_.clear(); nameSortRanks_.clear(); columnSortRanks_.clear();
    fileCount_ = directoryCount_ = 0; totalSize_ = 0; endResetModel();
    everythingSession_ = std::make_unique<hc::search::EverythingSession>(this, searchLocal_, searchSmb_);
    everythingSession_->tags_ = hc::search::TagReader(
        std::dynamic_pointer_cast<hc::meta::Service>(hc::columns::PluginFields::Instance().SnapshotSource()));
    everythingSession_->append_ = [this](auto Entries) { appendSearchResults(std::move(Entries)); };
    everythingSession_->status_ = [this](const QString& Text) { everythingStatus_ = Text; emit SearchResultsChanged(); };
    const auto Engine = hc::index::SearchEngine();
    everythingSession_->Start(Query, Match, Interval, property("hc.search.helper").toString(), Engine);
}

void CFSModel::StopEverythingSearch(bool Leave)
{
    if (everythingSession_) { everythingSession_->Cancel(); everythingSession_.reset(); }
    if (resultSource_ != ResultSource::Everything) return;
    if (Leave) { searchResults_ = false; resultSource_ = ResultSource::None; everythingQuery_.clear(); everythingStatus_.clear(); resetSortWorker(); }
    else if (searchResults_) { everythingStatus_ = tr("색인 검색 중단 · %1개 표시").arg(vecNode_.size()); emit SearchResultsChanged(); }
}

void CFSModel::StartFlatListing(hc::flat::ListingOptions Options)
{
    StopEverythingSearch(true); StopFlatListing(true); CancelNavigation(); recoveryLocation_.reset(); navigationError_.reset();
    Options.base_ = hc::flat::NormalizedBase(Options.base_);
    searchResults_ = true; resultSource_ = ResultSource::Flat;
    flatBase_ = Options.base_; flatBaseUtf8_ = flatBase_.toStdString(); flatOptions_ = Options; flatStatus_ = {};
    flatFolderLatest_.clear();
    flatKind_ = Options.roots_.empty() ? hc::storage::LocatorKind::Local : Options.roots_.front().kind_;
    pageSource_.reset(); pageView_.reset(); index_.Publish({});
    columnQueries_->Reset(); clearRuleFields(); iconStop_.request_stop(); ++iconGeneration_;
    SetWatchEnabled(watchEnabled_, watchRetained_);
    if (!searchLocal_) searchLocal_ = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local);
    if (!searchSmb_) searchSmb_ = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Smb);
    resetSortWorker();
    beginResetModel(); vecNode_.clear(); nameSortRanks_.clear(); columnSortRanks_.clear();
    fileCount_ = directoryCount_ = 0; totalSize_ = 0; endResetModel();
    flatSession_ = std::make_unique<hc::flat::ListingSession>(this, flatKind_ == hc::storage::LocatorKind::Smb ? searchSmb_ : searchLocal_, std::move(Options));
    flatSession_->append_ = [this](auto Entries) { appendSearchResults(std::move(Entries)); };
    flatSession_->status_ = [this](const hc::flat::Status& Status) { flatStatus_ = Status; emit SearchResultsChanged(); };
    flatSession_->Start(property("hc.flat.interval").isValid() ? property("hc.flat.interval").toInt() : hc::product::flatViewDisplayIntervalMs);
    flatStatus_ = flatSession_->CurrentStatus();
    flatChanged_ = false; startFlatWatch();
    emit SearchResultsChanged();
}

void CFSModel::StopFlatListing(bool Leave)
{
    if (flatSession_) {
        // 중지는 열거만 멈춘다. 세션은 이미 찾은 결과를 나눠 넘기는 동안 남는다(다음 시작 · 떠나기에서 정리).
        if (Leave) { flatSession_->Cancel(); flatStatus_ = flatSession_->CurrentStatus(); flatSession_.reset(); }
        else { flatSession_->Stop(); flatStatus_ = flatSession_->CurrentStatus(); }
    }
    if (Leave && flatRescan_) { flatRescan_->Cancel(); flatRescan_.reset(); }
    if (Leave) { stopFlatWatch(); flatChanged_ = false; }
    if (resultSource_ != ResultSource::Flat) return;
    if (Leave) {
        searchResults_ = false; resultSource_ = ResultSource::None;
        flatBase_.clear(); flatBaseUtf8_.clear(); flatOptions_ = {}; flatStatus_ = {}; flatFolderLatest_.clear();
        resetSortWorker();
    }
    emit SearchResultsChanged();
}

void CFSModel::DiscardResultRows()
{
    // 그대로 두면 열 세트 · 정렬 복원이 원래 위치의 목록이 오기 전에 남은 평면 결과(수백만 행일 수 있다)를
    // 일반 폴더 기준으로 UI 스레드에서 다시 정렬한다. 300만 행에서 수십 초 이상 걸렸다.
    if (searchResults_ || vecNode_.isEmpty()) return;
    // 스냅숏 위치가 기준 폴더로 남아 있으면 보기가 이 초기화를 같은 위치의 새로 고침으로 보고, 커서 대신 둘 행을 찾으려
    // 모든 행의 선택 키를 앞뒤로 훑는다(300만 행에서 약 30초). 원래 위치의 목록이 다시 정한다.
    setProperty("hc.snapshotLocation", QString{});
    columnQueries_->Reset(); clearRuleFields(); iconStop_.request_stop(); ++iconGeneration_;
    // 행 · 색인의 해제는 수백만 번의 free다(180만 행에서 약 14초). 그림(QPixmap)만 여기서 놓고 나머지는 작업 스레드가 해제한다.
    auto Garbage = std::make_shared<std::pair<QVector<nsHC::TySpFileSource>, hc::workspace::DirectoryIndex::Prepared>>();
    Garbage->second = index_.Take();
    beginResetModel(); Garbage->first.swap(vecNode_); nameSortRanks_.clear(); columnSortRanks_.clear();
    fileCount_ = directoryCount_ = 0; totalSize_ = 0; endResetModel();
    for (const auto& Item : std::as_const(Garbage->first)) if (Item) Item->Icon = QPixmap();
    QThreadPool::globalInstance()->start([Garbage]() mutable { Garbage.reset(); });
}

void CFSModel::SetFlatPresentation(bool PathSort, bool GroupLeaf, bool GroupRecent)
{
    const bool SortChanged = flatPathSort_ != PathSort;
    const bool GroupChanged = flatGroupLeaf_ != GroupLeaf || flatGroupRecent_ != GroupRecent;
    const bool Recount = GroupRecent && !flatGroupRecent_;
    flatPathSort_ = PathSort; flatGroupLeaf_ = GroupLeaf; flatGroupRecent_ = GroupRecent;
    if (!IsFlatListing()) return;
    if (Recount) { flatFolderLatest_.clear(); for (const auto& Item : vecNode_) noteFlatFolder(Item); }
    if (GroupChanged && rowCount() && columnCount()) {
        emit ColumnValuesChanging();
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GroupKeyRole, GroupOrderRole, GroupTextRole});
        emit ColumnValuesChanged();
    }
    if (SortChanged) { sortSubmitted_ = 0; refreshColumnSortRanks(); }
}

void CFSModel::RemoveSearchRows(QVector<int> Rows)
{
    if (!searchResults_ || Rows.isEmpty()) return;
    std::sort(Rows.begin(), Rows.end()); Rows.erase(std::unique(Rows.begin(), Rows.end()), Rows.end());
    Rows.erase(std::remove_if(Rows.begin(), Rows.end(), [this](int Row) { return Row < 0 || Row >= vecNode_.size(); }), Rows.end());
    if (Rows.isEmpty()) return;
    emit ColumnValuesChanging();
    // 남는 행의 기존 순서를 지킨다. 새 순위는 작업 스레드가 계산하기 전까지의 임시 값이다.
    QVector<int> Keep; QVector<int> OldRanks;
    {
        QVector<bool> Drop(vecNode_.size(), false); for (const int Row : Rows) Drop[Row] = true;
        for (int Row = 0; Row < vecNode_.size(); ++Row) if (!Drop[Row]) { Keep.append(Row); OldRanks.append(columnSortRanks_.size() == vecNode_.size() ? columnSortRanks_[Row] : Row); }
    }
    for (int Index = int(Rows.size()) - 1; Index >= 0;) {
        int Last = Rows[Index], First = Last;
        while (Index > 0 && Rows[Index - 1] == First - 1) First = Rows[--Index];
        --Index;
        beginRemoveRows({}, First, Last);
        for (int Row = First; Row <= Last; ++Row) {
            const auto& Item = vecNode_[Row];
            if (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) --directoryCount_;
            else { --fileCount_; totalSize_ -= std::min<quint64>(totalSize_, quint64(Item->Size_)); }
        }
        vecNode_.erase(vecNode_.begin() + First, vecNode_.begin() + Last + 1);
        // 아직 끝나지 않은 삭제 구간 동안 Qtitan이 읽는 정렬 값은 행 번호다(크기 불일치).
        endRemoveRows();
    }
    QVector<int> Order(Keep.size()); std::iota(Order.begin(), Order.end(), 0);
    std::stable_sort(Order.begin(), Order.end(), [&](int A, int B) { return OldRanks[A] < OldRanks[B]; });
    columnSortRanks_.resize(Keep.size()); for (int Rank = 0; Rank < Order.size(); ++Rank) columnSortRanks_[Order[Rank]] = Rank;
    nameSortRanks_.clear(); queryRowsValid_ = false; displayedFileRules_.clear();
    std::vector<hc::storage::EntrySnapshot> Entries; Entries.reserve(vecNode_.size());
    for (const auto& Item : vecNode_) if (Item->storageEntry_) Entries.push_back(*Item->storageEntry_);
    index_.Publish(Entries);
    if (flatGroupRecent_ && IsFlatListing()) { flatFolderLatest_.clear(); for (const auto& Item : vecNode_) noteFlatFolder(Item); }
    sortSubmitted_ = 0; refreshColumnSortRanks();
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GridSortRole});
    emit ColumnValuesChanged(); emit SearchResultsChanged();
}

void CFSModel::RefreshFlatLocations(const QStringList& Folders)
{
    if (!IsFlatListing() || Folders.isEmpty()) return;
    const auto Base = flatBase_;
    flatOwnChange_.start();
    // 작업 중에 온 알림은 이 작업의 변경이다. 영향받은 폴더를 다시 확인하므로 "변경됨"을 지운다.
    flatChanged_ = false;
    const auto Inside = [&](const QString& Path) {
        return Path.compare(Base, Qt::CaseInsensitive) == 0 || Path.startsWith(Base.endsWith('\\') ? Base : Base + '\\', Qt::CaseInsensitive);
    };
    QStringList Targets;
    for (auto Folder : Folders) {
        Folder = hc::flat::NormalizedBase(Folder);
        if (Inside(Folder) && !Targets.contains(Folder, Qt::CaseInsensitive)) Targets.append(Folder);
    }
    if (Targets.isEmpty()) return;
    // 1) 그 폴더 아래에서 더는 없는 행을 뺀다.
    QVector<int> Gone;
    for (int Row = 0; Row < vecNode_.size(); ++Row) {
        const auto& Item = vecNode_[Row]; if (!Item->storageEntry_) continue;
        const auto Path = QString::fromStdString(Item->storageEntry_->locator_.root_);
        const bool Under = std::any_of(Targets.begin(), Targets.end(), [&](const QString& Folder) {
            return Path.startsWith(Folder.endsWith('\\') ? Folder : Folder + '\\', Qt::CaseInsensitive); });
        if (Under && !QFileInfo::exists(Path)) Gone.append(Row);
    }
    RemoveSearchRows(Gone);
    // 2) 그 폴더 아래를 다시 열거해 목록에 없는 항목만 더한다(복사 · 이동 · 이름 바꾸기로 생긴 항목).
    auto Options = flatOptions_; Options.roots_.clear();
    for (const auto& Folder : Targets) Options.roots_.push_back({flatKind_, Folder.toStdString()});
    // 깊이 한도는 기준 폴더에서 센다. 다시 볼 폴더가 이미 내려간 만큼 줄인다.
    if (Options.maxDepth_ != std::numeric_limits<int>::max()) {
        int Shallowest = std::numeric_limits<int>::max();
        for (const auto& Folder : Targets) Shallowest = std::min(Shallowest, Folder.compare(Base, Qt::CaseInsensitive) == 0 ? 0 : hc::flat::RelativeDepth(flatBaseUtf8_.size(), (Folder + "\\x").toStdString()));
        Options.maxDepth_ = std::max(0, Options.maxDepth_ - Shallowest);
    }
    if (flatRescan_) flatRescan_->Cancel();
    flatRescan_ = std::make_unique<hc::flat::ListingSession>(this, flatKind_ == hc::storage::LocatorKind::Smb ? searchSmb_ : searchLocal_, std::move(Options));
    flatRescan_->append_ = [this](auto Entries) {
        // 이미 있는 항목은 결과 색인으로 찾는다. 묶음마다 모든 행의 키를 다시 만들지 않는다.
        std::vector<hc::storage::EntrySnapshot> Fresh;
        for (auto& Entry : Entries) if (index_.Row(hc::workspace::SelectionKey(Entry)) < 0) Fresh.push_back(std::move(Entry));
        if (!Fresh.empty()) appendSearchResults(std::move(Fresh));
    };
    flatRescan_->Start(0);
}

QString CFSModel::flatRelative(const nsHC::TySpFileSource& Item, bool Self) const
{
    // Self: 항목 자신의 상대 경로(폴더 행의 키). 아니면 상대 부모 경로. 비교용으로 소문자로 접는다.
    if (!Item->storageEntry_) return {};
    const auto Path = QString::fromStdString(Item->storageEntry_->locator_.root_);
    const auto Parent = hc::flat::RelativeParent(flatBase_, Path);
    if (!Self) return Parent.toCaseFolded();
    const auto Name = Path.mid(Path.lastIndexOf('\\') + 1);
    return (Parent.isEmpty() ? Name : Parent + '\\' + Name).toCaseFolded();
}

void CFSModel::SetFlatTree(bool Tree, int ExpandLevel, bool FolderTotal)
{
    const bool Changed = flatTree_ != Tree || flatTreeExpand_ != ExpandLevel;
    flatTree_ = Tree; flatTreeExpand_ = ExpandLevel; flatTreeTotal_ = FolderTotal;
    if (!Changed) { if (Tree) refreshFlatTreeTotals(); return; }
    flatCollapsed_.clear();
    if (Tree && ExpandLevel >= 0)
        for (const auto& Item : vecNode_) if (Item->storageEntry_ && Item->storageEntry_->directory_ && flatDepth(Item) >= ExpandLevel) flatCollapsed_.insert(flatRelative(Item, true));
    if (IsFlatListing()) { refreshFlatTreeTotals(); sortSubmitted_ = 0; refreshColumnSortRanks(); }
    emit FlatTreeChanged();
}

int CFSModel::FlatTreeDepth(int Row) const
{
    return FlatTree() && Row >= 0 && Row < vecNode_.size() ? flatDepth(vecNode_[Row]) : 0;
}

bool CFSModel::FlatTreeHidden(int Row) const
{
    if (!FlatTree() || flatCollapsed_.isEmpty() || Row < 0 || Row >= vecNode_.size()) return false;
    // 상대 부모 경로의 각 조상 폴더 중 하나라도 접혀 있으면 숨긴다.
    auto Parent = flatRelative(vecNode_[Row], false);
    while (!Parent.isEmpty()) {
        if (flatCollapsed_.contains(Parent)) return true;
        const auto Slash = Parent.lastIndexOf('\\');
        Parent = Slash < 0 ? QString{} : Parent.left(Slash);
    }
    return false;
}

bool CFSModel::FlatFolderCollapsed(int Row) const
{
    return FlatTree() && Row >= 0 && Row < vecNode_.size() && vecNode_[Row]->storageEntry_ && vecNode_[Row]->storageEntry_->directory_
        && flatCollapsed_.contains(flatRelative(vecNode_[Row], true));
}

void CFSModel::SetFlatFolderExpanded(int Row, bool Expanded)
{
    if (!FlatTree() || Row < 0 || Row >= vecNode_.size() || !vecNode_[Row]->storageEntry_ || !vecNode_[Row]->storageEntry_->directory_) return;
    const auto Key = flatRelative(vecNode_[Row], true);
    const bool Collapsed = flatCollapsed_.contains(Key);
    if (Expanded != Collapsed) return;
    if (Expanded) flatCollapsed_.remove(Key); else flatCollapsed_.insert(Key);
    if (columnCount()) emit dataChanged(index(Row, 0), index(Row, 0), {Qt::DisplayRole});
    emit FlatTreeChanged();
}

int CFSModel::FlatTreeParent(int Row) const
{
    if (!FlatTree() || Row < 0 || Row >= vecNode_.size()) return -1;
    const auto Parent = flatRelative(vecNode_[Row], false);
    if (Parent.isEmpty()) return -1;
    for (int Other = 0; Other < vecNode_.size(); ++Other)
        if (vecNode_[Other]->storageEntry_ && vecNode_[Other]->storageEntry_->directory_ && flatRelative(vecNode_[Other], true) == Parent) return Other;
    return -1;
}

void CFSModel::refreshFlatTreeTotals()
{
    if (!FlatTree() || !flatTreeTotal_) return;
    // 폴더 행의 크기 = 그 아래 모든 파일 크기의 합(열거된 범위). 목록 값으로 바로 계산한다(파일 I/O 없음).
    QHash<QString, quint64> Totals;
    for (const auto& Item : vecNode_) {
        if (!Item->storageEntry_ || Item->storageEntry_->directory_) continue;
        auto Parent = flatRelative(Item, false);
        while (!Parent.isEmpty()) {
            Totals[Parent] += Item->storageEntry_->size_;
            const auto Slash = Parent.lastIndexOf('\\');
            Parent = Slash < 0 ? QString{} : Parent.left(Slash);
        }
    }
    bool Changed = false;
    for (const auto& Item : vecNode_) if (Item->storageEntry_ && Item->storageEntry_->directory_) {
        const auto Total = Totals.value(flatRelative(Item, true));
        if (!Item->directorySize_ || *Item->directorySize_ != Total) { Item->directorySize_ = Total; Changed = true; }
    }
    if (Changed && rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::DisplayRole});
}

void CFSModel::startFlatWatch()
{
    stopFlatWatch();
    // 네트워크 경로의 하위 포함 감시는 서버 부담이 크고 응답이 늦을 수 있어 로컬만 감시한다(SMB는 F5).
    if (flatKind_ != hc::storage::LocatorKind::Local || flatBase_.isEmpty()) return;
    const auto Path = QDir::toNativeSeparators(flatBase_).toStdWString();
    const auto Handle = FindFirstChangeNotificationW(Path.c_str(), TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
    if (Handle == INVALID_HANDLE_VALUE) return;
    flatWatchHandle_ = Handle;
    flatWatch_ = std::make_unique<QWinEventNotifier>(Handle);
    connect(flatWatch_.get(), &QWinEventNotifier::activated, this, [this] {
        if (!flatWatchHandle_) return;
        FindNextChangeNotification(static_cast<HANDLE>(flatWatchHandle_));
        // 이 목록이 방금 한 파일 작업의 알림은 부분 갱신으로 이미 반영했다.
        if (flatOwnChange_.isValid() && flatOwnChange_.elapsed() < 2000) return;
        if (!flatChanged_ && IsFlatListing()) { flatChanged_ = true; emit SearchResultsChanged(); }
    });
}

void CFSModel::stopFlatWatch()
{
    flatWatch_.reset();
    if (flatWatchHandle_) { FindCloseChangeNotification(static_cast<HANDLE>(flatWatchHandle_)); flatWatchHandle_ = nullptr; }
}

void CFSModel::noteFlatFolder(const nsHC::TySpFileSource& Item)
{
    if (!Item->storageEntry_) return;
    const auto Folder = hc::flat::RelativeParent(flatBase_, QString::fromStdString(Item->storageEntry_->locator_.root_)).toCaseFolded();
    auto& Latest = flatFolderLatest_[Folder];
    Latest = std::max(Latest, Item->storageEntry_->modifiedUtcMs_);
}

int CFSModel::flatDepth(const nsHC::TySpFileSource& Item) const
{
    return Item->storageEntry_ ? hc::flat::RelativeDepth(flatBaseUtf8_.size(), Item->storageEntry_->locator_.root_) : 0;
}

hc::columns::SortTextOptions CFSModel::sortTextOptions() const
{
    hc::columns::SortTextOptions Options;
    Options.locale_ = displaySettings_["sortLocaleAware"].toBool(hc::defaults::DefaultValue("general/sortLocaleAware").toBool());
    Options.numeric_ = displaySettings_["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool());
    Options.case_ = displaySettings_["sortCaseSensitive"].toBool(hc::defaults::DefaultValue("general/sortCaseSensitive").toBool()) ? Qt::CaseSensitive : Qt::CaseInsensitive;
    return Options;
}

bool CFSModel::needsRankWorker(const QVector<hc::columns::SortDefinition>& Sorts) const
{
    using namespace hc::columns;
    for (const auto& Sort : Sorts) for (const auto& Binding : columnView_.VecColumns) {
        const auto& Definition = Binding.definition_;
        if (Definition.id_ != Sort.columnId_) continue;
        auto Fields = Binding.compiled_.dependencies_;
        if (Definition.template_.isEmpty()) Fields = {Definition.fieldId_};
        if (!Definition.sortField_.isEmpty()) Fields = {Definition.sortField_};
        for (const auto& Field : Fields) if (!QueryFamily(Field).isEmpty() || IsVfsColumn(Field)) return true;
    }
    return false;
}

hc::columns::SortRow CFSModel::makeSortRow(int Index, bool Request, bool& Pending)
{
    using namespace hc::columns;
    const auto& Item = vecNode_[Index];
    SortRow Row;
    Row.parent_ = Item->Name_ == "..";
    Row.directory_ = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY;
    // 여러 위치 결과(평면 보기 · 색인 검색)는 수백만 행이 정렬 작업 스레드에 남는다. 같은 값끼리의 순서를 선택 키(JSON,
    // 행당 약 300 B) 대신 폴더(작업 스레드가 폴더마다 한 번만 둔다) → 이름(행의 이름 문자열을 같이 쓴다)으로 정한다.
    const bool Results = searchResults_ && Item->storageEntry_ && !Row.parent_;
    const auto Path = Item->storageEntry_ && (Results || sortPathIndex_ >= 0 || flatTree_) ? QString::fromStdString(Item->storageEntry_->locator_.root_) : QString{};
    if (Results) {
        Row.id_ = Item->Name_;
        Row.folder_ = IsFlatListing() ? hc::flat::RelativeParent(flatBase_, Path) : Path.left(qMax(0, Path.lastIndexOf(u'\\')));
        Row.folderKnown_ = true;
    } else {
        Row.id_ = Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_;
        if (sortPathIndex_ >= 0 && Item->storageEntry_) Row.folder_ = hc::flat::RelativeParent(flatBase_, Path);
    }
    if (flatTree_ && IsFlatListing() && Item->storageEntry_) {
        const auto Parent = hc::flat::RelativeParent(flatBase_, Path);
        Row.tree_ = Parent.isEmpty() ? QStringList{} : Parent.split(u'\\');
        Row.tree_.append(Path.mid(Path.lastIndexOf(u'\\') + 1));
    }
    bool Skipped = false;
    for (const auto& Binding : sortBindings_) {
        auto Value = evaluateColumn(Item, Binding, Request, true, Request && fileRuleVisibleRows_.contains(Index));
        if (Value.Error() == "network-sort") {
            Skipped = true;
            Value = pendingDefaults_.value(Binding.definition_.id_);
        } else if (Value.State() == ValueState::Pending || Value.Error() == "query-budget") {
            Pending = true;
            Value = pendingDefaults_.value(Binding.definition_.id_);
        }
        Row.values_.append(Value);
    }
    if (Skipped && !Pending) networkSkipped_.insert(Index);
    else networkSkipped_.remove(Index);
    return Row;
}

void CFSModel::reviseSortRow(int Row, bool Request)
{
    if (!querySort_ || sortStopped_ || Row >= collector_.Count()) return;
    bool Pending = false;
    auto Updated = makeSortRow(Row, Request, Pending);
    if (!Pending) {
        collector_.Finish(Row);
        revisions_.insert(Row, std::move(Updated));
    } else if (!Request || columnQueries_->Saturated()) collector_.Retry(Row);
    if (!collectTimer_.isActive()) collectTimer_.start();
}

struct CFSModel::TagSnapshot
{
    using Source = hc::columns::ISortSnapshotSource;
    std::shared_ptr<Source> source_;
    QStringList fields_;
    QString folder_;
    QVector<Source::Entry> entries_;
    Source::Result result_;
    int next_ = 0;
};

namespace { hc::columns::ValueRevision columnRevision(const nsHC::TySpFileSource& Item); }

void CFSModel::startSortRows(quint64 Generation)
{
    using namespace hc::columns;
    if (Generation != sortGeneration_ || !querySort_ || sortStopped_ || loading_) return;
    if (!tagSnapshot_) {
        const auto Source = PluginFields::Instance().SnapshotSource();
        if (!Source || searchResults_ || collector_.Count()) return prepareSortRows(Generation);
        auto Snapshot = std::make_shared<TagSnapshot>();
        Snapshot->source_ = Source;
        for (const auto& Binding : sortBindings_) {
            const auto& D = Binding.definition_;
            auto Dependencies = Binding.compiled_.dependencies_;
            if (D.template_.isEmpty()) Dependencies = {D.fieldId_};
            if (!D.sortField_.isEmpty()) Dependencies = {D.sortField_};
            for (const auto& Id : Dependencies)
                if (IsTagField(Id) && !Snapshot->fields_.contains(Id)) Snapshot->fields_.append(Id);
        }
        if (Snapshot->fields_.isEmpty()) return prepareSortRows(Generation);
        Snapshot->entries_.reserve(sortSubmitted_);
        tagSnapshot_ = std::move(Snapshot);
    }
    const auto Snapshot = tagSnapshot_;
    QElapsedTimer Slice;
    Slice.start();
    while (Snapshot->next_ < sortSubmitted_ && Slice.elapsed() < 16) {
        const int Row = Snapshot->next_++;
        const auto& Item = vecNode_[Row];
        auto& Entry = Snapshot->entries_.emplaceBack();
        if ((Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) || !ruleFieldAllowed(Item,Snapshot->fields_.first())) continue;
        const auto Path = queryPath(Item);
        if (Path.isEmpty()) continue;
        const auto Rev = columnRevision(Item);
        const auto* Cached = ValueCache::Shared().Get(Path+QChar(0)+"tag",Rev);
        if (Cached && (Cached->contains("__error") || std::all_of(Snapshot->fields_.cbegin(),Snapshot->fields_.cend(),
            [&](const QString& Id) { return Cached->contains(Id); }))) continue;
        const QFileInfo Info(Path);
        if (Snapshot->folder_.isEmpty()) Snapshot->folder_ = Info.path();
        if (Snapshot->folder_ == Info.path()) Entry = {Info.fileName(),Rev};
    }
    if (Snapshot->next_ < sortSubmitted_) {
        QTimer::singleShot(0,this,[this,Generation] { startSortRows(Generation); });
        return;
    }
    if (Snapshot->folder_.isEmpty()) {
        tagSnapshot_.reset();
        return prepareSortRows(Generation);
    }
    auto* Watcher = new QFutureWatcher<void>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Generation,Watcher] {
        Watcher->deleteLater();
        if (Generation == sortGeneration_ && !sortStopped_) prepareSortRows(Generation);
    });
    Watcher->setFuture(QtConcurrent::run([Snapshot,Stop=snapshotStop_.get_token()] {
        Snapshot->result_ = Snapshot->source_->Build(Snapshot->folder_,Snapshot->fields_,Snapshot->entries_,Stop);
    }));
}

void CFSModel::prepareSortRows(quint64 Generation)
{
    using namespace hc::columns;
    if (Generation != sortGeneration_ || !querySort_ || sortStopped_ || loading_) return;
    const int Start = collector_.Count();
    if (Start >= sortSubmitted_) return;
    if (sortSubmitted_ > vecNode_.size()) { refreshColumnSortRanks(); return; }
    QElapsedTimer Slice;
    Slice.start();
    QVector<SortRow> Rows;
    QVector<Qt::SortOrder> Orders;
    for (const auto& Binding : sortBindings_)
        for (const auto& Sort : sortSubmittedSorts_) if (Binding.definition_.id_ == Sort.columnId_) {
            Orders.append(Sort.order_);
            break;
        }
    // 열 재연결 직후 화면 값이 도착해도 전체 행의 경로 색인을 한꺼번에 만들지 않는다.
    const bool Indexing = !queryRowsValid_;
    if (!Start && Indexing) {
        queryRows_.Clear(std::size_t(sortSubmitted_));
        scriptRows_.clear();
    }
    // 모델·캐시는 GUI 스레드 소유다. 값의 사본만 넘기고 다음 조각은 입력 처리 뒤에 만든다.
    do {
        const int Row = collector_.Count();
        if (tagSnapshot_ && Row < tagSnapshot_->entries_.size()) {
            auto Values = tagSnapshot_->result_.values_.take(Row);
            const auto& Entry = tagSnapshot_->entries_[Row];
            const auto& Item = vecNode_[Row];
            if (!Values.isEmpty() && Entry.name_==Item->Name_ && Entry.revision_==columnRevision(Item))
                columnQueries_->PrimeTags(queryPath(Item),Entry.revision_,std::move(Values));
        }
        bool Pending = false;
        Rows.append(makeSortRow(Row, false, Pending));
        // 여러 위치 결과의 id_는 이름이다. 스크립트 열의 행 색인은 선택 키로 다시 만든다.
        if (Indexing) indexQueryRow(Row, Rows.back().folderKnown_ ? nullptr : &Rows.back().id_);
        collector_.Add(Pending);
    } while (collector_.Count() < sortSubmitted_ && Slice.elapsed() < 16);
    const bool More = collector_.Count() < sortSubmitted_;
    if (!More) {
        queryRowsValid_ = true;
        tagSnapshot_.reset();
    }
    sortSequence_ = sortWorker_->Submit(Generation, !Start, std::move(Orders), sortSubmittedOptions_, Start,
        std::move(Rows), sortPathIndex_, More);
    if (More) QTimer::singleShot(0, this, [this, Generation] { prepareSortRows(Generation); });
    emit SortRowsPrepared(collector_.Count() - Start, Slice.nsecsElapsed());
}

void CFSModel::pumpSort()
{
    if (querySort_ && collector_.Count() < sortSubmitted_) { collectTimer_.stop(); return; }
    if (!querySort_ || sortStopped_ || loading_) { collectTimer_.stop(); return; }
    if (collector_.Remaining() && (sortApplied_ || readySequence_)) {
        collector_.Pump(fileRuleVisibleRows_, [this] { return columnQueries_->Saturated(); },
            [this](int Row) { reviseSortRow(Row, true); });
    }
    // 수집은 입력 중에도 계속한다. 그리드에 순위를 알리는 동작만 조용한 시점까지 미룬다.
    const int Configured = hc::columns::ValueCache::Shared().ApplyMs();
    const qint64 Interval = Configured ? qMax<qint64>(Configured, lastApplyCostMs_ * 4) : 0;
    if (sortApplied_ && !revisions_.isEmpty() && (!collector_.Remaining() || revisions_.size() >= 4096
        || (Interval && (!lastRevision_.isValid() || lastRevision_.elapsed() >= Interval / 2)))) {
        QVector<hc::columns::SortRankWorker::Revision> Changes;
        Changes.reserve(revisions_.size());
        for (auto It = revisions_.begin(); It != revisions_.end(); ++It) Changes.append({It.key(), std::move(It.value())});
        revisions_.clear();
        sortSequence_ = sortWorker_->Revise(sortGeneration_, std::move(Changes));
        lastRevision_.start();
    }
    // 10만 행에서 중간 순위를 올릴 때마다 GUI 정렬이 반복된다. 큰 목록은 첫 결과와
    // 마지막 결과만 올린다. 화면에 보이는 셀의 값 통지와 입력 대기는 그대로 유지한다.
    const bool Final = !collector_.Remaining() && revisions_.isEmpty() && readySequence_ == sortSequence_;
    if (!readyRanks_.isEmpty() && !hc::ui::InputGate::Busy() &&
        (!sortApplied_ || (sortSubmitted_ >= LargeQueryRows || !Interval ? Final : lastApply_.elapsed() >= Interval))) {
        sortApplied_ = readySequence_;
        auto Ranks = std::exchange(readyRanks_, {});
        const auto Generation = sortGeneration_;
        const int Count = int(Ranks.size());
        QElapsedTimer Cost;
        Cost.start();
        applySortRanks(Count, std::move(Ranks));
        if (sortGeneration_ != Generation) return;
        lastApplyCostMs_ = (Cost.nsecsElapsed() + 999999) / 1000000;
        // 대형 목록에서 그리드 갱신 자체가 간격보다 길어도 다음 수집·입력 시간을 보장한다.
        lastApply_.start();
        lastRevision_.start();
    }
    if (!SortCollecting()) {
        collectTimer_.stop();
        columnQueries_->SetCollecting(false);
    }
    refreshColumnStatus();
}

void CFSModel::resetSortWorker()
{
    snapshotStop_.request_stop();
    snapshotStop_ = std::stop_source{};
    tagSnapshot_.reset();
    // 이전 결과의 순위가 늦게 도착해도 새 목록에 쓰지 않는다. 정렬 키 메모리도 해제한다.
    collectTimer_.stop();
    if (querySort_ && collector_.Count() < sortSubmitted_) queryRowsValid_ = false;
    collector_ = {};
    lastApplyCostMs_ = 0;
    networkSkipped_.clear();
    revisions_.clear(); pendingDefaults_.clear(); sortBindings_.clear();
    readyRanks_.clear(); sortApplied_ = readySequence_ = sortSequence_ = 0;
    rankApplyTimer_.stop(); deferredRanks_.clear(); rankApply_.invalidate(); rankApplyCostMs_ = 0;
    querySort_ = sortStopped_ = false;
    columnQueries_->SetCollecting(false);
    lastApply_.invalidate(); lastRevision_.invalidate();
    ++sortGeneration_; sortSubmitted_ = sortRanked_ = 0; sortSubmittedSorts_.clear();
    if (sortWorker_) sortWorker_->Clear(sortGeneration_);
}

void CFSModel::receiveSortRanks(quint64 Generation, quint64 Sequence, int Rows, QVector<int> Ranks)
{
    if (Generation != sortGeneration_ || Sequence <= readySequence_ || sortStopped_ || loading_) return;
    if (Ranks.isEmpty() || Rows > vecNode_.size()) { sortSubmitted_ = 0; refreshColumnSortRanks(); return; }
    // 그 사이 정렬 규칙이 바뀌었으면(취소로 되돌림 등) 지금 규칙으로 다시 계산한다.
    if (sortSubmittedSorts_ != columnSorts_) { sortSubmitted_ = 0; refreshColumnSortRanks(); return; }
    if (resultSource_ == ResultSource::Everything && Rows < sortSubmitted_) return;
    if (querySort_ && Rows < sortSubmitted_) return;
    readySequence_ = Sequence;
    if (querySort_) {
        // 대형 목록은 최초 표시 순서로 수집하되, 화면에 들어온 행은 Pump에서 계속 우선한다.
        if (collector_.Remaining() && (!sortApplied_ || Rows < LargeQueryRows)) collector_.Reorder(Ranks);
        readyRanks_ = std::move(Ranks);
        if (!collectTimer_.isActive()) collectTimer_.start();
        pumpSort();
        return;
    }
    if (deferFlatRanks(Generation, Rows, Ranks)) return;
    applySortRanks(Rows, std::move(Ranks));
}

bool CFSModel::deferFlatRanks(quint64 Generation, int Rows, QVector<int>& Ranks)
{
    // 반영 한 번은 그리드 전체 재배치 · 선택 복원이라 행 수에 비례한다. 열거가 끝났고 더 새 결과도 없으면 바로 반영한다.
    if (resultSource_ != ResultSource::Flat || Rows < LargeQueryRows || !rankApply_.isValid()) return false;
    if (!IsFlatRunning() && Rows >= sortSubmitted_) return false;
    const qint64 Wait = qMax(FlatRankApplyMinMs, rankApplyCostMs_ * 4) - rankApply_.elapsed();
    // 방향키 입력 중에는 행이 자리를 옮기지 않게 미룬다(반영 한 번이 300만 행에서 0.3초다). applyDeferredRanks가 상한을 둔다.
    const bool Input = hc::ui::InputGate::Busy();
    if (Wait <= 0 && Rows >= sortSubmitted_ && !Input) return false;
    deferredRanks_ = std::move(Ranks); deferredRows_ = Rows; deferredGeneration_ = Generation;
    // 더 새 결과가 오고 있으면(Rows < 제출한 행 수) 그것을 기다리되, 간격이 지나면 지금 것으로 임시 정렬을 보인다.
    if (!rankApplyTimer_.isActive())
        rankApplyTimer_.start(int(qBound<qint64>(Input ? hc::ui::InputGate::DefaultQuietMs : 0, Wait, FlatRankApplyMinMs * 60)));
    return true;
}

void CFSModel::applyDeferredRanks()
{
    if (deferredRanks_.isEmpty()) return;
    if (IsFlatRunning() && hc::ui::InputGate::Busy() && rankApply_.elapsed() < FlatRankInputDeferMs) {
        rankApplyTimer_.start(hc::ui::InputGate::DefaultQuietMs);
        return;
    }
    auto Ranks = std::exchange(deferredRanks_, {});
    if (deferredGeneration_ != sortGeneration_ || sortStopped_ || loading_ || deferredRows_ > vecNode_.size() || sortSubmittedSorts_ != columnSorts_) return;
    applySortRanks(deferredRows_, std::move(Ranks));
}

void CFSModel::applySortRanks(int Rows, QVector<int> Ranks)
{
    QElapsedTimer Cost; Cost.start();
    const auto Measure = qScopeGuard([&] { rankApplyCostMs_ = (Cost.nsecsElapsed() + 999999) / 1000000; rankApply_.start(); });
    rankApplyTimer_.stop(); deferredRanks_.clear();
    sortRanked_ = Rows;
    const auto Previous = columnSortRanks_;
    // 순위가 바뀌면 그리드가 다시 정렬한다. 보기가 선택 · 커서 · 스크롤을 보존하도록 값 변경 구간으로 감싼다.
    emit ColumnValuesChanging();
    columnSortRanks_ = std::move(Ranks);
    // 아직 작업 스레드에 반영되지 않은 뒤쪽 행은 도착 순서대로 맨 뒤에 둔다.
    for (int Row = Rows; Row < vecNode_.size(); ++Row) columnSortRanks_.append(Row);
    if (querySort_) pinArchiveRoot();
    completedSorts_ = columnSorts_;
    if (querySort_ && rowCount() && columnCount()) {
        notifiedRankSorts_ = columnSorts_;
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
            {GridSortRole});
    } else notifySortRanks(Previous);
    emit ColumnValuesChanged();
    refreshColumnStatus();
}

bool CFSModel::IsEverythingRunning() const
{
    return everythingSession_ && everythingSession_->Running();
}

void CFSModel::SetEverythingDisplayInterval(int Interval)
{
    if (everythingSession_) everythingSession_->SetDisplayInterval(Interval);
}

std::shared_ptr<hc::storage::IStorageProvider> CFSModel::ProviderFor(const hc::storage::EntrySnapshot& Entry) const
{
    if (!searchResults_) return acceptedProvider_;
    if (hc::remote::panel::IsRemote(Entry.locator_)) return {};
    return Entry.locator_.kind_ == hc::storage::LocatorKind::Smb ? searchSmb_ : searchLocal_;
}

std::shared_ptr<hc::storage::IEntryIndex> CFSModel::DirectoryEntries() const
{
    if (!searchResults_) return pageSource_;
    class Snapshot final : public hc::storage::IEntryIndex {
    public:
        std::vector<hc::storage::EntrySnapshot> entries_;
        std::uint64_t Count() const override { return entries_.size(); }
        hc::storage::Result<hc::storage::EntryPage> Read(std::uint64_t Offset, std::size_t MaxItems, const hc::storage::OperationContext& Context) const override {
            if (const auto Failure = Context.Check({"search-results"})) return *Failure;
            hc::storage::EntryPage Page;
            for (auto Row = Offset; Row < entries_.size() && Page.entries_.size() < MaxItems; ++Row) Page.entries_.push_back(entries_[Row]);
            Page.end_ = Offset + Page.entries_.size() >= entries_.size(); return Page;
        }
    };
    auto Value = std::make_shared<Snapshot>(); Value->entries_.reserve(vecNode_.size());
    for (const auto& Item : vecNode_) if (Item->storageEntry_) Value->entries_.push_back(*Item->storageEntry_);
    return Value;
}

nsHC::TySpFileSource CFSModel::makeDisplayItem(hc::storage::EntrySnapshot Entry, const QPixmap& FolderIcon, const QPixmap& FileIcon) const
{
    nsHC::TySpFileSource Item(new nsHC::CFileSourceT, [](nsHC::CFileSourceT* Value) { if (Value->PIDL) CoTaskMemFree(Value->PIDL); delete Value; });
    Item->Name_ = QString::fromStdString(Entry.hints_.contains("virtualArchiveRoot") ? Entry.hints_.at("displayName") : Entry.name_); Item->Ext_ = nsCmn::nsCmnPath::GetFileExtension(Item->Name_);
    Item->Attributes_ = Entry.attributes_; Item->Size_ = qint64(Entry.size_);
    if (Entry.createdUtcMs_) Item->Created_ = QDateTime::fromMSecsSinceEpoch(Entry.createdUtcMs_);
    if (Entry.modifiedUtcMs_) Item->Modified_ = QDateTime::fromMSecsSinceEpoch(Entry.modifiedUtcMs_);
    if (hc::settings::FileColorRules::HasDecomposedName(Item->Name_)) Item->Flags_ |= nsHC::CFileSourceT::FS_FLAG_UNICODE_NFD;
    if (Entry.hints_.contains("reparseTag")) Item->Reserved0_ = QString::fromStdString(Entry.hints_.at("reparseTag")).toUInt();
    if (Entry.hints_.contains("shellPidl")) {
        const auto Bytes = QByteArray::fromBase64(QByteArray::fromStdString(Entry.hints_.at("shellPidl")));
        Item->PIDL = static_cast<LPITEMIDLIST>(CoTaskMemAlloc(Bytes.size()));
        if (Item->PIDL) memcpy(Item->PIDL, Bytes.data(), Bytes.size());
        Item->Flags_ |= nsHC::CFileSourceT::FS_FLAG_PIDL;
    }
    Item->Icon = Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY || Entry.directory_ ? FolderIcon : FileIcon; Item->storageEntry_ = std::move(Entry);
    return Item;
}

void CFSModel::appendSearchResults(std::vector<hc::storage::EntrySnapshot> Entries)
{
    if (!searchResults_ || Entries.empty()) return;
    emit ColumnValuesChanging();
    const bool Explorer = displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool());
    const auto FolderIcon = GenericIcon(true, iconPixels_, Explorer), FileIcon = GenericIcon(false, iconPixels_, Explorer);
    QVector<nsHC::TySpFileSource> Items; Items.reserve(Entries.size());
    const auto First = vecNode_.size();
    index_.Append(Entries, int(First));
    for (auto& Entry : Entries) Items.push_back(makeDisplayItem(std::move(Entry), FolderIcon, FileIcon));
    createBuiltFsValues(Items);
    beginInsertRows({}, int(First), int(First + Items.size() - 1));
    for (auto& Item : Items) {
        if (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) ++directoryCount_;
        else { ++fileCount_; totalSize_ += quint64(Item->Size_); }
        if (flatGroupRecent_ && IsFlatListing()) noteFlatFolder(Item);
        // 트리의 처음 펼침: 새 폴더 행은 설정한 단계부터 접힌 채로 들어온다.
        if (flatTree_ && flatTreeExpand_ >= 0 && IsFlatListing() && Item->storageEntry_ && Item->storageEntry_->directory_ && flatDepth(Item) >= flatTreeExpand_)
            flatCollapsed_.insert(flatRelative(Item, true));
        vecNode_.push_back(std::move(Item));
    }
    // 여러 위치 결과의 순서는 열 정렬 순위가 정한다. 이름 순위(USR_ROLE_SORT)는 일반 폴더에서만 쓴다.
    // Give the grid valid temporary ranks at insertion. Previously it saw every
    // existing row revert to its source row until the new ranks were appended.
    // 평면 보기도 같다: 새 행은 맨 뒤 임시 순위로 들어가므로 병합 뒤 전체 알림(행 수만큼 다시 읽기)이 필요 없다.
    if ((resultSource_ == ResultSource::Everything || resultSource_ == ResultSource::Flat) && !columnSorts_.isEmpty() && columnSortRanks_.size() == First)
        for (int Row = int(First); Row < vecNode_.size(); ++Row) columnSortRanks_.append(Row);
    endInsertRows(); refreshColumnSortRanks(int(First)); refreshDisplayIcons(int(First));
    // 폴더 그룹의 "최근 수정 먼저": 새 행이 폴더의 최근 시각을 바꿨을 수 있으므로 앞쪽 행의 그룹 순서를 다시 읽게 한다.
    if (flatGroupRecent_ && IsFlatListing() && First > 0 && columnCount()) emit dataChanged(index(0, 0), index(int(First) - 1, columnCount() - 1), {GroupOrderRole});
    if (flatTree_ && IsFlatListing()) { refreshFlatTreeTotals(); if (flatTreeExpand_ >= 0) emit FlatTreeChanged(); }
    emit ColumnValuesChanged(); emit SearchResultsChanged();
}

CFSModel::PreparedFileRow CFSModel::prepareFileRow(const hc::storage::EntrySnapshot& Entry)
{
    PreparedFileRow Row; Row.name_ = QString::fromStdString(Entry.hints_.contains("virtualArchiveRoot") ? Entry.hints_.at("displayName") : Entry.name_);
    Row.extension_ = nsCmn::nsCmnPath::GetFileExtension(Row.name_);
    if (Entry.createdUtcMs_) Row.created_ = QDateTime::fromMSecsSinceEpoch(Entry.createdUtcMs_);
    if (Entry.modifiedUtcMs_) Row.modified_ = QDateTime::fromMSecsSinceEpoch(Entry.modifiedUtcMs_);
    if (hc::settings::FileColorRules::HasDecomposedName(Row.name_)) Row.flags_ |= nsHC::CFileSourceT::FS_FLAG_UNICODE_NFD;
    if (Entry.hints_.contains("reparseTag")) Row.reparseTag_ = QString::fromStdString(Entry.hints_.at("reparseTag")).toUInt();
    if (Entry.hints_.contains("shellPidl")) {
        Row.pidl_ = QByteArray::fromBase64(QByteArray::fromStdString(Entry.hints_.at("shellPidl")));
        Row.flags_ |= nsHC::CFileSourceT::FS_FLAG_PIDL;
    }
    return Row;
}
namespace {
int FileNameGroup(const QString& Name, const hc::storage::EntrySnapshot* Entry, bool Directory)
{
    return Name == ".." ? 0 : Entry && Entry->hints_.contains("virtualArchiveRoot") ? 1 : Directory ? 2 : 3;
}

QVector<int> buildNameRanks(const QVector<QString>& Names, const QVector<int>& Groups, hc::columns::SortTextOptions Options);
}

bool CFSModel::hasPlainNameColumn(const ColumnView& View)
{
    if (View.VecColumns.isEmpty()) return false;
    const auto& Name = View.VecColumns.front().definition_;
    return Name.fieldId_ == "file.name" && Name.template_.isEmpty();
}

bool CFSModel::HasSelectionRowLookup() const
{
    // 여러 위치 결과는 행마다 색인에 들어간다(RemoveSearchRows는 다시 만든다). 같은 키가 겹치면(정션을 따라간
    // 평면 보기에서 같은 파일 ID) 개수가 줄어 전체 행 조회로 돌아간다. 없으면 선택 복원이 묶음마다 모든 행을 훑는다.
    if (resultSource_ == ResultSource::Everything || resultSource_ == ResultSource::Flat) return rowCount() == index_.Count();
    // Provider listings may have a synthetic parent. A duplicate selection key
    // (for example hard links) needs the view's existing full-row lookup.
    return UsesIndexedOrder() && pageView_ && !searchResults_ && pageView_->Count() == std::uint64_t(index_.Count())
        && (rowCount() == index_.Count() || (rowCount() == index_.Count() + 1 && vecNode_.front()->Name_ == ".."));
}

QModelIndex CFSModel::IndexForSelectionKey(const QString& Key) const
{
    if (HasSelectionRowLookup())
        if (const int Row = index_.Row(Key); Row >= 0) return index(Row + rowCount() - index_.Count(), 0);
    return {};
}

CFSModel::PreparedListing CFSModel::prepareListing(const std::vector<hc::storage::EntrySnapshot>& Entries, bool PrepareNameRanks,
    hc::columns::SortTextOptions Options, std::stop_token Token)
{
    PreparedListing Prepared;
    {
        hc::startup::Span Trace("listing.index.prepare");
        Prepared.index_ = hc::workspace::DirectoryIndex::Prepare(Entries);
    }
    hc::startup::Span Trace("listing.rowValues");
    Prepared.rows_.reserve(Entries.size());
    for (const auto& Entry : Entries) {
        if (Token.stop_requested()) return {};
        Prepared.rows_.push_back(prepareFileRow(Entry));
    }
    if (PrepareNameRanks && !Token.stop_requested()) {
        QVector<QString> Names; QVector<int> Groups;
        Names.reserve(Entries.size() + 1); Groups.reserve(Entries.size() + 1);
        Names.append(QStringLiteral("..")); Groups.append(0);
        for (std::size_t Row = 0; Row < Entries.size(); ++Row) {
            const auto& Entry = Entries[Row];
            const auto& Name = Prepared.rows_[Row].name_;
            Names.append(Name);
            Groups.append(FileNameGroup(Name, &Entry, Entry.attributes_ & FILE_ATTRIBUTE_DIRECTORY));
        }
        Prepared.nameRanks_ = buildNameRanks(Names, Groups, Options);
    }
    return Prepared;
}

std::optional<CFSModel::ListingDelta> CFSModel::prepareListingDelta(
    const std::vector<hc::storage::EntrySnapshot>& Previous, const std::vector<hc::storage::EntrySnapshot>& Next)
{
    // A contiguous insertion or removal needs one structural notification.
    // Scattered changes use the prepared reset to avoid repeatedly rebuilding the grid.
    constexpr int MaxChangedRows = 1024, MaxChangedRanges = 8;
    const int Before = int(Previous.size()), After = int(Next.size());
    if (std::abs(Before - After) > MaxChangedRows) return std::nullopt;
    ListingDelta Delta{Before};
    while (Delta.first_ < std::min(Before, After) && Previous[Delta.first_].locator_ == Next[Delta.first_].locator_) ++Delta.first_;
    Delta.removed_ = std::max(0, Before - After);
    Delta.inserted_ = std::max(0, After - Before);
    int Changed = Delta.removed_ + Delta.inserted_;
    for (int Row = 0; Row < After; ++Row) {
        if (Row >= Delta.first_ && Row < Delta.first_ + Delta.inserted_) continue;
        const auto& Old = Previous[Row < Delta.first_ ? Row : Row + Delta.removed_ - Delta.inserted_];
        const auto& New = Next[Row];
        if (Old.locator_ != New.locator_ || Old.id_.scope_ != New.id_.scope_
            || (Old.id_.scope_ == hc::storage::IdentityScope::Persistent
                && (Old.id_.providerId_ != New.id_.providerId_ || Old.id_.key_ != New.id_.key_))) return std::nullopt;
        if (Old.id_ == New.id_ && Old.name_ == New.name_ && Old.directory_ == New.directory_ && Old.size_ == New.size_
            && Old.attributes_ == New.attributes_ && Old.createdUtcMs_ == New.createdUtcMs_ && Old.modifiedUtcMs_ == New.modifiedUtcMs_
            && Old.hints_ == New.hints_) continue;
        if (++Changed > MaxChangedRows) return std::nullopt;
        if (!Delta.changed_.isEmpty() && Delta.changed_.last().second + 1 == Row) Delta.changed_.last().second = Row;
        else Delta.changed_.append({Row, Row});
        if (Delta.changed_.size() > MaxChangedRanges) return std::nullopt;
    }
    return Delta;
}

bool CFSModel::canApplyListingDelta() const
{
    if (!hasPlainNameColumn(columnView_) || grouping_.enabled_ || searchResults_
        || property("hc.selectAllEntries").toBool()) return false;
    const auto Async = [](const QString& Field) {
        return Field.startsWith("lua.") || !hc::columns::QueryFamily(Field).isEmpty() || hc::columns::IsVfsColumn(Field);
    };
    for (const auto& Binding : columnView_.VecColumns) {
        const auto& Definition = Binding.definition_;
        if (Async(Definition.fieldId_) || Async(Definition.sortField_)
            || Async(hc::columns::DisplayField(columnView_.profile_, Definition))
            || std::any_of(Binding.compiled_.dependencies_.cbegin(), Binding.compiled_.dependencies_.cend(), Async)) return false;
    }
    return true;
}

bool CFSModel::canReplaceEntryRows() const
{
    if (!hasPlainNameColumn(columnView_) || searchResults_ || property("hc.selectAllEntries").toBool()) return false;
    const auto Unsupported = [](const QString& Field) { return hc::columns::IsVfsColumn(Field); };
    for (const auto& Binding : columnView_.VecColumns) {
        const auto& Definition = Binding.definition_;
        if (Unsupported(Definition.fieldId_) || Unsupported(Definition.sortField_)
            || Unsupported(hc::columns::DisplayField(columnView_.profile_, Definition))
            || std::any_of(Binding.compiled_.dependencies_.cbegin(), Binding.compiled_.dependencies_.cend(), Unsupported)) return false;
    }
    return true;
}

nsHC::TySpFileSource CFSModel::makePreparedItem(hc::storage::EntrySnapshot Entry, PreparedFileRow Row)
{
    nsHC::TySpFileSource Item(new nsHC::CFileSourceT, [](nsHC::CFileSourceT* Value) { if (Value->PIDL) CoTaskMemFree(Value->PIDL); delete Value; });
    Item->Name_ = std::move(Row.name_); Item->Ext_ = std::move(Row.extension_);
    Item->Attributes_ = Entry.attributes_; Item->Size_ = Entry.size_;
    Item->Created_ = std::move(Row.created_); Item->Modified_ = std::move(Row.modified_);
    Item->Flags_ = Row.flags_; Item->Reserved0_ = Row.reparseTag_;
    if (Row.flags_ & nsHC::CFileSourceT::FS_FLAG_PIDL) {
        Item->PIDL = static_cast<LPITEMIDLIST>(CoTaskMemAlloc(Row.pidl_.size()));
        if (Item->PIDL) memcpy(Item->PIDL, Row.pidl_.data(), Row.pidl_.size());
    }
    Item->storageEntry_ = std::move(Entry);
    return Item;
}

void CFSModel::applyListingDelta(std::vector<hc::storage::EntrySnapshot> Entries, PreparedListing Prepared)
{
    hc::startup::Span Trace("listing.publishDelta");
    const auto& Delta = *Prepared.delta_;
    const int First = Delta.first_ + 1; // The synthetic parent stays at row zero.
    const auto NextRow = [&](int Row) {
        if (Row < First) return Row;
        if (Row < First + Delta.removed_) return -1;
        return Row + Delta.inserted_ - Delta.removed_;
    };
    const auto Now = fileRuleDisplayClock_.elapsed();
    QMap<int, DisplayedFileRule> RetainedStyles;
    for (const int OldRow : displayedFileRules_.keys()) {
        const int Row = NextRow(OldRow);
        const auto* Style = displayedFileRules_.object(OldRow);
        if (OldRow >= 0 && OldRow < vecNode_.size() && Row >= 0 && Row <= int(Entries.size()) && Style
            && Style->item_ == vecNode_[OldRow] && !Style->style_.pending_ && (!Style->expiresAt_ || Style->expiresAt_ > Now))
            RetainedStyles.insert(Row, *Style);
    }
    const auto VisibleRules = fileRuleVisibleRows_;
    const bool Explorer = displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool());
    const auto Folder = GenericIcon(true, iconPixels_, Explorer), File = GenericIcon(false, iconPixels_, Explorer);
    const auto Make = [&](int Row) {
        auto Item = makePreparedItem(std::move(Entries[Row - 1]), std::move(Prepared.rows_[Row - 1]));
        Item->Icon = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ? Folder : File;
        return Item;
    };
    const auto UpdateTotals = [this](const nsHC::TySpFileSource& Item, int Change) {
        if (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) directoryCount_ += Change;
        else fileCount_ += Change;
        const auto Size = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ? Item->directorySize_.value_or(0) : quint64(Item->Size_);
        if (Change > 0) totalSize_ += Size;
        else totalSize_ -= Size;
    };
    const auto UpdateRanks = [&] {
        nameSortRanks_ = std::move(Prepared.nameRanks_);
        columnSortRanks_.resize(vecNode_.size()); std::iota(columnSortRanks_.begin(), columnSortRanks_.end(), 0);
    };
    carryDirectorySizes_ = false;
    queryRefreshTimer_.stop();
    resetFileRules();
    columnQueries_->Reset();
    ruleFieldRequests_.clear(); ruleFieldsStale_.clear(); ruleRecolorPaths_.clear();
    iconVisibleRows_.clear();
    // Qt observers need the new order during rowsInserted/rowsRemoved.
    if (Delta.inserted_) {
        beginInsertRows({}, First, First + Delta.inserted_ - 1);
        vecNode_.insert(First, Delta.inserted_, nsHC::TySpFileSource{});
        for (int Row = First; Row < First + Delta.inserted_; ++Row) {
            vecNode_[Row] = Make(Row);
            UpdateTotals(vecNode_[Row], 1);
        }
        UpdateRanks();
        endInsertRows();
    } else if (Delta.removed_) {
        beginRemoveRows({}, First, First + Delta.removed_ - 1);
        for (int Row = First; Row < First + Delta.removed_; ++Row) {
            const auto& Item = vecNode_[Row];
            if (!ruleFields_.isEmpty()) ruleFields_.remove(queryPath(Item));
            if (Item->directorySize_) directorySizeStale_.remove(QString::fromStdString(hc::storage::Serialize(Item->storageEntry_->id_)));
            UpdateTotals(Item, -1);
        }
        vecNode_.remove(First, Delta.removed_);
        UpdateRanks();
        endRemoveRows();
    } else UpdateRanks();
    index_.PublishPrepared(std::move(Prepared.index_));
    for (const auto& [Begin, End] : Delta.changed_) {
        for (int Row = Begin + 1; Row <= End + 1; ++Row) {
            auto Item = Make(Row);
            const auto& Previous = vecNode_[Row];
            if (!ruleFields_.isEmpty()) ruleFields_.remove(queryPath(Previous));
            if (Previous->directorySize_) directorySizeStale_.remove(QString::fromStdString(hc::storage::Serialize(Previous->storageEntry_->id_)));
            if (Item->storageEntry_->directory_ && Previous->storageEntry_->directory_) {
                Item->directorySize_ = Previous->directorySize_;
                if (Item->directorySize_) {
                    Item->Size_ = Previous->Size_;
                    directorySizeStale_.insert(QString::fromStdString(hc::storage::Serialize(Item->storageEntry_->id_)));
                }
            }
            UpdateTotals(Previous, -1); UpdateTotals(Item, 1);
            vecNode_[Row] = std::move(Item);
        }
    }
    // A stream write may leave list metadata intact. Keep the displayed value
    // while rechecking visible entries; offscreen entries recheck on paint.
    for (auto It = ruleFields_.cbegin(); It != ruleFields_.cend(); ++It) ruleFieldsStale_.insert(It.key());
    qint64 DisplayDeadline = 0;
    for (auto It = RetainedStyles.begin(); It != RetainedStyles.end(); ++It) {
        const auto& Item = vecNode_[It.key()];
        if (It->item_ != Item) {
            It->item_ = Item;
            if (!It->expiresAt_) It->expiresAt_ = Now + 500;
        }
        if (It->expiresAt_ && (!DisplayDeadline || It->expiresAt_ < DisplayDeadline)) DisplayDeadline = It->expiresAt_;
        displayedFileRules_.insert(It.key(), new DisplayedFileRule{std::move(It.value())});
    }
    if (DisplayDeadline) fileRuleDisplayTimer_.start(int(qMax(qint64(1), DisplayDeadline - fileRuleDisplayClock_.elapsed())));
    if (!ruleFieldsStale_.isEmpty())
        for (const int OldRow : VisibleRules)
            if (const int Row = NextRow(OldRow); Row >= 0 && Row < rowCount()) revalidateRuleFields(vecNode_[Row]);
    for (const auto& [Begin, End] : Delta.changed_)
        if (columnCount()) emit dataChanged(index(Begin + 1, 0), index(End + 1, columnCount() - 1));
    refreshColumnStatus();
    RequestDirectorySizes({}, true);
}

void CFSModel::publishProvider(std::vector<hc::storage::EntrySnapshot> Entries, std::vector<hc::settings::FileRuleResult> Styles,
    PreparedListing Prepared, const DirectoryColumns* Columns, bool CancelSort)
{
    QScopedValueRollback Publishing(publishingProvider_, true);
    hc::startup::Span Trace("listing.publish");
    const auto IconIdentity = [](const hc::storage::EntrySnapshot& Entry) {
        return hc::workspace::SelectionKey(Entry) + ':' + QString::number(Entry.modifiedUtcMs_) + ':' + QString::number(Entry.size_) + ':' + QString::number(Entry.attributes_);
    };
    QHash<QString, QPixmap> PreviousIcons;
    QHash<QString, DisplayedFileRule> PreviousStyles;
    QMap<int, DisplayedFileRule> RetainedStyles;
    const auto DisplayNow = fileRuleDisplayClock_.elapsed();
    if (automaticRefresh_) for (const int Row : displayedFileRules_.keys()) {
        const auto* Previous = displayedFileRules_.object(Row);
        if (!Previous || !Previous->item_->storageEntry_ || Previous->style_.pending_
            || (Previous->expiresAt_ && Previous->expiresAt_ <= DisplayNow)) continue;
        auto Copy = *Previous;
        if (!Copy.expiresAt_) Copy.expiresAt_ = DisplayNow + 500;
        const auto Key = hc::workspace::SelectionKey(*Copy.item_->storageEntry_);
        PreviousStyles.insert(Key, std::move(Copy));
    }
    for (const int Row : iconVisibleRows_) if (Row >= 0 && Row < vecNode_.size() && vecNode_[Row]->storageEntry_ && !vecNode_[Row]->Icon.isNull())
        PreviousIcons.insert(IconIdentity(*vecNode_[Row]->storageEntry_), vecNode_[Row]->Icon);
    directorySizeStop_.request_stop(); directorySizeStop_ = std::stop_source{}; directorySizePending_.clear();
    // A background re-list keeps the rule values of entries whose metadata did not change, so a write to
    // one file does not send every colored row back to the pending colour while it is re-queried.
    QHash<QString, QPair<QString, hc::columns::FieldValues>> KnownRuleFields;
    if (automaticRefresh_)
        for (const auto& Old : vecNode_)
            if (Old->storageEntry_) if (const auto Path = queryPath(Old); !Path.isEmpty())
                if (const auto Found = ruleFields_.constFind(Path); Found != ruleFields_.cend()) KnownRuleFields.insert(Path, {IconIdentity(*Old->storageEntry_), *Found});
    requestOnlyValues_ = false; columnQueries_->Reset(); clearRuleFields(); columnSortRanks_.clear();
    // The directory tracker re-lists the open folder on changes and on its periodic rescan. Keep each folder's
    // measured size on screen while it is re-measured instead of turning every folder back to "calculating".
    // An explicit refresh or navigation starts without sizes.
    QHash<QString, quint64> KnownSizes;
    if (std::exchange(carryDirectorySizes_, false))
        for (const auto& Old : vecNode_)
            if (Old->storageEntry_ && Old->directorySize_) KnownSizes.insert(QString::fromStdString(hc::storage::Serialize(Old->storageEntry_->id_)), *Old->directorySize_);
    directorySizeStale_.clear();
    { hc::startup::Span Phase("listing.index"); index_.PublishPrepared(std::move(Prepared.index_)); }
    // The whole listing fits beside the previous folder, up to the budget the
    // background pass may style.
    fileColorCache_.setMaxCost(int(qBound<qsizetype>(8192, qsizetype(Entries.size()) + 8192, qsizetype(FileRuleCompleteRows) + 8192)));
    QVector<nsHC::TySpFileSource> Items; Items.reserve(Entries.size() + 1);
    if (!GetRoot()->property("hc.git.changed").toBool() &&
        (GetRoot()->ReadLocation(GetCurrentPathWithRoot()).kind_ != hc::storage::LocatorKind::Shell || GetRootCount() > 1))
    {
        auto Parent = std::make_shared<nsHC::CFileSourceT>();
        Parent->Name_ = "..";
        Parent->Attributes_ = FILE_ATTRIBUTE_DIRECTORY;
        Items.push_back(Parent);
    }
    const bool Explorer = displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool());
    const auto FolderIcon = GenericIcon(true, iconPixels_, Explorer);
    const auto FileIcon = GenericIcon(false, iconPixels_, Explorer);
    const int ParentRows = int(Items.size());
    int Files = 0, Directories = ParentRows;
    std::uint64_t Size = 0;
    std::size_t Seeded = 0;
    int FirstUnseeded = -1;
    QHash<int, DisplayedFileRule> UnfiledSeeds;
    { hc::startup::Span Phase("listing.items");
    for (auto& Entry : Entries)
    {
        const auto Seed = Seeded++;
        auto Row = Seed < Prepared.rows_.size() ? std::move(Prepared.rows_[Seed]) : prepareFileRow(Entry);
        const auto PreviousIcon = PreviousIcons.isEmpty() ? QPixmap{} : PreviousIcons.value(IconIdentity(Entry));
        auto Item = makePreparedItem(std::move(Entry), std::move(Row));
        // Generic icons avoid filesystem/network calls on the GUI thread.
        Item->Icon = PreviousIcon.isNull() ? (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ? FolderIcon : FileIcon) : PreviousIcon;
        if (Item->storageEntry_->directory_) {
            const auto Key = QString::fromStdString(hc::storage::Serialize(Item->storageEntry_->id_));
            if (const auto Known = KnownSizes.constFind(Key); Known != KnownSizes.cend()) {
                Item->directorySize_ = *Known; Item->Size_ = qint64(qMin<quint64>(*Known, (std::numeric_limits<qint64>::max)()));
                directorySizeStale_.insert(Key);
            }
        }
        // The worker evaluated this row from the same snapshot; keying it from the
        // finished item guarantees the first paint finds it.
        if (Seed < Styles.size()) {
            auto& Style = Styles[Seed];
            if (const auto Input = fileRuleInput(Item); seedMatchesFields(*Item->storageEntry_, Input)) {
                if (Style.validUntilUtcMs_) scheduleFileRuleExpiry(*Style.validUntilUtcMs_);
                fileColorCache_.insert(hc::settings::FileRuleKey::From(Input), new CachedFileRule{std::move(Style)});
            } else {
                // Not a style for the row's key, but what it proved without the values still holds: the
                // first paint shows it instead of a plain row (VM, 3000 files: 16 of 17 rows plain at publish).
                if (FirstUnseeded < 0) FirstUnseeded = int(Items.size());
                UnfiledSeeds.insert(int(Items.size()), {Item, std::move(Style)});
            }
        }
        if (!PreviousStyles.isEmpty()) {
            const auto Previous = PreviousStyles.constFind(hc::workspace::SelectionKey(*Item->storageEntry_));
            if (Previous != PreviousStyles.cend()) RetainedStyles.insert(int(Items.size()), {Item, Previous->style_, Previous->expiresAt_});
        }
        if (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) { ++Directories; Size += Item->directorySize_.value_or(0); }
        else { ++Files; Size += Item->Size_; }
        Items.push_back(std::move(Item));
    }
    }
    // Restored only after the seeds are keyed: the worker styled them without these values, so keying a
    // seed with them would file a pending style under the decided key.
    if (!KnownRuleFields.isEmpty())
        for (const auto& Item : Items)
            if (const auto Path = queryPath(Item); !Path.isEmpty())
                if (const auto Known = KnownRuleFields.constFind(Path); Known != KnownRuleFields.cend() && Known->first == IconIdentity(*Item->storageEntry_))
                    { ruleFields_.insert(Path, Known->second); ruleFieldsStale_.insert(Path); }
    if (!Columns) { hc::startup::Span Values("listing.values"); createBuiltFsValues(Items); }
    { hc::startup::Span Phase("listing.modelReset");
    beginResetModel();
    if (Columns) {
        setColumnBinding(*Columns->view_);
        if (!CancelSort) setSortDefinitions(Columns->view_->profile_.sorts_);
        createBuiltFsValues(Items);
    }
    vecNode_ = std::move(Items);
    unfiledSeeds_ = std::move(UnfiledSeeds);
    // A growing download invalidates its metadata and needs fresh rule evaluation.
    // Retain only its last painted style, never the values used by rules/selection.
    // Repeated re-lists keep the original deadline so stale display cannot persist.
    qint64 DisplayDeadline = 0;
    for (auto It = RetainedStyles.cbegin(); It != RetainedStyles.cend(); ++It) {
        displayedFileRules_.insert(It.key(), new DisplayedFileRule{It.value()});
        if (!DisplayDeadline || It->expiresAt_ < DisplayDeadline) DisplayDeadline = It->expiresAt_;
    }
    if (DisplayDeadline) fileRuleDisplayTimer_.start(int(qMax(qint64(1), DisplayDeadline - fileRuleDisplayClock_.elapsed())));
    fileCount_ = Files;
    directoryCount_ = Directories;
    totalSize_ = Size;
    if (Prepared.nameRanks_.size() == vecNode_.size()) nameSortRanks_ = std::move(Prepared.nameRanks_);
    else refreshNameSortRanks();
    // Reset observers query sort roles synchronously. Publish snapshot ranks
    // before endResetModel so descending grid order keeps the worker's order.
    if (UsesIndexedOrder() || appendOrder_) {
        columnSortRanks_.resize(vecNode_.size()); std::iota(columnSortRanks_.begin(), columnSortRanks_.end(), 0);
        if (usesProjectedSortRanks()) notifiedRankSorts_ = columnSorts_;
    }
    endResetModel();
    }
    if (Columns) Columns->finish_(columnView_);
    // Design 6.4: the first batch of rows waiting for slow rule values stays plain for up to 120 ms.
    if (fileColorRules_.HasRules() && hasQueryRuleFields()) { fileRuleGrace_ = true; fileRuleGraceTimer_.start(FileRuleGraceMs); }
    { hc::startup::Span Phase("listing.icons"); refreshDisplayIcons(); }
    { hc::startup::Span Phase("listing.sortRanks"); refreshColumnSortRanks(); }
    RequestDirectorySizes({}, true);
    // A seed the row's values outran was not filed; the background pass styles the row from those values.
    fileRuleCompleteLow_ = fileRuleCompleteNext_ = FirstUnseeded >= 0 ? FirstUnseeded : ParentRows + int(std::min(Styles.size(), std::size_t(Entries.size())));
    fileRuleCompleteBudget_ = FileRuleCompleteRows;
    // A zero timer is a posted event that Windows reads before input; with input pending the
    // completion chain continues on a timer message instead (here and in the chunk handler).
    fileRuleCompleteTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
}

void CFSModel::ApplyDisplaySettings()
{
    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    SetEverythingDisplayInterval(hc::quickfind::Settings::FromJson(General["quickFind"].toObject()).everythingDisplayIntervalMs_);
    bool IconsChanged = false;
    for (const auto* Key : {"iconMode", "specialFolderIcons", "virtualFolderIcons", "explorerDefaultIcons", "iconOverlays"})
        IconsChanged = IconsChanged || displaySettings_[Key] != General[Key];
    displaySettings_ = General;
    if (UsesIndexedOrder() && !loading_ && !needsRankWorker(columnSorts_)) requestPage(0, true);
    refreshNameSortRanks();
    if (IconsChanged) { setProperty("hc.resetIconAppearance", true); refreshDisplayIcons(); }
    refreshColumnSortRanks();
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
        {Qt::DisplayRole, Qt::DecorationRole, CFsModelT::USR_ROLE_HIDDENOPACITY, CFsModelT::USR_ROLE_SORT});
    RequestDirectorySizes({}, true);
}

void CFSModel::ApplyDirectorySizeSettings()
{
    const auto Pending = std::exchange(directorySizePending_, {});
    directorySizeStop_.request_stop(); directorySizeStop_ = std::stop_source{};
    RequestDirectorySizes({}, true);
    QVector<int> Cleared;
    for (auto It = Pending.cbegin(); It != Pending.cend(); ++It)
        if (It->isValid() && !directorySizePending_.contains(It.key()) && !vecNode_[It->row()]->directorySize_)
            Cleared.append(It->row());
    if (!Cleared.isEmpty()) notifyDirectorySizeRows(std::move(Cleared), directorySizePresentation().first, {Qt::DisplayRole});
}

std::pair<QVector<int>, bool> CFSModel::directorySizePresentation() const
{
    QVector<int> Columns;
    QHash<QString, bool> Dependencies;
    const std::function<bool(const QString&)> UsesField = [&](const QString& Field) {
        if (Field == "file.size") return true;
        if (const auto Found = Dependencies.constFind(Field); Found != Dependencies.cend()) return *Found;
        Dependencies.insert(Field, false);
        bool Uses = false;
        if (const auto* Script = hc::columns::FindScript(columnView_.profile_, Field))
            Uses = std::any_of(Script->dependencies_.begin(), Script->dependencies_.end(), UsesField);
        Dependencies.insert(Field, Uses); return Uses;
    };
    const auto UsesSize = [&](const Column& Binding) {
        const auto Fields = Binding.definition_.template_.isEmpty() ? QStringList{Binding.definition_.fieldId_} : Binding.compiled_.dependencies_;
        return std::any_of(Fields.begin(), Fields.end(), UsesField);
    };
    for (int Col = 0; Col < columnView_.VecColumns.size(); ++Col) if (UsesSize(columnView_.VecColumns[Col])) Columns.append(Col);
    bool Sorts = false;
    for (const auto& Sort : columnSorts_) for (const auto& Binding : columnView_.VecColumns)
        if (Binding.definition_.id_ == Sort.columnId_ && (UsesSize(Binding) || UsesField(Binding.definition_.sortField_))) Sorts = true;
    return {Columns, Sorts};
}

void CFSModel::notifyDirectorySizeRows(QVector<int> Rows, const QVector<int>& Columns, const QList<int>& Roles)
{
    if (Rows.isEmpty() || Columns.isEmpty()) return;
    std::sort(Rows.begin(), Rows.end());
    Rows.erase(std::unique(Rows.begin(), Rows.end()), Rows.end());
    for (int At = 0; At < Rows.size();) {
        const int First = Rows[At]; int Last = First; ++At;
        while (At < Rows.size() && Rows[At] == Last + 1) Last = Rows[At++];
        for (const int Col : Columns) emit dataChanged(index(First, Col), index(Last, Col), Roles);
    }
}

void CFSModel::RequestDirectorySizes(const QModelIndexList& Entries, bool Automatic)
{
    using namespace hc::storage;
    const auto Provider = SnapshotProvider();
    if (loading_ || !providerEnabled_ || !Provider) return;
    QVector<int> Indicators;
    // Manual requests share the pending rows and stop token. Resume automatic
    // work after the last manual result, so only automatic work is preempted.
    if (Automatic && !directorySizePending_.isEmpty() && !directorySizePendingAutomatic_) return;
    if (!Automatic && !directorySizePending_.isEmpty() && directorySizePendingAutomatic_) {
        for (const auto& Index : std::as_const(directorySizePending_))
            if (Index.isValid() && !vecNode_[Index.row()]->directorySize_) Indicators.append(Index.row());
        directorySizeStop_.request_stop(); directorySizeStop_ = std::stop_source{}; directorySizePending_.clear();
    }
    const auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject();
    const auto Mode = Options["folderSizeMode"].toString(hc::defaults::DefaultValue("options/folderSizeMode").toString());
    const auto Location = WorkspaceLocation();
    if (Automatic && !hc::folders::Automatic(Mode, Location)) return;
    // 지운 폴더의 크기는 휴지통 기록에 있다. 따로 청할 때만 다시 센다.
    if (Automatic && IsRecycleView()) return;
    const bool UseIndex = !searchResults_ && Options["folderSizeUseEverything"].toBool(hc::defaults::DefaultValue("options/folderSizeUseEverything").toBool())
        && !isNetworkLocation(Location)
        && (Location.kind_ == LocatorKind::Local || Location.kind_ == LocatorKind::Smb);
    const bool IndexOnly = Automatic && Mode == "everything";
    if (IndexOnly && !UseIndex) return;
    std::vector<EntrySnapshot> Targets;
    QVector<int> ClearedSizes;
    QVector<int> RequestedRows;
    RequestedRows.reserve(Entries.size());
    for (const auto& Entry : Entries)
        if (Entry.model() == this && Entry.row() >= 0 && Entry.row() < rowCount()) RequestedRows.append(Entry.row());
    const auto IsNetwork = [this](const Locator& At) { return isNetworkLocation(At); };
    for (int Position = 0; Position < (Entries.isEmpty() ? rowCount() : RequestedRows.size()); ++Position) {
        const int Row = Entries.isEmpty() ? Position : RequestedRows[Position];
        const auto& Item = vecNode_[Row];
        if (!Item->storageEntry_ || Item->Name_ == ".." || !Item->storageEntry_->directory_
            || (Item->Attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (Automatic && Mode != "all" && IsNetwork(Item->storageEntry_->locator_)) continue;
        const auto Key = QString::fromStdString(Serialize(Item->storageEntry_->id_));
        // Automatic passes re-measure only carried-over sizes, and keep showing them meanwhile.
        const bool Refresh = Automatic && (automaticRefresh_ || directorySizeStale_.contains(Key));
        if ((Automatic && Item->directorySize_ && !Refresh) || directorySizePending_.contains(Key)) continue;
        if (Item->directorySize_ && !Refresh) {
            totalSize_ -= *Item->directorySize_; Item->directorySize_.reset(); Item->Size_ = 0;
            createBuiltFsValues(Item, -1);
            ClearedSizes.append(Row);
        } else if (!Item->directorySize_) Indicators.append(Row);
        directorySizePending_.insert(Key, index(Row, 0));
        Targets.push_back(*Item->storageEntry_);
    }
    if (!Targets.empty()) directorySizePendingAutomatic_ = Automatic;
    if (!Indicators.isEmpty() || !ClearedSizes.isEmpty()) {
        const auto Columns = directorySizePresentation().first;
        notifyDirectorySizeRows(std::move(Indicators), Columns, {Qt::DisplayRole});
        if (!ClearedSizes.isEmpty()) {
            notifyDirectorySizeRows(std::move(ClearedSizes), Columns, {Qt::DisplayRole, Qt::ToolTipRole, ColumnStateRole, hc::columns::GroupSizeRole});
            emit DirectorySizesChanged();
        }
    }
    if (Targets.empty()) return;
    // Poll ready results in bounded batches. A fast index can finish thousands
    // of folders at once; per-result queued signals otherwise monopolize input.
    const auto Generation = generation_;
    const auto Token = directorySizeStop_.get_token();
    struct SizeResult { ResourceId id_; Result<std::uint64_t> bytes_; QString indexNote_; };
    const auto Parent = QString::fromStdString(Location.root_);
    const auto Engine = hc::index::SearchEngine();
    auto Future = QtConcurrent::run(DirectorySizePool(), [Targets = std::move(Targets), Provider, Parent, Token, UseIndex, IndexOnly, Automatic, Engine](QPromise<SizeResult>& Promise) {
        OperationContext Context; Context.stopToken_ = Token;
        if (Automatic) { Context.maxEnumerationEntries_ = 1000000; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(2); }
        Result<QMap<QString, quint64>> Indexed = Error{ErrorCategory::Unavailable, "folder-size-index-disabled"};
        QString IndexNote;
        if (UseIndex) {
            const auto Native = Engine == "everything" ? std::nullopt : hc::folders::NativeSizes(Parent, Targets, Context, &IndexNote);
            if (Native) Indexed = *Native;
            else if (Engine != "hcindex") { IndexNote.clear(); Indexed = hc::folders::Indexed(Parent, Context); }
        }
        for (const auto& Entry : Targets) {
            if (Token.stop_requested()) break;
            Result<std::uint64_t> Bytes = Error{ErrorCategory::Unavailable, "folder-size-not-indexed"};
            const auto Name = QString::fromStdString(Entry.name_);
            QString Note;
            try {
                if (Indexed.HasValue() && Indexed.Value().contains(Name)) { Bytes = Indexed.Value()[Name]; Note = IndexNote; }
                else if (!IndexOnly) Bytes = hc::folders::Measure(*Provider, Entry, Context);
                else if (Engine == "hcindex") Note = IndexNote.isEmpty() ? tr("HC 색인기에서 이 폴더의 크기를 확인할 수 없습니다.") : IndexNote;
            } catch (const std::exception&) { Bytes = Error{ErrorCategory::Internal, "folder-size-provider-exception"}; }
            Promise.addResult(SizeResult{Entry.id_, std::move(Bytes), std::move(Note)});
        }
    });
    auto* Apply = new QTimer(this); Apply->setInterval(16);
    connect(Apply, &QTimer::timeout, this, [this, Apply, Future, Next = 0, Generation, Token, Automatic, Deferred = QElapsedTimer{}]() mutable {
        if (Generation != generation_ || Token.stop_requested()) { Apply->stop(); Apply->deleteLater(); return; }
        const int Ready = Future.resultCount();
        // Apply the grace period once while ready results remain queued.
        if (Next < Ready) {
            if (!Deferred.isValid()) Deferred.start();
            if (hc::ui::InputGate::Busy() && Deferred.elapsed() < hc::columns::QueryEngine::MaxDeferMs) return;
        }
        const int End = std::min(Ready, Next + 32);
        if (Next < End) {
            // Profiles and sort rules can change while the worker is running.
            const auto [SizeColumns, SortSizes] = directorySizePresentation();
            QElapsedTimer Budget; Budget.start();
            QVector<int> Changed, FinishedUnknown;
            for (; Next < End; ++Next) {
                const auto Result = Future.resultAt(Next);
                const auto Key = QString::fromStdString(Serialize(Result.id_));
                const auto Index = directorySizePending_.take(Key);
                directorySizeStale_.remove(Key);
                if (!Index.isValid()) continue;
                const int Row = Index.row();
                const auto& Item = vecNode_[Row];
                if (!Item->storageEntry_ || Item->storageEntry_->id_ != Result.id_) continue;
                auto& Hints = Item->storageEntry_->hints_;
                if (!Result.indexNote_.isEmpty()) Hints["hcIndexFolderSizeNote"] = Result.indexNote_.toStdString();
                else Hints.erase("hcIndexFolderSizeNote");
                if (Result.bytes_.HasValue() && Item->directorySize_ != Result.bytes_.Value()) {
                    if (SortSizes && Changed.isEmpty()) emit ColumnValuesChanging();
                    Changed.append(Row);
                    totalSize_ -= Item->directorySize_.value_or(0);
                    Item->directorySize_ = Result.bytes_.Value();
                    totalSize_ += qMin<quint64>(Result.bytes_.Value(), (std::numeric_limits<quint64>::max)() - totalSize_);
                    Item->Size_ = qint64(qMin<quint64>(Result.bytes_.Value(), (std::numeric_limits<qint64>::max)()));
                    for (const int Col : SizeColumns) createBuiltFsValues(Item, Col);
                } else if (!Item->directorySize_) FinishedUnknown.append(Row);
                if (Budget.elapsed() >= 4) { ++Next; break; }
            }
            notifyDirectorySizeRows(std::move(FinishedUnknown), SizeColumns, {Qt::DisplayRole, Qt::ToolTipRole});
            if (!Changed.isEmpty()) {
                notifyDirectorySizeRows(std::move(Changed), SizeColumns, {Qt::DisplayRole, Qt::ToolTipRole, ColumnStateRole, hc::columns::GroupSizeRole});
                if (SortSizes) refreshColumnSortRanks();
                emit DirectorySizesChanged();
                if (SortSizes) emit ColumnValuesChanged();
            }
        }
        if (Next == Future.resultCount()) Deferred.invalidate();
        if (Future.isFinished() && Next == Future.resultCount()) {
            Apply->stop(); Apply->deleteLater();
            if (!Automatic && directorySizePending_.isEmpty() && Generation == generation_ && !Token.stop_requested()) RequestDirectorySizes({}, true);
        }
    });
    Apply->start();
}

namespace {
QVector<int> buildNameRanks(const QVector<QString>& Names, const QVector<int>& Groups, hc::columns::SortTextOptions Options)
{
    hc::startup::Span Trace("listing.nameRanks");
    QCollator Collator; Collator.setCaseSensitivity(Options.case_); Collator.setNumericMode(Options.numeric_);
    const auto Compare = [&](const QString& Left, const QString& Right) -> int {
        if (Options.locale_) return Collator.compare(Left, Right);
        if (!Options.numeric_) return QString::compare(Left, Right, Options.case_);
        const auto Digit = [](QChar Char) { return Char >= QChar('0') && Char <= QChar('9'); };
        qsizetype L = 0, R = 0;
        while (L < Left.size() && R < Right.size()) {
            auto LE = L, RE = R;
            if (Digit(Left[L]) && Digit(Right[R])) {
                while (LE < Left.size() && Digit(Left[LE])) ++LE;
                while (RE < Right.size() && Digit(Right[RE])) ++RE;
                while (L < LE && Left[L] == '0') ++L;
                while (R < RE && Right[R] == '0') ++R;
                if (LE - L != RE - R) return LE - L < RE - R ? -1 : 1;
                const auto Compared = QString::compare(Left.mid(L, LE - L), Right.mid(R, RE - R), Qt::CaseSensitive);
                if (Compared) return Compared;
            } else {
                // Compare one character when only one side begins a number.
                if (Digit(Left[L]) != Digit(Right[R])) { ++LE; ++RE; }
                else {
                    while (LE < Left.size() && !Digit(Left[LE])) ++LE;
                    while (RE < Right.size() && !Digit(Right[RE])) ++RE;
                }
                const auto Compared = QString::compare(Left.mid(L, LE - L), Right.mid(R, RE - R), Options.case_);
                if (Compared) return Compared;
            }
            L = LE; R = RE;
        }
        return L < Left.size() ? 1 : R < Right.size() ? -1 : 0;
    };
    QVector<int> Order(Names.size());
    std::iota(Order.begin(), Order.end(), 0);
    std::stable_sort(Order.begin(), Order.end(), [&](int Left, int Right) {
        if (Groups[Left] != Groups[Right]) return Groups[Left] < Groups[Right];
        return Compare(Names[Left], Names[Right]) < 0;
    });
    QVector<int> Ranks(Order.size());
    for (int Rank = 0; Rank < Order.size(); ++Rank) Ranks[Order[Rank]] = Rank;
    return Ranks;
}
}

void CFSModel::refreshNameSortRanks()
{
    // Search and flat results use their background sort worker's ranks.
    if (searchResults_) { nameSortRanks_.clear(); return; }
    const bool DriveList = hc::ui::IsDriveList(WorkspaceLocation());
    QVector<QString> Names; QVector<int> Groups;
    Names.reserve(vecNode_.size()); Groups.reserve(vecNode_.size());
    for (const auto& Item : vecNode_) {
        Names.append(Item->columnValues_.isEmpty() ? Item->Name_ : Item->columnValues_.front().Raw().toString());
        const auto* Entry = Item->storageEntry_ ? &*Item->storageEntry_ : nullptr;
        int Group = FileNameGroup(Item->Name_, Entry, Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY);
        if (DriveList && Group != 0) Group += 4 * (1 + (Entry ? hc::ui::DriveLetterSortKey(*Entry) : 26));
        Groups.append(Group);
    }
    nameSortRanks_ = buildNameRanks(Names, Groups, sortTextOptions());
}

void CFSModel::SetIconPixels(int Pixels)
{
    Pixels = std::clamp(Pixels, 16, 512);
    if (iconPixels_ == Pixels) return;
    iconPixels_ = Pixels;
    setProperty("hc.resetIconAppearance", true);
    if (!vecNode_.isEmpty()) refreshDisplayIcons();
}

void CFSModel::refreshDisplayIcons(int First)
{
    if (property("hc.explicitIconRefresh").toBool()) {
        setProperty("hc.explicitIconRefresh", false); setProperty("hc.revalidateIconsOnce", true);
    }
    auto& Icons = hc::icons::FileIconService::Instance();
    const auto Mode = displaySettings_["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString());
    const bool ResetAppearance = property("hc.resetIconAppearance").toBool(); setProperty("hc.resetIconAppearance", false);
    if (!First) { ++iconGeneration_; iconVisibleRows_.clear(); }
    if (Mode == "none") {
        forceIconRefresh_ = false;
        Icons.BeginRequests(this);
        for (int Row = First; Row < vecNode_.size(); ++Row) vecNode_[Row]->Icon = {};
        return;
    }
    const bool Explorer = displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool());
    const auto Folder = Icons.DefaultIcon(true, iconPixels_, Explorer, this);
    const auto File = Icons.DefaultIcon(false, iconPixels_, Explorer, this);
    for (int Row = First; Row < vecNode_.size(); ++Row) {
        auto& Item = vecNode_[Row];
        if (ResetAppearance || Item->Icon.isNull()) Item->Icon = Item->Name_ == ".." ? QPixmap{} : Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ? Folder : File;
    }
    if (std::exchange(forceIconRefresh_, false) && forceIconLocation_ == GetCurrentPathWithRoot()) invalidateDisplayIcons(true);
    // A view supplies the sorted/filtered range on the next event loop. A model
    // used without a view retains a small initial range for diagnostics/tests.
    if (!iconViewportBound_) for (int Row = First; Row < std::min<int>(vecNode_.size(), First + 256); ++Row) iconVisibleRows_.append(Row);
    if (!iconApplyTimer_.isActive()) iconApplyTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
}

void CFSModel::SetIconViewport(const QModelIndexList& Entries, bool Enabled)
{
    iconViewportBound_ = true; iconViewportEnabled_ = Enabled;
    QSet<int> Wanted; QVector<int> Rows;
    for (const auto& Index : Entries) if (Enabled && Index.model() == this && Index.row() >= 0 && Index.row() < vecNode_.size() && !Wanted.contains(Index.row())) {
        Wanted.insert(Index.row()); Rows.append(Index.row());
    }
    auto& Icons = hc::icons::FileIconService::Instance();
    const bool Show = displaySettings_["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString()) != "none";
    for (const int Row : iconVisibleRows_) if (Row >= 0 && Row < vecNode_.size() && !Wanted.contains(Row)) {
        auto& Item = vecNode_[Row];
        Item->Icon = Show && Item->Name_ != ".." ? Icons.DefaultIcon(Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY, iconPixels_, displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool())) : QPixmap{};
    }
    iconVisibleRows_ = std::move(Rows);
    if (!Enabled) { Icons.BeginRequests(this); return; }
    if (!iconApplyTimer_.isActive()) iconApplyTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
}

void CFSModel::applyRequestedIcons()
{
    using namespace hc::icons;
    auto& Icons = FileIconService::Instance(); Icons.BeginRequests(this);
    auto& Pictures = hc::wfx::Pictures::Shared(); Pictures.Begin(this);
    QHash<qint64, QPixmap> PluginIcons;
    const auto Finish = qScopeGuard([&] { Pictures.End(this); pluginIcons_ = std::move(PluginIcons); });
    const auto RefreshSettings = hc::refresh::Settings::FromJson(displaySettings_["refresh"].toObject());
    Icons.SetAutomaticRefresh(this, !RefreshSettings.Excludes(GetCurrentPathWithRoot())
        && (!RefreshSettings.pauseInBackground || qGuiApp->applicationState() == Qt::ApplicationActive));
    if (!iconViewportEnabled_ || displaySettings_["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString()) == "none") return;
    const bool Explorer = displaySettings_["explorerDefaultIcons"].toBool(hc::defaults::DefaultValue("general/explorerDefaultIcons").toBool());
    const auto Folder = Icons.DefaultIcon(true, iconPixels_, Explorer, this), File = Icons.DefaultIcon(false, iconPixels_, Explorer, this);
    const auto LegacyBase = LegacyIconBase(this);
    const bool Explicit = property("hc.revalidateIconsOnce").toBool();
    QVector<int> Changed;
    for (const int Row : iconVisibleRows_) {
        if (Row < 0 || Row >= vecNode_.size()) continue;
        auto& Item = vecNode_[Row]; if (Item->Name_ == "..") continue;
        const auto Queries = IconQueries(Item, displaySettings_, iconPixels_, LegacyBase);
        auto Pixmap = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY ? Folder : File;
        if (Queries.base_.kind_ == Kind::Associated || Queries.base_.kind_ == Kind::Item) {
            const auto Value = Icons.Read(Queries.base_, this, Explicit);
            if (!Value.pixmap_.isNull()) Pixmap = Value.pixmap_;
        }
        if (Item->storageEntry_ && hc::wfx::IsWfx(Item->storageEntry_->locator_))
            if (const auto Own = Pictures.Icon(Item->storageEntry_->locator_, iconPixels_ < 32, this); !Own.isNull()) {
                // 같은 그림이면 같은 QPixmap을 써서 바뀌지 않은 행을 다시 그리지 않는다. 화면을 벗어난 그림은 버린다.
                auto Shown = pluginIcons_.value(Own.cacheKey());
                if (Shown.size() != Pixmap.size() || Shown.devicePixelRatio() != Pixmap.devicePixelRatio()) {
                    Shown = QPixmap::fromImage(Own.scaled(Pixmap.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
                    Shown.setDevicePixelRatio(Pixmap.devicePixelRatio());
                }
                Pixmap = Shown;
                PluginIcons.insert(Own.cacheKey(), Shown);
            }
        if (Queries.overlayEnabled_) Pixmap = Icons.Compose(Pixmap, Icons.Read(Queries.overlay_, this, Explicit));
        if (Item->Icon.cacheKey() != Pixmap.cacheKey()) { Item->Icon = Pixmap; Changed.append(Row); }
    }
    std::sort(Changed.begin(), Changed.end());
    if (!iconVisibleRows_.isEmpty()) setProperty("hc.revalidateIconsOnce", false);
    for (int At = 0; At < Changed.size();) {
        const int First = Changed[At]; int Last = First; ++At;
        while (At < Changed.size() && Changed[At] == Last + 1) Last = Changed[At++];
        emit dataChanged(index(First, 0), index(Last, 0), {Qt::DecorationRole});
    }
}

void CFSModel::invalidateDisplayIcons(bool All, int SettleMs)
{
    if (displaySettings_["iconMode"].toString(hc::defaults::DefaultValue("general/iconMode").toString()) == "none") return;
    QSet<QString> Keys, Paths;
    const auto LegacyBase = LegacyIconBase(this);
    const auto Add = [&](int Row) {
        if (Row < 0 || Row >= vecNode_.size() || vecNode_[Row]->Name_ == "..") return;
        const auto Queries = IconQueries(vecNode_[Row], displaySettings_, iconPixels_, LegacyBase);
        if (All || Queries.base_.kind_ == hc::icons::Kind::Item) Keys.insert(Queries.base_.Key());
        if (Queries.overlayEnabled_) Keys.insert(Queries.overlay_.Key());
        if (!Queries.overlay_.path_.isEmpty()) Paths.insert(Queries.overlay_.path_);
    };
    if (All) for (int Row = 0; Row < vecNode_.size(); ++Row) Add(Row);
    else for (int Row : iconVisibleRows_) Add(Row);
    auto& Icons = hc::icons::FileIconService::Instance(); Icons.Invalidate(Keys, SettleMs); Icons.InvalidatePaths(Paths, SettleMs);
}

void CFSModel::ForceRefresh()
{
    forceIconRefresh_ = true; forceIconLocation_ = GetCurrentPathWithRoot(); Refresh();
}

hc::settings::FileRuleInput CFSModel::fileRuleInput(const nsHC::TySpFileSource& Item) const
{
    // Every cache key is derived here so the seeded, queued and re-validated
    // forms of one row never diverge. Size conditions skip folders, so a folder
    // keeps its key when its measured size arrives instead of turning plain.
    const bool Folder = (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) != 0;
    hc::settings::FileRuleInput Input{Item->Name_, Item->Attributes_, Folder ? 0 : quint64(qMax<qint64>(0, Item->Size_)), colorScheme_.IsDarkMode};
    if (Item->Modified_.isValid()) Input.modifiedUtcMs_ = hc::settings::FileColorRules::MetadataTime(Item->Modified_.toMSecsSinceEpoch());
    if (Item->Reserved0_) Input.reparseTag_ = Item->Reserved0_;
    // Field values join the key (FileRuleKey::fields_): an arrival re-keys the row instead of
    // invalidating anything. Reading here never queues a query.
    if (const auto& Fields = fileColorRules_.RequiredFields(); !Fields.isEmpty() && Item->Name_ != "..") {
        Input.fields_.reserve(Fields.size());
        for (const auto& Field : Fields) Input.fields_.append(ruleFieldValue(Item, Field));
    }
    return Input;
}

bool CFSModel::isNetworkLocation(const hc::storage::Locator& At) const
{
    using hc::storage::LocatorKind;
    if (At.kind_ != LocatorKind::Local) return hc::folders::IsNetwork(At);
    auto Root = QDir::toNativeSeparators(QString::fromStdString(At.root_));
    if (Root.startsWith("\\\\?\\")) Root = Root.mid(4);
    if (Root.startsWith("\\\\") || Root.startsWith("UNC\\", Qt::CaseInsensitive)) return true;
    Root = Root.left(3).toUpper();
    if (const auto Found = networkRoots_.constFind(Root); Found != networkRoots_.cend()) return *Found;
    // Drive type is shared by its children; do not call Windows for every row.
    const bool Network = hc::folders::IsNetwork(At); networkRoots_.insert(Root, Network); return Network;
}

namespace {
    hc::columns::ValueRevision columnRevision(const nsHC::TySpFileSource& Item)
    {
        if (Item->storageEntry_) return {quint64(Item->storageEntry_->size_), Item->storageEntry_->modifiedUtcMs_};
        return {quint64(Item->Size_), Item->Modified_.toMSecsSinceEpoch()};
    }
}

bool CFSModel::ruleFieldAllowed(const nsHC::TySpFileSource& Item, const QString& Field) const
{
    // Design 6.6: settings → file panel decides how far field conditions reach on network locations.
    const auto Mode = displaySettings_["filePanel"].toObject()["networkFieldConditions"]
        .toString(hc::defaults::DefaultValue("general/filePanel/networkFieldConditions").toString());
    return hc::columns::NetworkFieldAllowed(Mode, Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_), Field);
}

bool CFSModel::KnownEmptyField(quint32 Attributes, const QString& Field, bool Search)
{
    // Folders carry no payload, version resource, image header or Mark of the Web. An entry without
    // reparse data has no link target; the query would read the same attribute and answer Empty.
    // Search results keep the link query because their attributes come from the index.
    if ((Attributes & FILE_ATTRIBUTE_DIRECTORY) && !hc::columns::QueriesFolders(Field)) return true;
    return !Search && hc::columns::QueryFamily(Field) == "link" && !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

hc::columns::CellValue CFSModel::ruleFieldValue(const nsHC::TySpFileSource& Item, const QString& Field) const
{
    using namespace hc::columns;
    // List values cost nothing extra; only queried families wait.
    if (QueryFamily(Field).isEmpty()) return readField(Item, Field, false, false);
    const auto Path = queryPath(Item);
    if (Path.isEmpty()) return CellValue::Missing(ValueState::Unsupported, "rule-field-location");
    // Seeds, requests and revalidation take the same decision, so a decided row never waits.
    if (KnownEmptyField(Item->Attributes_, Field, searchResults_)) return CellValue::Missing(ValueState::Empty);
    if (!ruleFieldAllowed(Item, Field)) return CellValue::Missing(ValueState::Unsupported, "network-field-conditions");
    if (const auto Found = ruleFields_.constFind(Path); Found != ruleFields_.cend())
        if (const auto Value = Found->constFind(Field); Value != Found->cend()) return *Value;
    // The same field shown as a column may already be cached.
    const auto Cached = columnQueries_->Read(Path, Field, false, false, false, columnRevision(Item));
    if (Cached.State() == ValueState::Pending || Cached.State() == ValueState::OnDemand) return CellValue::Missing(ValueState::Pending);
    ruleFields_[Path][Field] = Cached; return Cached;
}

void CFSModel::requestRuleFields(const nsHC::TySpFileSource& Item, quint64 Slots, bool Urgent) const
{
    using namespace hc::columns;
    const auto& Fields = fileColorRules_.RequiredFields();
    const auto Path = queryPath(Item); if (Path.isEmpty() || !Slots) return;
    // Rows ahead of the viewport wait behind drawn rows and stop at the in-flight bound (design 6.3).
    if (!Urgent && ruleFieldRequests_.size() >= FileRuleAheadRequests) return;
    for (int Slot = 0; Slot < Fields.size() && Slot < 64; ++Slot) {
        if (!(Slots & (quint64(1) << Slot)) || QueryFamily(Fields[Slot]).isEmpty()) continue;
        if (KnownEmptyField(Item->Attributes_, Fields[Slot], searchResults_)) continue;
        if (columnQueries_->Read(Path, Fields[Slot], true, Urgent, Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_), columnRevision(Item)).State() == ValueState::Pending)
            ruleFieldRequests_.insert(Path + QChar(0) + QueryFamily(Fields[Slot]));
    }
    if (!ruleStatusQueued_ && !ruleFieldRequests_.isEmpty()) {
        ruleStatusQueued_ = true;
        auto* Self = const_cast<CFSModel*>(this);
        QTimer::singleShot(0, Self, [Self] { Self->ruleStatusQueued_ = false; Self->refreshColumnStatus(); });
    }
}

void CFSModel::refreshColumnStatus()
{
    if (sortStopped_ || SortCollecting() || !networkSkipped_.isEmpty()) {
        const int Total = sortSubmitted_;
        const bool Partial = sortStopped_ || !SortCollecting();
        auto Text = (Partial ? tr("정렬 값 일부만 반영 (%1 / %2)") : tr("정렬 값 모으는 중 %1 / %2"))
            .arg(QLocale().toString(collector_.Count() - collector_.Remaining() - networkSkipped_.size()), QLocale().toString(Total));
        if (!networkSkipped_.isEmpty()) Text += tr(" · 네트워크 위치");
        emit ColumnQueryStatus(Text);
        return;
    }
    const int Rules = int(ruleFieldRequests_.size());
    emit ColumnQueryStatus(Rules ? tr("색상 조건 확인 중 · 남은 항목 %1개").arg(Rules)
        : columnQueries_->Pending() ? tr("컬럼 조회 중… %1건").arg(columnQueries_->Pending())
        : requestOnlyValues_ ? tr("요청형 값이 있습니다. 다시 조회를 누르면 계산합니다.") : QString{});
}

void CFSModel::ShareRuleFieldValues(const QString& Path, const hc::columns::FieldValues& Values)
{
    using hc::columns::ValueState;
    if (Path.isEmpty()) return;
    bool Changed = false;
    for (auto It = Values.cbegin(); It != Values.cend(); ++It) {
        if (It->State() == ValueState::Pending || It->State() == ValueState::OnDemand) continue;
        auto& Stored = ruleFields_[Path]; const auto Old = Stored.constFind(It.key());
        Changed |= Old == Stored.cend() || Old->State() != It->State() || Old->Value() != It->Value(); Stored[It.key()] = *It;
    }
    // One repaint request per burst: a selection scan shares values for many rows at once.
    if (Changed) ruleRecolorPaths_.insert(Path);
    if (Changed && !ruleRecolorQueued_) {
        ruleRecolorQueued_ = true;
        QTimer::singleShot(50, this, [this] {
            ruleRecolorQueued_ = false;
            const auto Paths = std::exchange(ruleRecolorPaths_, {});
            if (!columnCount()) return;
            int First = -1;
            for (int Row = 0; Row <= rowCount(); ++Row) {
                const bool Affected = Row < rowCount() && Paths.contains(queryPath(vecNode_[Row]));
                if (Affected && First < 0) First = Row;
                if (!Affected && First >= 0) {
                    emit dataChanged(index(First, 0), index(Row - 1, columnCount() - 1),
                        {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole});
                    First = -1;
                }
            }
        });
    }
}

void CFSModel::clearRuleFields()
{
    ruleFields_.clear(); ruleFieldRequests_.clear(); networkRoots_.clear(); ruleFieldsStale_.clear(); ruleRecolorPaths_.clear();
}

void CFSModel::revalidateRuleFields(const nsHC::TySpFileSource& Item) const
{
    const auto Path = queryPath(Item); if (!ruleFieldsStale_.remove(Path)) return;
    // Normal priority and no status line: the row already shows its carried colour.
    // The shared value cache outlives listings and checks only size and time, so it would answer with
    // the value being re-checked: each family is dropped once, then read again.
    QSet<QString> Dropped;
    for (const auto& Field : fileColorRules_.RequiredFields()) {
        const auto Family = hc::columns::QueryFamily(Field);
        if (Family.isEmpty() || KnownEmptyField(Item->Attributes_, Field, searchResults_) || !ruleFieldAllowed(Item, Field)) continue;
        if (!Dropped.contains(Family)) { Dropped.insert(Family); columnQueries_->InvalidateFamily(Path, Family); }
        columnQueries_->Read(Path, Field, true, false, Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_), columnRevision(Item));
    }
}

bool CFSModel::hasQueryRuleFields() const
{
    for (const auto& Field : fileColorRules_.RequiredFields())
        if (!hc::columns::QueryFamily(Field).isEmpty()) return true;
    return false;
}

void CFSModel::prefetchRuleFields(int Row, const hc::settings::FileRuleResult& Style) const
{
    if (Style.pending_ && fileRuleAheadRows_.contains(Row) && Row >= 0 && Row < vecNode_.size())
        requestRuleFields(vecNode_[Row], Style.neededSlots_, false);
}

void CFSModel::endFileRuleGrace()
{
    if (!std::exchange(fileRuleGrace_, false)) return;
    // Rows still waiting now show their pending indicator; proven properties stay visible.
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
        {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole});
}

hc::settings::FileRuleResult CFSModel::fileRuleStyle(int Row, bool Drawn) const
{
    const auto& Item = vecNode_[Row];
    if (Item->Name_ == ".." || !fileColorRules_.HasRules()) return {};
    if (Drawn && !ruleFieldsStale_.isEmpty()) revalidateRuleFields(Item);
    auto Input = fileRuleInput(Item);
    const auto Key = hc::settings::FileRuleKey::From(Input);
    if (auto* Cached = fileColorCache_.object(Key)) {
        if (!Cached->style_.validUntilUtcMs_ || Input.referenceUtcMs_ < *Cached->style_.validUntilUtcMs_) {
            const auto* Previous = Drawn ? displayedFileRules_.object(Row) : nullptr;
            const bool Retain = Cached->style_.pending_ && Previous && Previous->item_ == Item
                && !Previous->style_.pending_ && Previous->expiresAt_ > fileRuleDisplayClock_.elapsed();
            if (Drawn && !Retain) {
                if (auto* Previous = displayedFileRules_.object(Row)) *Previous = {Item, Cached->style_};
                else displayedFileRules_.insert(Row, new DisplayedFileRule{Item, Cached->style_});
            }
            if (Cached->style_.validUntilUtcMs_) scheduleFileRuleExpiry(*Cached->style_.validUntilUtcMs_);
            // Design 6.3: a drawn row asks for its slow values first in line; rows ahead of the
            // viewport ask behind them.
            if (Cached->style_.pending_) {
                if (const bool Ahead = fileRuleAheadRows_.contains(Row); Drawn || Ahead) requestRuleFields(Item, Cached->style_.neededSlots_, !Ahead);
                if (Retain) return Previous->style_.ForDisplay(false);
                // Defer only the pending indicator; never discard already proven properties.
                if (fileRuleGrace_) return Cached->style_.ForDisplay(false);
            }
            return Cached->style_.ForDisplay();
        }
        fileColorCache_.remove(Key);
    }
    requestFileRuleCompletion(Row);
    if (fileRulePending_.size() < 256 && !fileRulePending_.contains(Key)) {
        fileRulePending_.insert(Key); fileRuleQueue_.append({Key, std::move(Input), Row, Item});
        if (!fileRulePump_.isActive()) fileRulePump_.start(hc::ui::InputGate::Busy() ? 16 : 0);
    } else if (!fileRulePending_.contains(Key)) {
        fileRuleDeferredRows_.insert(Row);
    }
    if (Drawn) if (const auto* Previous = displayedFileRules_.object(Row); Previous && Previous->item_ == Item
        && (!Previous->expiresAt_ || Previous->expiresAt_ > fileRuleDisplayClock_.elapsed()))
        return Previous->style_.ForDisplay(!fileRuleGrace_);
    // The row's values are known, only its style is not: no pending marker.
    if (const auto Seed = unfiledSeeds_.constFind(Row); Seed != unfiledSeeds_.cend() && Seed->item_ == Item) return Seed->style_.ForDisplay(false);
    return {};
}

void CFSModel::SetFileColorViewport(const QModelIndexList& Rows, bool Active, const QModelIndexList& Ahead)
{
    fileRuleActiveViewport_ = Active;
    fileRuleVisibleRows_.clear(); fileRuleAheadRows_.clear();
    for (const auto& Index : Rows)
        if (Index.model() == this && Index.row() >= 0 && Index.row() < rowCount()) fileRuleVisibleRows_.insert(Index.row());
    // Rows ahead whose style is already known to wait for slow values ask for them now; the rest ask
    // when the background pass or the pump reports them pending.
    if (fileColorRules_.HasRules() && hasQueryRuleFields()) {
        for (const auto& Index : Ahead)
            if (Index.model() == this && Index.row() >= 0 && Index.row() < rowCount() && !fileRuleVisibleRows_.contains(Index.row()))
                fileRuleAheadRows_.insert(Index.row());
        for (const int Row : std::as_const(fileRuleAheadRows_)) {
            if (ruleFieldRequests_.size() >= FileRuleAheadRequests) break;
            const auto& Item = vecNode_[Row]; if (Item->Name_ == "..") continue;
            const auto Input = fileRuleInput(Item);
            if (const auto* Cached = fileColorCache_.object(hc::settings::FileRuleKey::From(Input));
                Cached && (!Cached->style_.validUntilUtcMs_ || Input.referenceUtcMs_ < *Cached->style_.validUntilUtcMs_))
                prefetchRuleFields(Row, Cached->style_);
        }
    }
    // Make room for the current viewport without canceling a running batch.
    // Evicted queued rows remain deferred and retain any existing cache entry.
    for (qsizetype At = fileRuleQueue_.size(); At-- > 0; ) {
        if (fileRuleVisibleRows_.contains(fileRuleQueue_[At].row_)) continue;
        auto Job = fileRuleQueue_.takeAt(At);
        fileRulePending_.remove(Job.key_); fileRuleDeferredRows_.insert(Job.row_);
    }
    for (const auto& Index : Rows)
        if (fileRuleVisibleRows_.contains(Index.row())) fileRuleStyle(Index.row());
    std::stable_partition(fileRuleQueue_.begin(), fileRuleQueue_.end(), [this](const auto& Job) { return fileRuleVisibleRows_.contains(Job.row_); });
}

void CFSModel::resetFileRules()
{
    // Listing changes drop queued work only. Cached styles are keyed by file
    // metadata, so a refresh or a revisited folder paints from them at once;
    // rule and palette changes clear the cache in SetColorScheme.
    fileRuleStop_.request_stop(); fileRuleStop_ = std::stop_source{}; ++fileRuleEpoch_;
    fileRuleQueue_.clear(); fileRulePending_.clear(); fileRuleDeferredRows_.clear(); fileRulePump_.stop();
    displayedFileRules_.clear(); fileRuleDisplayTimer_.stop(); unfiledSeeds_.clear();
    fileRuleFirstBatch_ = true; fileRuleVisibleRows_.clear(); fileRuleAheadRows_.clear();
    fileRuleGraceTimer_.stop(); fileRuleGrace_ = false;
    // An in-flight completion chunk reports to the old epoch and is dropped.
    fileRuleCompleteTimer_.stop(); fileRuleCompleteLow_ = fileRuleCompleteNext_ = 0; fileRuleCompleteBudget_ = 0;
}

void CFSModel::requestFileRuleCompletion(int Row) const
{
    // The view outran the background pass or returned to rows the cache let
    // go: restart the pass at the row being painted so the following pages
    // are styled before they are reached.
    const bool Covered = Row >= fileRuleCompleteLow_ && Row < fileRuleCompleteNext_;
    const bool Upcoming = Row >= fileRuleCompleteNext_ && Row < fileRuleCompleteNext_ + int(FileRuleSeedRows) && (fileRuleCompleting_ || fileRuleCompleteTimer_.isActive());
    if (Covered || Upcoming) return;
    fileRuleCompleteLow_ = fileRuleCompleteNext_ = Row; fileRuleCompleteBudget_ = qMax(fileRuleCompleteBudget_, int(FileRuleSeedRows));
    if (!fileRuleCompleting_ && !fileRuleCompleteTimer_.isActive()) fileRuleCompleteTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
}

void CFSModel::completeFileRuleStyles()
{
    if (fileRuleCompleting_ || !fileColorRules_.HasRules()) return;
    const int Count = rowCount();
    if (fileRuleCompleteBudget_ <= 0 || fileRuleCompleteNext_ < 0 || fileRuleCompleteNext_ >= Count) return;
    // Inputs are gathered here because row metadata belongs to the GUI thread;
    // the worker sees immutable copies only.
    // Keep input collection and cache publication bounded independently of
    // the worker seed budget. Yield to paint/input between completion chunks.
    const int First = fileRuleCompleteNext_, Last = std::min<int>(Count, First + 256);
    hc::startup::Span Trace("colors.collect");
    QList<hc::settings::FileRuleInput> Inputs; Inputs.reserve(Last - First);
    for (int Row = First; Row < Last; ++Row) Inputs.append(fileRuleInput(vecNode_[Row]));
    fileRuleCompleteNext_ = Last; fileRuleCompleteBudget_ -= Last - First; fileRuleCompleting_ = true;
    const auto Epoch = fileRuleEpoch_; const auto Token = fileRuleStop_.get_token(); const auto Rules = fileColorRules_;
    using Chunk = QList<hc::settings::FileRuleResult>;
    auto* Watcher = new QFutureWatcher<Chunk>(this);
    connect(Watcher, &QFutureWatcher<Chunk>::finished, this, [this, Watcher, Epoch, Inputs, First] {
        auto Results = Watcher->future().takeResult(); Watcher->deleteLater(); fileRuleCompleting_ = false;
        if (Epoch == fileRuleEpoch_) {
            // Rows already on screen were queued by the pump and repaint from
            // there; rows not yet painted need no signal. Pending rows ahead of
            // the viewport ask for their slow values now (design 6.3).
            for (qsizetype I = 0; I < Results.size(); ++I) {
                if (Results[I].validUntilUtcMs_) scheduleFileRuleExpiry(*Results[I].validUntilUtcMs_);
                prefetchRuleFields(First + int(I), Results[I]);
                fileColorCache_.insert(hc::settings::FileRuleKey::From(Inputs[I]), new CachedFileRule{std::move(Results[I])});
            }
        }
        if (fileRuleCompleteBudget_ > 0 && fileRuleCompleteNext_ < rowCount()) fileRuleCompleteTimer_.start(hc::ui::InputGate::Busy() ? 16 : 0);
    });
    Watcher->setFuture(QtConcurrent::run([Rules, Inputs, Token, Context = fileRuleCompleteContext_] {
        Chunk Results; Results.reserve(Inputs.size());
        const auto Reference = QDateTime::currentMSecsSinceEpoch();
        for (auto Input : Inputs) {
            if (Token.stop_requested()) break;
            Input.referenceUtcMs_ = Reference; Results.append(Rules.EvaluateStyle(Input, Context.get()));
        }
        return Results;
    }));
}

void CFSModel::pumpFileRules()
{
    if (fileRuleRunning_ || fileRuleQueue_.isEmpty()) return;
    QList<FileRuleJob> Jobs;
    // The first batch after a listing covers every row the view asked for, so
    // unseeded rows change color in one repaint instead of a top-down wave.
    const int Limit = std::exchange(fileRuleFirstBatch_, false) ? 256 : 64;
    const bool Visible = fileRuleVisibleRows_.contains(fileRuleQueue_.front().row_);
    while (!fileRuleQueue_.isEmpty() && Jobs.size() < Limit) {
        if (fileRuleVisibleRows_.contains(fileRuleQueue_.front().row_) != Visible) break;
        Jobs.append(fileRuleQueue_.takeFirst());
    }
    const int Priority = Visible ? (fileRuleActiveViewport_ ? 3 : 2) : (fileRuleActiveViewport_ ? 1 : 0);
    fileRuleRunning_ = true;
    const auto Epoch = fileRuleEpoch_; const auto Token = fileRuleStop_.get_token();
    using Batch = QList<QPair<FileRuleJob, hc::settings::FileRuleResult>>;
    auto* Watcher = new QFutureWatcher<Batch>(this);
    connect(Watcher, &QFutureWatcher<Batch>::finished, this, [this, Watcher, Epoch] {
        auto Results = Watcher->future().takeResult(); Watcher->deleteLater(); fileRuleRunning_ = false;
        if (Epoch == fileRuleEpoch_) {
            QList<int> Rows;
            for (auto& Result : Results) {
                auto& Job = Result.first; fileRulePending_.remove(Job.key_);
                const int Row = Job.row_ >= 0 && Job.row_ < vecNode_.size() && vecNode_[Job.row_] == Job.item_ ? Job.row_ : vecNode_.indexOf(Job.item_);
                if (Row < 0) continue;
                if (hc::settings::FileRuleKey::From(fileRuleInput(vecNode_[Row])) != Job.key_) { fileRuleDeferredRows_.insert(Row); continue; }
                if (Result.second.validUntilUtcMs_) scheduleFileRuleExpiry(*Result.second.validUntilUtcMs_);
                prefetchRuleFields(Row, Result.second);
                fileColorCache_.insert(Job.key_, new CachedFileRule{std::move(Result.second)}); Rows.append(Row);
            }
            std::sort(Rows.begin(), Rows.end());
            for (int At = 0; At < Rows.size();) {
                const int First = Rows[At]; int Last = First; ++At;
                while (At < Rows.size() && Rows[At] <= Last + 1) Last = std::max(Last, Rows[At++]);
                if (First >= 0 && Last < rowCount() && columnCount()) emit dataChanged(index(First, 0), index(Last, columnCount() - 1),
                    {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole});
            }
        }
        // A full in-flight batch may have deferred newly visible rows.
        // Admit those first when slots become available.
        for (const int Row : fileRuleVisibleRows_) {
            if (fileRulePending_.size() >= 256) break;
            if (fileRuleDeferredRows_.remove(Row) && Row >= 0 && Row < rowCount()) fileRuleStyle(Row);
        }
        while (!fileRuleDeferredRows_.isEmpty() && fileRulePending_.size() < 256) {
            const int Row = *fileRuleDeferredRows_.begin(); fileRuleDeferredRows_.remove(Row);
            if (Row >= 0 && Row < rowCount()) fileRuleStyle(Row, fileRuleVisibleRows_.contains(Row));
        }
        std::stable_partition(fileRuleQueue_.begin(), fileRuleQueue_.end(), [this](const auto& Job) { return fileRuleVisibleRows_.contains(Job.row_); });
        if (!fileRuleQueue_.isEmpty()) fileRulePump_.start(16);
    });
    const auto Rules = fileColorRules_;
    Watcher->setFuture(QtConcurrent::task([Rules, Jobs = std::move(Jobs), Token, Context = fileRuleContext_] {
        Batch Results;
        for (const auto& Job : Jobs) {
            if (Token.stop_requested()) break;
            auto Input = Job.input_; Input.referenceUtcMs_ = QDateTime::currentMSecsSinceEpoch();
            Results.append({Job, Rules.EvaluateStyle(Input, Context.get())});
        }
        return Results;
    }).onThreadPool(*FileRulePool()).withPriority(Priority).spawn());
}

void CFSModel::SetColorScheme(const TyColorScheme& Scheme)
{
    resetFileRules();
    CFsModelT::SetColorScheme(Scheme);
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
        {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileEffectsRole});
}

QString CFSModel::retrieveRootWithPath() const
{
    const auto RootCount = GetRootCount();

    if( RootCount == 1 )
    {
        const auto Root = GetRoot();
        return Root->GetRoot() + GetCurrentPath();
    }

    return GetCurrentPath();
}

void CFSModel::createBuiltFsValues( QVector<nsHC::TySpFileSource>& Items )
{
    // Display/Edit roles evaluate and format the requested cell directly.
    // Only the first raw column is consumed by the name-sort fallback;
    // eagerly formatting every cell here duplicates invisible UI work.
    for (const auto& Item : Items) createBuiltFsValues(Item, 0);
}

void CFSModel::createBuiltFsValues(const nsHC::TySpFileSource& Item, int Column)
{
    if (!Item || Column > 0) return;
    Item->VecContent.clear(); Item->columnValues_.clear();
    if (!columnView_.VecColumns.isEmpty() && (!hasPlainNameColumn(columnView_) || (Item->Flags_ & nsHC::CFileSourceT::FS_FLAG_DRIVE)))
        Item->columnValues_.append(evaluateColumn(Item, columnView_.VecColumns.front(), false));
}

//DWORD FSModel::Rename( const QModelIndex& Index, const QString& NewName )
//{
//    const auto& Old = GetFileFullPath( Index ).toStdWString();
//    const auto& New = GetFileFullPath( NewName ).toStdWString();
//
//    const auto Ret = MoveFileExW( Old.c_str(), New.c_str(), 0 );
//    return Ret != FALSE ? ERROR_SUCCESS : GetLastError();
//}
//

////////////////////////////////////////////////////////////////////////////////

void CFSProxyModel::SetHiddenSystem( bool IsShow )
{
    IsShowHiddenSystem_ = IsShow;
    if (auto* Model = qobject_cast<CFSModel*>(sourceModel())) Model->SetPageFilter(search_, IsShowHiddenSystem_, searchMatch_);
    
    invalidateFilter();
}

void CFSProxyModel::SetSearch(const QString& Query, const QString& Match)
{
    search_ = Query.left(4096); searchMatch_ = Match;
    // Snapshot the Ctrl+F option before dispatching page filters to worker threads.
    if (Match.isEmpty() && hc::quickfind::HasInitials(search_)) {
        const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
        if (hc::quickfind::Settings::FromJson(General["quickFind"].toObject()).everythingKorean_)
            searchMatch_ = "korean:fields";
    }
    if (auto* Model = qobject_cast<CFSModel*>(sourceModel())) Model->SetPageFilter(search_, IsShowHiddenSystem_, searchMatch_);
    invalidateFilter();
}

void CFSProxyModel::setSourceModel(QAbstractItemModel* Source)
{
    if (auto* Previous = qobject_cast<CFSModel*>(sourceModel())) disconnect(Previous, &CFSModel::FlatTreeChanged, this, nullptr);
    QSortFilterProxyModel::setSourceModel(Source);
    if (auto* Model = qobject_cast<CFSModel*>(Source)) {
        Model->SetPageFilter(search_, IsShowHiddenSystem_, searchMatch_);
        // 평면 트리의 접기 · 펼치기는 행을 숨기는 필터 변경이다.
        connect(Model, &CFSModel::FlatTreeChanged, this, [this] { invalidateRowsFilter(); });
    }
}

bool CFSProxyModel::GetHiddenSystem() const
{
    return IsShowHiddenSystem_;
}

bool CFSProxyModel::filterAcceptsRow( int source_row, const QModelIndex& source_parent ) const
{
    QModelIndex Index = sourceModel()->index( source_row, 0, source_parent );

    if( Index.isValid() && !source_parent.isValid() )
    {
        if (const auto Model = qobject_cast<const CFSModel*>(sourceModel()); Model && Model->UsesIndexedOrder()) return true;
        if (const auto Model = qobject_cast<const CFSModel*>(sourceModel()); Model && Model->FlatTreeHidden(source_row)) return false;
        const auto Attr = Index.data( CFSModel::USR_ROLE_ATTRIBUTE ).toUInt();
        if (!IsShowHiddenSystem_ && (FlagOn(Attr, FILE_ATTRIBUTE_HIDDEN) || FlagOn(Attr, FILE_ATTRIBUTE_SYSTEM))) return false;
        const auto Model = qobject_cast<const CFSModel*>(sourceModel());
        const auto Item = Model ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
        if (Item && Item->storageEntry_ && !Model->MatchesSearch(*Item->storageEntry_, search_, searchMatch_)) return false;
    }

    return QSortFilterProxyModel::filterAcceptsRow( source_row, source_parent );
}

QSortFilterProxyModel::DataChangeRelevanceFlags CFSProxyModel::dataChangeRelevanceFlags(const QModelIndex& TopLeft,
    const QModelIndex& BottomRight, const QList<int>& Roles) const
{
    auto Flags = QSortFilterProxyModel::dataChangeRelevanceFlags(TopLeft, BottomRight, Roles);
    // 정렬 순위 · 그룹 · 아이콘 · 색 · 평면 표시는 filterAcceptsRow가 읽지 않는다. 평면 보기 순위 반영 한 번이
    // 수백만 행을 다시 거르게 하지 않는다. 이름 · 속성처럼 거르는 값이나 역할을 모르는 알림은 그대로 거른다.
    static const QSet<int> Presentation{CFSModel::GridSortRole, CFSModel::GroupKeyRole, CFSModel::GroupOrderRole, CFSModel::GroupTextRole,
        CFSModel::FlatPrefixRole, CFSModel::FlatTreeDepthRole, CFSModel::FlatTreeExpanderRole, CFSModel::FileEffectsRole,
        CFSModel::FileColorOverrideRole, CFSModel::ClipboardCutRole, CFSModel::NowPlayingRole, CFSModel::ColumnStateRole,
        Qt::DecorationRole, Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, Qt::ToolTipRole, Qt::TextAlignmentRole};
    if (!Roles.isEmpty() && std::all_of(Roles.begin(), Roles.end(), [](int Role) { return Presentation.contains(Role); }))
        Flags.setFlag(DataChangeRelevanceFlag::RelevantForFiltering, false);
    return Flags;
}

QVector<hc::columns::FieldDefinition> CFSModel::AvailableColumns() const
{
    using namespace hc::columns;
    auto Fields = PluginFields::Instance().Fields(); Fields += ScriptFields(columnView_.profile_);
    if (SnapshotProvider()) for (const auto& Column : SnapshotProvider()->Columns())
        Fields.append({QString::fromStdString(Column.key_), tr("VFS / %1").arg(QString::fromStdString(Column.title_)), Column.flags_ & 112 ? FieldType::Real : FieldType::Text, ProviderKind::DOpus, EvaluationCost::Snapshot, true, Column.flags_ & 4 ? Qt::AlignCenter : Column.flags_ & 1 ? Qt::AlignRight : Qt::AlignLeft, "VFS"});
    const auto Here = WorkspaceLocation();
    const auto Mounted = hc::wfx::Mounts::Shared().Find(Here);
    if (Mounted) Fields += Mounted->Info()->fields_;
    if (Mounted || hc::remote::panel::IsRemote(Here))
        Fields.append({"file.remote.permissions", tr("권한"), FieldType::Text, ProviderKind::BuiltIn, EvaluationCost::Snapshot, true, Qt::AlignLeft, tr("원격")});
    if (!Mounted && hc::remote::panel::IsRemote(Here))
        Fields.append({"file.remote.owner", tr("소유자"), FieldType::Text, ProviderKind::BuiltIn, EvaluationCost::Snapshot, true, Qt::AlignLeft, tr("원격")});
    return Fields;
}

QVector<hc::columns::PreviewSample> CFSModel::ColumnSamples(const QStringList& Selection) const
{
    using namespace hc::columns; QVector<PreviewSample> Samples;
    const auto Fields = AvailableColumns();
    for (const auto& Item : vecNode_) {
        if (Item->Name_ == "..") continue;
        PreviewSample Sample; Sample.identity_ = Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_;
        if (!Selection.isEmpty() && !Selection.contains(Sample.identity_)) continue;
        Sample.path_ = queryPath(Item); Sample.name_ = Item->Name_; Sample.directory_ = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY;
        for (const auto& Field : Fields) if (Field.cost_ == EvaluationCost::Snapshot) Sample.values_[Field.id_] = readField(Item, Field.id_, false, false);
        if (Item->storageEntry_ && ProviderFor(*Item->storageEntry_)) Sample.source_ = std::make_shared<hc::storage::ProviderContentSource>(ProviderFor(*Item->storageEntry_), *Item->storageEntry_);
        Samples.append(std::move(Sample)); if (Samples.size() == 50) break;
    }
    return Samples;
}

QVector<hc::settings::FileRuleSample> CFSModel::FileRuleSamples(const QStringList& Selection) const
{
    using namespace hc::columns; QVector<hc::settings::FileRuleSample> Samples;
    const auto Fields = AvailableColumns();
    for (const auto& Item : vecNode_) {
        if (Item->Name_ == "..") continue;
        const auto Identity = Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_;
        if (!Selection.isEmpty() && !Selection.contains(Identity)) continue;
        hc::settings::FileRuleSample Sample; Sample.input_ = fileRuleInput(Item); Sample.input_.fields_.clear();
        Sample.path_ = queryPath(Item); Sample.directory_ = Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY;
        Sample.network_ = Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_);
        for (const auto& Field : Fields) if (Field.cost_ == EvaluationCost::Snapshot) Sample.values_[Field.id_] = readField(Item, Field.id_, false, false);
        // Values the panel already read for its own rules spare the preview a query.
        if (const auto Known = ruleFields_.constFind(Sample.path_); !Sample.path_.isEmpty() && Known != ruleFields_.cend())
            for (auto It = Known->cbegin(); It != Known->cend(); ++It) Sample.values_.insert(It.key(), It.value());
        Samples.append(std::move(Sample)); if (Samples.size() == 50) break;
    }
    return Samples;
}

QString CFSModel::queryPath(const nsHC::TySpFileSource& Item) const
{
    if (!Item->storageEntry_ || Item->Name_ == "..") return {};
    const auto& Location = Item->storageEntry_->locator_;
    if (Location.kind_ != hc::storage::LocatorKind::Local && Location.kind_ != hc::storage::LocatorKind::Smb) return {};
    return QDir::toNativeSeparators(QString::fromStdString(Location.root_));
}

QString CFSModel::fieldPath(const nsHC::TySpFileSource& Item) const
{
    if (Item->storageEntry_ && Item->Name_ != ".." && hc::wfx::IsWfx(Item->storageEntry_->locator_))
        return QString::fromStdString(Item->storageEntry_->locator_.root_);
    return queryPath(Item);
}

namespace {
QString PermissionText(uint Mode, const hc::storage::EntrySnapshot& Entry)
{
    QString Bits = Entry.hints_.contains("linkTarget") || (Mode & 0170000) == 0120000 ? "l" : Entry.directory_ ? "d" : "-";
    for (int I = 0; I < 9; ++I) Bits += QLatin1Char(Mode & (0400 >> I) ? "rwx"[I % 3] : '-');
    if (Mode & 04000) Bits[3] = Mode & 0100 ? 's' : 'S';
    if (Mode & 02000) Bits[6] = Mode & 0010 ? 's' : 'S';
    if (Mode & 01000) Bits[9] = Mode & 0001 ? 't' : 'T';
    return Bits;
}
}

hc::columns::CellValue CFSModel::readField(const nsHC::TySpFileSource& Item, const QString& Field, bool Request, bool Urgent, bool Collect) const
{
    using namespace hc::columns;
    if (Item->Name_ == ".." && Field.startsWith(hc::git::ColumnPrefix))
        return CellValue::Missing(ValueState::Empty);
    if (Item->storageEntry_ && Item->storageEntry_->id_.providerId_.value_ == "git") {
        const auto& Entry = *Item->storageEntry_;
        if (Field == "file.name") {
            const auto Found = Entry.hints_.find("git.path");
            if (Found != Entry.hints_.end()) return CellValue::Ready(QString::fromStdString(Found->second));
        }
        if (Field.startsWith(hc::git::ColumnPrefix)) {
            const auto Key = QString::fromStdString(Entry.locator_.root_);
            const auto Table = property("hc.git.values").toHash();
            const auto Data = Table.value(Key).toHash();
            const auto Id = Field.section('.', -1);
            if (Id == "1" && !Data.contains(Id) && Table.contains("default")) return CellValue::Ready(Table["default"].toString());
            if (!Data.contains(Id)) return CellValue::Missing(ValueState::Empty);
            if (Id == "2") return CellValue::Ready(Data[Id].toDateTime()).WithDisplay(Data[Id].toDateTime().toString("yyyy-MM-dd HH:mm"));
            if (Id == "3" || Id == "4") return CellValue::Ready(Data[Id].toULongLong()).WithDisplay(QLocale().formattedDataSize(Data[Id].toLongLong(), 2));
            return CellValue::Ready(Data[Id].toString());
        }
    }
    if (Field == "file.remote.permissions" && Item->storageEntry_ && Item->Name_ != ".." && hc::wfx::IsWfx(Item->storageEntry_->locator_)) {
        const auto It = Item->storageEntry_->hints_.find("unixMode");
        bool Valid = false;
        const auto Mode = It == Item->storageEntry_->hints_.end() ? 0 : QString::fromStdString(It->second).toUInt(&Valid);
        return Valid ? CellValue::Ready(PermissionText(Mode, *Item->storageEntry_)) : CellValue::Missing(ValueState::Empty);
    }
    if ((Field == "file.remote.permissions" || Field == "file.remote.owner") && Item->Name_ == "..")
        return CellValue::Missing(ValueState::Empty);
    if (Item->storageEntry_ && hc::remote::panel::IsRemote(Item->storageEntry_->locator_)) {
        const auto& Hints = Item->storageEntry_->hints_;
        const auto Hint = [&](const char* Key) {
            const auto It = Hints.find(Key);
            return It == Hints.end() ? QString{} : QString::fromStdString(It->second);
        };
        if (Field == "file.remote.owner") return CellValue::Ready(Hint("owner"));
        if (Field == "file.remote.permissions") {
            bool Valid = false;
            const auto Mode = Hint("posix.mode").toUInt(&Valid);
            if (!Valid) return CellValue::Missing(ValueState::Empty);
            return CellValue::Ready(PermissionText(Mode, *Item->storageEntry_));
        }
        if (Field == "file.name" && !Collect && Hints.contains("linkTarget"))
            return CellValue::Ready(Item->Name_ + QStringLiteral(" → ") + Hint("linkTarget"));
    }
    if (Field.startsWith("lua.")) {
        if (Item->Name_ == "..") return CellValue::Missing(ValueState::Empty);
        const auto* Script = FindScript(columnView_.profile_, Field);
        if (!Script || !Script->enabled_) return CellValue::Missing(ValueState::Unsupported, "script-disabled-or-missing");
        QJsonObject Values; std::optional<CellValue> Missing;
        for (const auto& Dependency : Script->dependencies_) {
            const auto Value = readField(Item, Dependency, Request, Urgent, Collect);
            if (Value.State() == ValueState::Ready) Values[Dependency] = EncodeScriptInput(Value);
            else if (Value.State() != ValueState::Empty && (!Missing || Value.State() == ValueState::Pending)) Missing = Value;
        }
        if (Missing) return *Missing;
        const auto Identity = Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_;
        const auto Envelope = QJsonDocument(QJsonObject{{"identity", Identity}, {"values", Values},
            {"source", scriptRevisions_.value(Script->id_)}}).toJson(QJsonDocument::Compact);
        if (Envelope.size() > 65536) return CellValue::Missing(ValueState::Error, "script-input-budget");
        auto Revision = columnRevision(Item);
        Revision.scriptInput_ = Envelope;
        const auto Path = queryPath(Item);
        return columnQueries_->Read(QString::fromUtf8(Envelope), Field, Request, Urgent,
            Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_), Revision, Script->cacheFile_, Path.isEmpty() ? Identity : Path,
            !Collect || ruleFieldAllowed(Item, Field));
    }
    if (IsVfsColumn(Field)) {
        if (!Item->storageEntry_ || !SnapshotProvider()) return CellValue::Missing(ValueState::Unsupported);
        for (const auto& Definition : SnapshotProvider()->Columns()) if (QString::fromStdString(Definition.key_) == Field) {
            const auto It = Item->storageEntry_->hints_.find(Definition.valueKey_);
            return It == Item->storageEntry_->hints_.end() ? CellValue::Missing(ValueState::Empty) : VfsColumnCell(QString::fromStdString(It->second), Definition.flags_);
        }
        return CellValue::Missing(ValueState::Unsupported);
    }
    if (!QueryFamily(Field).isEmpty()) {
        if (IsWfxField(Field) && Item->Name_ != ".." && !(Item->storageEntry_ && hc::wfx::IsWfx(Item->storageEntry_->locator_)))
            return CellValue::Missing(ValueState::Unsupported);
        const auto Path = IsWfxField(Field) ? fieldPath(Item) : queryPath(Item);
        if (Path.isEmpty()) return CellValue::Missing(Item->Name_ == ".." ? ValueState::Empty : ValueState::Unsupported);
        if (KnownEmptyField(Item->Attributes_, Field, searchResults_)) return CellValue::Missing(ValueState::Empty);
        auto Value = columnQueries_->Read(Path, Field, Request, Urgent, Item->storageEntry_ && isNetworkLocation(Item->storageEntry_->locator_),
            columnRevision(Item), false, {}, !Collect || ruleFieldAllowed(Item, Field));
        if (!Collect && IsPluginField(Field) && Value.State() == ValueState::OnDemand) requestOnlyValues_ = true;
        return Value;
    }
    const auto Native = queryPath(Item);
    return CColumnMgr::GetFieldValue(Field, Item.get(), Native.isEmpty() ? GetCurrentPathWithRoot() : QFileInfo(Native).absolutePath(), IsFlatListing() ? flatBase_ : QString{});
}

hc::columns::CellValue CFSModel::evaluateColumn(const nsHC::TySpFileSource& Item, const Column& Binding, bool Request, bool Sort, bool Visible) const
{
    const bool Urgent = !Sort || Visible;
    const auto& Definition = Binding.definition_;
    if (Sort && !Definition.sortField_.isEmpty()) return readField(Item, Definition.sortField_, Request, Urgent, Sort);
    if (Definition.template_.isEmpty()) return readField(Item, Definition.fieldId_, Request, Urgent, Sort);
    return hc::columns::RenderTemplate(Binding.compiled_, Definition.format_, [&](const QString& Field) { return readField(Item, Field, Request, Urgent, Sort); });
}

QSet<QString> CFSModel::bindingFamilies(const Column& Binding)
{
    QSet<QString> Families;
    auto Fields = Binding.compiled_.dependencies_;
    Fields.append(Binding.definition_.fieldId_);
    if (!Binding.definition_.sortField_.isEmpty()) Fields.append(Binding.definition_.sortField_);
    for (const auto& Field : Fields) if (const auto Family = hc::columns::QueryFamily(Field); !Family.isEmpty()) Families.insert(Family);
    return Families;
}

bool CFSModel::orderUsesFamilies(const QSet<QString>& Families) const
{
    if (Families.isEmpty()) return true;
    for (const auto& Binding : columnView_.VecColumns) {
        const auto& Id = Binding.definition_.id_;
        const bool Orders = groupingModes_.contains(Id)
            || std::any_of(columnSorts_.begin(), columnSorts_.end(), [&](const auto& Sort) { return Sort.columnId_ == Id; });
        if (Orders && bindingFamilies(Binding).intersects(Families)) return true;
    }
    return false;
}

void CFSModel::indexQueryRow(int Row, const QString* Identity)
{
    // 행은 0부터 차례로만 들어온다. queryPath()가 비는 행(상위 폴더 · 로컬/SMB 밖)은 자리만 차지한다.
    if (Row != queryRows_.Count()) return;
    const auto& Item = vecNode_[Row];
    const auto* Entry = Item->storageEntry_ && Item->Name_ != ".." ? &*Item->storageEntry_ : nullptr;
    const bool Queryable = Entry && (Entry->locator_.kind_ == hc::storage::LocatorKind::Local || Entry->locator_.kind_ == hc::storage::LocatorKind::Smb
        || hc::wfx::IsWfx(Entry->locator_));
    queryRows_.Append(Queryable ? std::string_view(Entry->locator_.root_) : std::string_view{});
    if (!columnView_.profile_.scripts_.isEmpty())
        scriptRows_[Identity ? *Identity : Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_].append(Row);
}

void CFSModel::extendQueryRows()
{
    for (int Row = queryRows_.Count(); Row < vecNode_.size(); ++Row) indexQueryRow(Row);
}

void CFSModel::rebuildQueryRows()
{
    queryRows_.Clear(std::size_t(vecNode_.size()));
    scriptRows_.clear();
    extendQueryRows();
    queryRowsValid_ = true;
}

void CFSModel::columnResultsReady(const QSet<QString>& Paths)
{
    hc::startup::Span InputTrace("input.columns.apply");
    if (loading_) return;
    if (Paths.isEmpty()) { refreshColumnStatus(); return; }
    // Values that no sort, grouping or their templates read cannot move rows. They repaint without
    // the view's selection/scroll round trip, the rank rebuild and a Qtitan re-sort; the Downloads
    // set's zone colors arrive this way for every file.
    const auto Families = columnQueries_->ChangedFamilies();
    const bool Order = (!querySort_ || !groupingModes_.isEmpty()) && orderUsesFamilies(Families);
    if (Order) emit ColumnValuesChanging();
    QSet<QString> ScriptItems; QSet<int> Matched;
    for (const auto& Path : Paths) if (Path.startsWith('{')) ScriptItems.insert(QJsonDocument::fromJson(Path.toUtf8()).object()["identity"].toString());
    const bool Preparing = querySort_ && !sortStopped_ && collector_.Count() < sortSubmitted_;
    const bool Fresh = !queryRowsValid_;
    if (Fresh && !Preparing) rebuildQueryRows();
    else if (!Preparing) extendQueryRows();
    const auto Lookup = [&] {
        bool Missing = false;
        for (const auto& Path : Paths) {
            if (Path.startsWith('{')) continue;
            bool Found = false;
            const auto Utf8 = Path.toStdString();
            queryRows_.ForEach(Utf8, [&](int Row) { if (Row < vecNode_.size() && fieldPath(vecNode_[Row]) == Path) { Matched.insert(Row); Found = true; } });
            Missing |= !Found;
        }
        return Missing;
    };
    // A path of another listing simply misses; a stale index is rebuilt once per batch.
    const bool HasIndex = !Preparing || collector_.Count() > 0 || !Fresh;
    if (HasIndex && Lookup() && !Fresh && !Preparing) { rebuildQueryRows(); Lookup(); }
    // 준비되지 않은 행은 나중에 캐시를 읽는다. 이미 화면에 보이는 행은 즉시 갱신한다.
    if (Preparing) for (int Row : fileRuleVisibleRows_) {
        if (Row < collector_.Count() || Row >= vecNode_.size()) continue;
        const auto& Item = vecNode_[Row];
        if (Paths.contains(fieldPath(Item)) || (!ScriptItems.isEmpty() &&
            ScriptItems.contains(Item->storageEntry_ ? hc::workspace::SelectionKey(*Item->storageEntry_) : Item->Name_)))
            Matched.insert(Row);
    }
    if (HasIndex) for (const auto& Identity : ScriptItems)
        for (const int Row : scriptRows_.value(Identity)) if (Row < vecNode_.size()) Matched.insert(Row);
    if (querySort_ && !sortStopped_) {
        const bool SortFamily = orderUsesFamilies(Families);
        for (const int Row : Matched)
            if (collector_.Pending(Row) || SortFamily) reviseSortRow(Row, false);
    }
    // Rule field values are copied out of the 30 s column cache into the listing's own store; the
    // new values re-key each row's color, and the color roles below make the view ask again.
    const auto& RuleFields = fileColorRules_.RequiredFields(); QSet<int> RecolorRows;
    QList<int> ChangedRows(Matched.begin(), Matched.end()); std::sort(ChangedRows.begin(), ChangedRows.end());
    for (const int Row : ChangedRows) {
        const auto Path = fieldPath(vecNode_[Row]);
        createBuiltFsValues(vecNode_[Row], -1);
        for (const auto& Field : RuleFields) {
            const auto Family = hc::columns::QueryFamily(Field); if (Family.isEmpty() || Path.isEmpty()) continue;
            const auto Value = columnQueries_->Read(Path, Field, false, false, false, columnRevision(vecNode_[Row]));
            if (Value.State() == hc::columns::ValueState::Pending || Value.State() == hc::columns::ValueState::OnDemand) continue;
            // A re-checked carried value recolors only when it changed.
            auto& Stored = ruleFields_[Path]; const auto Old = Stored.constFind(Field);
            if (Old == Stored.cend() || Old->State() != Value.State() || Old->Value() != Value.Value()) RecolorRows.insert(Row);
            Stored[Field] = Value;
            ruleFieldRequests_.remove(Path + QChar(0) + Family);
        }
    }
    // 화면 밖의 셀은 보일 때 다시 읽는다. 순위는 변경 구간 안에서 전체 행에 따로 알린다.
    // Qtitan은 DisplayRole만 알려도 정렬 열이면 키를 확인하므로 매 묶음마다 전 행을 건드리지 않는다.
    if (!Order && SortCollecting()) {
        ChangedRows.removeIf([&](int Row) { return !fileRuleVisibleRows_.contains(Row) && !RecolorRows.contains(Row); });
        if (ChangedRows.isEmpty()) { refreshColumnStatus(); return; }
    }
    if (!Order) emit ColumnDisplayChanging();
    const auto EndDisplay = qScopeGuard([&] { if (!Order) emit ColumnDisplayChanged(); });
    // Text changes only in the columns that read the arrived families. A recolor or an order change
    // covers the whole row. Distant completions must not repaint every row between them.
    QVector<QPair<int, int>> Spans;
    for (int Col = 0; Col < columnView_.VecColumns.size() && Col < columnCount(); ++Col) {
        if (!bindingFamilies(columnView_.VecColumns[Col]).intersects(Families)) continue;
        if (!Spans.isEmpty() && Spans.back().second == Col - 1) Spans.back().second = Col; else Spans.append({Col, Col});
    }
    for (int At = 0; At < ChangedRows.size() && columnCount();) {
        const int First = ChangedRows[At]; int Last = First; ++At;
        const bool Recolor = RecolorRows.contains(First);
        while (At < ChangedRows.size() && ChangedRows[At] == Last + 1 && RecolorRows.contains(ChangedRows[At]) == Recolor) Last = ChangedRows[At++];
        QList<int> Roles{Qt::DisplayRole, Qt::ToolTipRole, ColumnStateRole};
        if (Recolor) Roles += {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole};
        if (Order && !groupingModes_.isEmpty()) Roles += {GroupKeyRole, GroupOrderRole, GroupTextRole};
        if (Recolor || Order) emit dataChanged(index(First, 0), index(Last, columnCount() - 1), Roles);
        else for (const auto& [Left, Right] : Spans) emit dataChanged(index(First, Left), index(Last, Right), Roles);
    }
    if (!Order) { refreshColumnStatus(); return; }
    if (!querySort_) refreshColumnSortRanks();
    emit ColumnValuesChanged();
}

void CFSModel::CancelColumnQueries()
{
    queryRefreshTimer_.stop();
    if (querySort_) {
        collectTimer_.stop();
        if (collector_.Count() < sortSubmitted_) queryRowsValid_ = false;
        sortStopped_ = true;
        snapshotStop_.request_stop();
        tagSnapshot_.reset();
        columnQueries_->SetCollecting(false);
        columnQueries_->Cancel();
        ruleFieldRequests_.clear();
        if (sortWorker_) sortWorker_->Clear(++sortGeneration_);
        readyRanks_.clear(); revisions_.clear(); sortRanked_ = sortSubmitted_;
        refreshColumnStatus();
        return;
    }
    pageStop_.request_stop(); ++pageGeneration_; pageBusy_ = false;
    updateDirectoryWatchBusy();
    const bool HadPending = columnQueries_->Pending() != 0;
    const bool SortChanged = columnSorts_ != completedSorts_;
    columnQueries_->Cancel(); ruleFieldRequests_.clear(); setSortDefinitions(completedSorts_);
    if (SortChanged) emit ColumnSortCancelled();
    emit ColumnQueryStatus(tr("컬럼 조회가 중지되었습니다."));
    // Ready cached values did not change. Invalidating all rows would force a
    // synchronous grid sort even when there was no query to cancel.
    if (HadPending && rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::DisplayRole, ColumnStateRole});
}
void CFSModel::ResumeColumnQueries()
{
    hc::startup::Span Trace("input.columns.resume");
    requestOnlyValues_ = false;
    clearRuleFields();
    columnQueries_->SetLoader(hc::columns::WithLuaColumns(hc::wfx::WithFields(hc::columns::PluginFields::Instance().Loader(true), true), columnView_.profile_, QUuid::createUuid().toString()));
    QSet<QString> Families;
    QVector<int> QueryColumns;
    for (int Col = 0; Col < columnView_.VecColumns.size() && Col < columnCount(); ++Col) {
        const auto Used = bindingFamilies(columnView_.VecColumns[Col]);
        if (Used.isEmpty()) continue;
        Families.unite(Used); QueryColumns.append(Col);
    }
    // Restarting slow fields does not change snapshot metadata. In particular Downloads
    // sorts/groups by modification time while only the zone column is re-queried.
    // Invalidating DisplayRole for every column makes the grid rebuild that unchanged
    // order synchronously; keep both its rank cache and snapshot column values intact.
    if (!sortStopped_) {
        for (const auto& Item : vecNode_) {
            const auto Path = fieldPath(Item);
            for (const auto& Family : Families) columnQueries_->InvalidateFamily(Path, Family);
        }
    }
    if (!Families.isEmpty() && orderUsesFamilies(Families)) refreshColumnSortRanks();
    else refreshColumnStatus();
    queryRefreshTimer_.stop(); queryRefreshColumns_ = std::move(QueryColumns); queryRefreshRow_ = 0;
    queryRefreshDeferred_.start();
    if (rowCount() && columnCount()) { queryRefreshTimer_.start(); notifyResumedColumns(); }
}

void CFSModel::notifyResumedColumns()
{
    hc::startup::Span Notify("input.columns.resumeNotify");
    if (loading_ || columnQueries_->Paused() || !columnCount() || queryRefreshRow_ >= rowCount()) {
        queryRefreshTimer_.stop(); return;
    }
    if (hc::ui::InputGate::Busy() && queryRefreshDeferred_.elapsed() < hc::columns::QueryEngine::MaxDeferMs) return;
    queryRefreshDeferred_.restart();
    // Qtitan also checks cached sort/group keys for a color-only dataChanged signal.
    // Bound that synchronous scan; the model already contains the new values, and
    // ordinary scrolling can read them while the remaining cache invalidations yield.
    emit ColumnDisplayChanging();
    const auto EndDisplay = qScopeGuard([&] { emit ColumnDisplayChanged(); });
    const int First = queryRefreshRow_, Last = qMin(rowCount(), First + hc::columns::QueryEngine::MaxApplyItems) - 1;
    queryRefreshRow_ = Last + 1;
    for (const int Col : queryRefreshColumns_) {
        if (Col < columnView_.VecColumns.size() && Col < columnCount()) {
            QList<int> Roles{Qt::DisplayRole, Qt::ToolTipRole, ColumnStateRole};
            if (groupingModes_.contains(columnView_.VecColumns[Col].definition_.id_))
                Roles += {GroupKeyRole, GroupOrderRole, GroupTextRole};
            emit dataChanged(index(First, Col), index(Last, Col), Roles);
        }
    }
    emit dataChanged(index(First, 0), index(Last, columnCount() - 1),
        {Qt::ForegroundRole, Qt::BackgroundRole, Qt::FontRole, FileColorOverrideRole, FileEffectsRole});
    if (queryRefreshRow_ >= rowCount()) queryRefreshTimer_.stop();
}

void CFSModel::SetGrouping(const hc::columns::GroupingState& State)
{
    SetGroupingLevels(State.enabled_ ? QVector<hc::columns::GroupingState>{State} : QVector<hc::columns::GroupingState>{});
}
void CFSModel::SetGroupingLevels(const QVector<hc::columns::GroupingState>& Levels, bool RebindingColumns)
{
    QHash<QUuid, QString> Modes; for (const auto& Level : Levels) Modes[Level.columnId_] = Level.mode_;
    const auto State = Levels.isEmpty() ? hc::columns::GroupingState{} : Levels.front();
    if (grouping_ == State && groupingModes_ == Modes) return;
    const bool NewBindings = RebindingColumns && usesProjectedSortRanks();
    if (!NewBindings) emit ColumnValuesChanging();
    grouping_ = State; groupingModes_ = Modes; groupingDate_ = QDate::currentDate(); groupingZone_ = QTimeZone::systemTimeZone();
    relativeDateGroups_.clear();
    // New grid bindings have no cached group keys. Their initial update also
    // reads the correct ranks from the newly published index.
    if (NewBindings) return;
    refreshColumnSortRanks();
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GroupKeyRole, GroupOrderRole, GroupTextRole, GridSortRole});
    emit ColumnValuesChanged();
    // Grouped sorting uses snapshot ranks. Rebuild a paged listing when its
    // accepted file sort changed while grouping was active.
    if (!State.enabled_ && UsesIndexedOrder() && !loading_ && columnSorts_ != pageSorts_ && !needsRankWorker(columnSorts_)) requestPage(0, true);
}

void CFSModel::RefreshGroupingDate()
{
    if (!grouping_.enabled_) return;
    const auto Today = QDate::currentDate(); const auto Zone = QTimeZone::systemTimeZone();
    if (groupingDate_ == Today && groupingZone_ == Zone) return;
    emit ColumnValuesChanging(); groupingDate_ = Today; groupingZone_ = Zone;
    relativeDateGroups_.clear();
    if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GroupKeyRole, GroupOrderRole, GroupTextRole});
    emit ColumnValuesChanged();
}

QString CFSModel::inlineRenameKey(hc::storage::Locator Location)
{
    if (Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb)
        Location.root_ = QDir::fromNativeSeparators(QString::fromStdString(Location.root_)).toStdString();
    return hc::workspace::LocationKey(Location);
}

const CFSModel::InlineRenameRow* CFSModel::inlineRenameRow(const nsHC::TySpFileSource& Item) const
{
    if (inlineRenameOrder_.isEmpty() || !Item->storageEntry_ || GetCurrentPathWithRoot() != inlineRenamePath_) return nullptr;
    const auto It = inlineRenameOrder_.constFind(inlineRenameKey(Item->storageEntry_->locator_));
    return It == inlineRenameOrder_.cend() ? nullptr : &It.value();
}

void CFSModel::BeginInlineRenameOrder()
{
    if (!inlineRenameOrder_.isEmpty()) return;
    inlineRenamePath_ = GetCurrentPathWithRoot();
    inlineRenameRowCount_ = int(vecNode_.size());
    const bool Ranked = columnSortRanks_.size() == vecNode_.size() && !columnSorts_.isEmpty();
    QHash<QString, InlineRenameRow> Order;
    Order.reserve(vecNode_.size());
    for (int Row = 0; Row < vecNode_.size(); ++Row) {
        const auto& Item = vecNode_[Row];
        if (!Item->storageEntry_) continue;
        InlineRenameRow Held{Ranked ? columnSortRanks_[Row] : Row, {}};
        for (const auto& Binding : columnView_.VecColumns) {
            const auto& Definition = Binding.definition_;
            if (groupingModes_.contains(Definition.id_)) Held.groups_.insert(Definition.id_, groupValue(Definition, Item));
        }
        Order.insert(inlineRenameKey(Item->storageEntry_->locator_), std::move(Held));
    }
    inlineRenameOrder_ = std::move(Order);
}

std::function<void(bool)> CFSModel::TrackInlineRename(const QModelIndex& Index, const hc::storage::Locator& Destination)
{
    if (inlineRenameOrder_.isEmpty()) return {};
    const auto Item = GetFileInfo(Index);
    if (!Item || !Item->storageEntry_) return {};
    const auto Before = inlineRenameKey(Item->storageEntry_->locator_);
    const auto After = inlineRenameKey(Destination);
    const auto Held = inlineRenameOrder_.constFind(Before);
    if (Held == inlineRenameOrder_.cend() || inlineRenameOrder_.contains(After)) return {};
    // Watcher publication can precede the job callback. Both paths resolve to the
    // same slot until the result tells us which entry remains.
    const auto Entry = Held.value();
    inlineRenameOrder_.insert(After, Entry);
    return [Model = QPointer<CFSModel>(this), Before, After, Generation = inlineRenameOrderGeneration_](bool Success) {
        if (Model && Model->inlineRenameOrderGeneration_ == Generation)
            Model->inlineRenameOrder_.remove(Success ? Before : After);
    };
}

void CFSModel::EndInlineRenameOrder()
{
    if (inlineRenameOrder_.isEmpty()) return;
    const bool SameDirectory = GetCurrentPathWithRoot() == inlineRenamePath_;
    if (SameDirectory) emit ColumnValuesChanging();
    ++inlineRenameOrderGeneration_;
    inlineRenameOrder_.clear();
    inlineRenamePath_.clear();
    if (!SameDirectory) return;
    if (rowCount() && columnCount())
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GridSortRole, GroupKeyRole, GroupOrderRole, GroupTextRole});
    emit ColumnValuesChanged();
    if (columnSorts_.isEmpty() && !IsSearchResults()) Refresh();
}

void CFSModel::setSortDefinitions(const QVector<hc::columns::SortDefinition>& Sorts)
{
    columnSorts_ = Sorts;
    rankSigns_.fill(1, columnView_.VecColumns.size());
    for (const auto& Sort : Sorts) {
        if (Sort.order_ != Qt::DescendingOrder) continue;
        for (int Col = 0; Col < rankSigns_.size(); ++Col)
            if (columnView_.VecColumns[Col].definition_.id_ == Sort.columnId_) rankSigns_[Col] = -1;
    }
}

int CFSModel::gridSortRank(int Row, int Column) const
{
    const int Sign = rankSigns_.value(Column, 1);
    if (!inlineRenameOrder_.isEmpty() && !inlineRenamePath_.isEmpty() && GetCurrentPathWithRoot() == inlineRenamePath_) {
        const auto& Item = vecNode_[Row];
        if (const auto* Held = inlineRenameRow(Item)) return Sign * Held->rank_;
        return Item->Name_ == ".." ? 0 : Sign * (inlineRenameRowCount_ + Row);
    }
    return !columnSorts_.isEmpty() && columnSortRanks_.size() == vecNode_.size() ? Sign * columnSortRanks_[Row] : Row;
}

void CFSModel::RefreshColumnRanks(const QString& Field)
{
    for (const auto& Binding : columnView_.VecColumns) {
        const auto& Definition = Binding.definition_;
        if (Definition.fieldId_ == Field && std::any_of(columnSorts_.cbegin(), columnSorts_.cend(),
            [&](const auto& Sort) { return Sort.columnId_ == Definition.id_; })) {
            refreshColumnSortRanks();
            return;
        }
    }
}

void CFSModel::SetColumnSorts(const QVector<hc::columns::SortDefinition>& Sorts)
{
    if (Sorts == columnSorts_ && columnSortRanks_.size() == vecNode_.size()) return;
    if (Sorts != columnSorts_) {
        appendOrder_ = false;
        if (querySort_) { columnQueries_->Reset(); ruleFieldRequests_.clear(); }
        resetSortWorker();
    }
    if (pageBusy_ && Sorts != columnSorts_ && needsRankWorker(Sorts)) {
        pageStop_.request_stop(); ++pageGeneration_; pageBusy_ = false;
        updateDirectoryWatchBusy();
    }
    if (UsesIndexedOrder() && !grouping_.enabled_ && !needsRankWorker(Sorts)) { if (Sorts != columnSorts_) { setSortDefinitions(Sorts); if (!loading_) requestPage(0, true); } return; }
    columnQueries_->Resume(); setSortDefinitions(Sorts); refreshColumnSortRanks();
}

bool CFSModel::usesProjectedSortRanks() const
{
    // Reuse the index during publication. Later edits to the sort or column
    // definitions can require different ranks even if the column IDs match.
    if (!publishingProvider_ || !UsesIndexedOrder() || searchResults_ || appendOrder_
        || columnSorts_ != pageSorts_ || columnSorts_.isEmpty()) return false;
    return std::all_of(columnSorts_.begin(), columnSorts_.end(), [this](const auto& Sort) {
        const auto It = std::find_if(columnView_.VecColumns.begin(), columnView_.VecColumns.end(), [&](const auto& Binding) {
            return Binding.definition_.id_ == Sort.columnId_;
        });
        return It != columnView_.VecColumns.end() && IsNameOrModifiedSort(*It);
    });
}

void CFSModel::refreshColumnSortRanks(int First)
{
    using namespace hc::columns;
    if (loading_) return;
    if (hc::ui::IsDriveList(WorkspaceLocation())) {
        // Drive letters stay A-Z even when a saved column sort is descending.
        // GridSortRole compensates for the grid's direction using these ranks.
        refreshNameSortRanks();
        columnSortRanks_ = nameSortRanks_; completedSorts_ = columnSorts_;
        if (rowCount() && columnCount()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GridSortRole});
        return;
    }
    const bool Async = needsRankWorker(columnSorts_);
    if ((UsesIndexedOrder() || appendOrder_) && !grouping_.enabled_ && !Async) {
        columnSortRanks_.resize(vecNode_.size()); std::iota(columnSortRanks_.begin(), columnSortRanks_.end(), 0);
        return;
    }
    if (usesProjectedSortRanks()) {
        const auto Previous = columnSortRanks_;
        columnSortRanks_.resize(vecNode_.size());
        std::iota(columnSortRanks_.begin(), columnSortRanks_.end(), 0);
        completedSorts_ = columnSorts_;
        notifySortRanks(Previous);
        return;
    }
    if (columnSorts_.isEmpty()) {
        columnSortRanks_.clear(); completedSorts_.clear();
        refreshColumnStatus(); return;
    }
    QVector<SortRow> Rows; QVector<Qt::SortOrder> Orders; QVector<const Column*> Bindings;
    for (const auto& Sort : columnSorts_) {
        const auto It = std::find_if(columnView_.VecColumns.begin(), columnView_.VecColumns.end(), [&](const auto& Col) { return Col.definition_.id_ == Sort.columnId_; });
        if (It == columnView_.VecColumns.end()) continue;
        Orders.append(Sort.order_); Bindings.append(&*It);
    }
    if (Bindings.isEmpty()) return;
    const auto TextOptions = sortTextOptions();
    // 작업 스레드가 앞쪽 행을 이미 갖고 있으면 새 묶음만 보낸다.
    const bool Merge = searchResults_ && First > 0 && sortSubmitted_ == First && sortSubmittedSorts_ == columnSorts_ && sortSubmittedOptions_ == TextOptions;
    // 평면 보기의 이름 정렬은 상대 부모 폴더를 구간 단위 경로 순으로 먼저 비교한다(폴더별로 모인다). 방향은 이름 열을 따른다.
    int PathIndex = -1;
    if (IsFlatListing() && flatPathSort_ && !flatTree_)
        for (int Index = 0; Index < Bindings.size() && PathIndex < 0; ++Index) {
            const auto& Definition = Bindings[Index]->definition_;
            if (Definition.template_.isEmpty() && Definition.sortField_.isEmpty() && (Definition.fieldId_ == "file.name" || Definition.fieldId_ == "file.stem"))
                PathIndex = Index;
        }
    if (!Merge) {
        resetSortWorker();
        querySort_ = Async;
        sortPathIndex_ = PathIndex;
        const auto Fields = Async ? AvailableColumns() : QVector<FieldDefinition>{};
        for (const auto* Binding : Bindings) {
            sortBindings_.append(*Binding);
            if (!Async) continue;
            const auto& Definition = Binding->definition_;
            const auto Field = SortField(Definition, Fields);
            auto Default = PendingValue(Field.type_, Definition.pendingValue_);
            if (Default.State() != ValueState::Ready) Default = PendingValue(Field.type_);
            pendingDefaults_.insert(Definition.id_, Default);
        }
    }
    const int Start = Merge ? First : 0;
    if (!Async) Rows.reserve(vecNode_.size() - Start);
    for (int ItemRow = Start; !Async && ItemRow < vecNode_.size(); ++ItemRow) {
        bool Pending = false;
        Rows.append(makeSortRow(ItemRow, false, Pending));
    }
    if ((Async && Start < vecNode_.size()) || (searchResults_ && !Rows.isEmpty())) {
        if (!sortWorker_) sortWorker_ = std::make_unique<SortRankWorker>([this](quint64 Generation, quint64 Sequence, int Count, QVector<int> Ranks) {
            receiveSortRanks(Generation, Sequence, Count, std::move(Ranks)); });
        if (!Async) sortSequence_ = sortWorker_->Submit(sortGeneration_, !Merge, Orders, TextOptions, Start, std::move(Rows), PathIndex);
        sortSubmitted_ = int(vecNode_.size()); sortSubmittedSorts_ = columnSorts_; sortSubmittedOptions_ = TextOptions;
        if (columnSortRanks_.size() == Start) for (int Row = Start; Row < vecNode_.size(); ++Row) columnSortRanks_.append(Row);
        else if (columnSortRanks_.size() != vecNode_.size()) { columnSortRanks_.resize(vecNode_.size()); std::iota(columnSortRanks_.begin(), columnSortRanks_.end(), 0); }
        if (Async) {
            readyRanks_.clear();
            if (collector_.Count() == Start)
                QTimer::singleShot(0, this, [this, Generation = sortGeneration_] { startSortRows(Generation); });
            columnQueries_->SetCollecting(true);
            refreshColumnStatus();
            return;
        }
        // 임시 순위를 같은 값 변경 구간 안에서 그리드에 알린다. Qtitan은 전체 알림을 받아야 행 위치를 바로 다시 계산한다
        // (부분 알림은 정렬을 미뤄, 구간 끝의 선택 복원이 행을 찾지 못한다). 이전 동기 병합 경로와 같은 알림이다.
        if ((!Merge || (resultSource_ != ResultSource::Everything && resultSource_ != ResultSource::Flat)) && vecNode_.size() && columnCount())
            emit dataChanged(index(0, 0), index(int(vecNode_.size()) - 1, columnCount() - 1), {GridSortRole});
        return;
    }
    const auto Previous = columnSortRanks_;
    columnSortRanks_ = SortRanks(Rows, Orders, displaySettings_["sortLocaleAware"].toBool(hc::defaults::DefaultValue("general/sortLocaleAware").toBool()), displaySettings_["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool()),
        displaySettings_["sortCaseSensitive"].toBool(hc::defaults::DefaultValue("general/sortCaseSensitive").toBool()) ? Qt::CaseSensitive : Qt::CaseInsensitive);
    pinArchiveRoot();
    completedSorts_ = columnSorts_; refreshColumnStatus();
    notifySortRanks(Previous);
}

void CFSModel::pinArchiveRoot()
{
    // Synthetic archive entry stays immediately after the parent row for every
    // column sort; it is an alternate view, not a member ordered by file metadata.
    const int FirstEntry = std::count_if(vecNode_.begin(), vecNode_.end(), [](const auto& Item) { return Item->Name_ == ".."; });
    for (int Row = 0; Row < vecNode_.size(); ++Row) if (vecNode_[Row]->storageEntry_ && vecNode_[Row]->storageEntry_->hints_.contains("virtualArchiveRoot")) {
        const auto Old = columnSortRanks_[Row];
        for (auto& Rank : columnSortRanks_) if (Rank >= FirstEntry && Rank < Old) ++Rank;
        columnSortRanks_[Row] = FirstEntry;
    }

}

void CFSModel::notifySortRanks(const QVector<int>& Previous)
{
    if (!rowCount() || !columnCount()) return;
    // Qtitan caches each row's sort value and re-reads every row on a full notification. With the
    // same rules, rows whose rank did not move keep a valid value; many moves fall back to one full read.
    // A partial range is relocated row by row: each range compacts the grid's record array and each moved
    // row is re-inserted into it, so the cost grows with (ranges + moved rows) x all rows. A full notice is one
    // O(rows) permutation (HC-QTN-023). Merging a flat-view batch shifts almost every rank in a few ranges:
    // 1.3M rows took 78-99 s on the partial path.
    QVector<QPair<int, int>> Moved; qint64 MovedRows = 0;
    const qint64 Budget = PartialRankWork / qMax(1, rowCount());
    const bool Same = notifiedRankSorts_ == columnSorts_ && Previous.size() == columnSortRanks_.size() && Previous.size() == rowCount();
    for (int Row = 0; Same && Row < columnSortRanks_.size() && Moved.size() <= 64 && Moved.size() + MovedRows <= Budget; ++Row) {
        if (Previous[Row] == columnSortRanks_[Row]) continue;
        ++MovedRows;
        if (!Moved.isEmpty() && Moved.back().second == Row - 1) Moved.back().second = Row; else Moved.append({Row, Row});
    }
    notifiedRankSorts_ = columnSorts_;
    if (!Same || Moved.size() > 64 || Moved.size() + MovedRows > Budget) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {GridSortRole});
    else for (const auto& [First, Last] : Moved) emit dataChanged(index(First, 0), index(Last, columnCount() - 1), {GridSortRole});
}

bool CFSModel::AreFileColorsReady(const QModelIndexList& Rows) const
{
    if(fileRulesLoading_||!fileRulesError_.isEmpty())return false;
    for(const auto& Index:Rows){
        if(Index.model()!=this||Index.row()<0||Index.row()>=vecNode_.size())return false;
        const auto& Item=vecNode_[Index.row()];
        if(Item->Name_==".."||!fileColorRules_.HasRules())continue;
        const auto Input=fileRuleInput(Item);const auto Key=hc::settings::FileRuleKey::From(Input);
        const auto* Cached=fileColorCache_.object(Key);
        if(!Cached||!Cached->style_.error_.isEmpty()||(Cached->style_.validUntilUtcMs_&&Input.referenceUtcMs_>=*Cached->style_.validUntilUtcMs_))return false;
        // A row still waiting for rule values during the grace is drawn plain, not in its final look.
        if(fileRuleGrace_&&Cached->style_.pending_)return false;
    }
    return true;
}
