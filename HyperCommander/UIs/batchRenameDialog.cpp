#include "stdafx.h"
#include "fileToolsDialogs.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
/// UIs
#include "permissionDialogs.hpp"
/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/meta/tagFields.hpp"
#include "UniqueLibs/meta/companionDialog.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/columnPluginFields.hpp"
#include "UniqueLibs/jobProgressRow.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/Qt/elidedLabel.hpp"
/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/MaskEdit.h>
#include <fmwidgets/OffsetSpinBox.h>
#include <fmwidgets/RenamePlanView.h>
#include <fmwidgets/RenameSteps.h>
#include <fmstyle/StyleProps.h>
#include <fmwidgets/TokenPalette.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/WrapLayout.h>
/// 플랫폼/프레임워크 헤더파일
#include <QActionGroup>
#include <QClipboard>
#include <QDirIterator>
#include <QEventLoop>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScreen>
#include <QShortcut>
#include <QTreeWidget>
#include <QtConcurrent>

namespace hc::ui {
namespace {
using filetools::RenameRow;
using filetools::RenameStatus;
using fm::ui::MaskEdit;
using PreviewModel = fm::ui::RenamePlanModel;
using PreviewRow = fm::ui::RenamePlanRow;

// Engine groups to the presentation tones of waterColorStyle (same meaning, kept apart so neither depends on the other).
fm::ui::RenameTone ToneOf(filetools::MaskGroup Group) {
    using filetools::MaskGroup; using fm::ui::RenameTone;
    switch (Group) {
    case MaskGroup::Name: return RenameTone::Name;
    case MaskGroup::Folder: return RenameTone::Folder;
    case MaskGroup::Counter: return RenameTone::Counter;
    case MaskGroup::Date: return RenameTone::Date;
    case MaskGroup::Case: return RenameTone::Case;
    case MaskGroup::Meta: return RenameTone::Meta;
    case MaskGroup::Function: return RenameTone::Function;
    case MaskGroup::String: return RenameTone::String;
    case MaskGroup::Escape: return RenameTone::Escape;
    case MaskGroup::Replace: return RenameTone::Replace;
    case MaskGroup::Manual: return RenameTone::Manual;
    case MaskGroup::Error: return RenameTone::Error;
    case MaskGroup::Literal: break;
    }
    return RenameTone::Plain;
}
bool IsErrorRow(const RenameRow& Row) { return Row.status_ == RenameStatus::Error || Row.status_ == RenameStatus::MaskError; }
bool tagsEnabled()
{
    const auto Tags = settings::AppSettings().Read(settings::Section::General).toObject()["tags"].toObject();
    return hc::meta::TagsEnabled(Tags);
}

void loadTags(filetools::RenamePlanInput& Input, const QStringList& Fields, const QString& Config,
    quint64 Generation, std::stop_token Stop, QHash<QString,meta::FileKey>& Keys)
{
    using namespace hc::columns;
    auto Service = meta::Service::Shared(Config);
    if (!Service) return;
    auto Projection = Fields;
    if (Projection.contains("tag.resolution"))
        Projection += QStringList{"tag.photo.width","tag.photo.height","tag.video.width","tag.video.height"};
    QHash<QString,FieldValues> ByPath;
    for (int First=0; First<Input.sources_.size() && !Stop.stop_requested(); First+=256) {
        QList<meta::Request> Requests;
        for (int I=First; I<qMin<qsizetype>(First+256,Input.sources_.size()); ++I) {
            const auto& E = Input.sources_[I];
            if (Input.excluded_.contains(I) || E.directory_ || E.identity_.isEmpty()) continue;
            Requests.append({E.path_,E.identity_,E.size_,E.modified_});
        }
        const auto Tickets = Service->RequestBatch(Requests,{Projection},Stop,Generation);
        for (int I=0; I<Tickets.size(); ++I) {
            while (Tickets[I].wait_for(std::chrono::milliseconds(20))!=std::future_status::ready)
                if (Stop.stop_requested()) return;
            const auto& R = Tickets[I].get().result_;
            if (Stop.stop_requested()) return;
            if (R.state_!=meta::ReadState::Hit || R.generation_!=Generation || R.key_.path_!=Requests[I].path_) continue;
            Keys.insert(R.key_.path_,R.key_);
            ByPath.insert(R.key_.path_,TagCells(R,Fields));
        }
    }
    // PlanRename sorts its input again for counters. File order is never an ID.
    Input.column_ = [ByPath=std::move(ByPath)](const QString& Id,const filetools::Entry& Source) {
        return ByPath.value(Source.path_).value(Id,CellValue::Missing(ValueState::Error,"tag-result"));
    };
}

const QList<MaskEdit::Completion>& Completions(bool Find) {
    // Find has no case switches; raw items ([[ ]]) are not offered after '['.
    static const auto Build = [](bool Without) {
        QList<MaskEdit::Completion> List;
        for (const auto& Item : filetools::MaskCatalog()) {
            if (Item.raw_ || (Without && Item.body_.size() == 1 && QStringLiteral("ULFn").contains(Item.body_))) continue;
            List.append({Item.body_, Item.label_, Item.group_});
        }
        return List;
    };
    static const auto Mask = Build(false), ForFind = Build(true);
    return Find ? ForFind : Mask;
}

bool RestoreToolGeometry(QDialog* Dialog, const QString& Key) {
    const auto Stored = settings::AppSettings().Read(settings::Section::Options).toObject()[Key].toString();
    return !Stored.isEmpty() && Dialog->restoreGeometry(QByteArray::fromBase64(Stored.toLatin1()));
}
// Sizes saved before the default size was measured (1150 × 820 era) keep only their place: the window grows once to the
// default and is saved under the current key from then on.
constexpr auto GeometryKey = "batchRenameGeometry2";
constexpr auto LegacyGeometryKey = "batchRenameGeometry";
constexpr int RulesWidth = 300, TokensWidth = 262;     // rules: the floor; the cards' own minimum may widen it
void SaveToolGeometry(QDialog* Dialog, const QString& Key) {
    auto& Store = settings::AppSettings(); if (Store.Editing()) return;
    auto Options = Store.Read(settings::Section::Options).toObject(); Options[Key] = QString::fromLatin1(Dialog->saveGeometry().toBase64()); Store.Put(settings::Section::Options, Options);
}
QJsonObject Options() { return settings::AppSettings().Read(settings::Section::Options).toObject(); }
QString Leaf(const QString& Path) { return Path.mid(qMax(Path.lastIndexOf('/'), Path.lastIndexOf('\\')) + 1); }
QString Joined(const QList<filetools::MaskPart>& Parts) { QString Text; for (const auto& Part : Parts) Text += Part.text_; return Text; }
constexpr int RecentLimit = 10;
const QStringList& OrderNames() {
    static const QStringList Names{QObject::tr("선택한 순서"), QObject::tr("표시 순서"), QObject::tr("이름"), QObject::tr("날짜"), QObject::tr("크기"), QObject::tr("직접 정한 순서")};
    return Names;
}
QList<fm::ui::RenamePart> PartsOf(const RenameRow& Row) {
    QList<fm::ui::RenamePart> Parts;
    for (const auto& Part : Row.nameParts_) Parts.append({Part.text_, ToneOf(Part.group_)});
    if (!Row.extParts_.isEmpty()) { Parts.append({QStringLiteral("."), fm::ui::RenameTone::Plain}); for (const auto& Part : Row.extParts_) Parts.append({Part.text_, ToneOf(Part.group_)}); }
    return Parts;
}
QString StatusText(const RenameRow& Row) {
    switch (Row.status_) {
    case RenameStatus::Ok: {
        auto Warnings = Row.warnings_; QString Text = Row.numbered_ ? QObject::tr("번호 붙임") : QObject::tr("정상");
        Warnings.removeAll(QObject::tr("충돌 → 번호 붙임"));
        if (!Warnings.isEmpty()) Text += " · " + Warnings.join(QStringLiteral(" · "));
        return Text;
    }
    case RenameStatus::Unchanged: return Row.warnings_.isEmpty() ? QObject::tr("변경 없음") : QObject::tr("변경 없음 · %1").arg(Row.warnings_.join(QStringLiteral(" · ")));
    case RenameStatus::Excluded: return QObject::tr("제외");
    case RenameStatus::Skipped: return QObject::tr("건너뜀 · %1").arg(Row.error_);
    case RenameStatus::Error: case RenameStatus::MaskError: break;
    }
    return Row.error_;
}
QString ToolTipOf(const RenameRow& Row) {
    QStringList Lines;
    if (!Row.error_.isEmpty()) Lines.append(Row.error_);
    Lines.append(Row.warnings_);
    if (Row.manual_) Lines.append(QObject::tr("직접 입력한 이름 (규칙을 바꿔도 유지)"));
    return Lines.isEmpty() ? StatusText(Row) : Lines.join('\n');
}
QString PartsHtml(const RenameRow& Row) {
    QString Html;
    auto Parts = Row.nameParts_;
    if (!Row.extParts_.isEmpty()) { Parts.append({QStringLiteral("."), filetools::MaskGroup::Literal}); Parts.append(Row.extParts_); }
    for (const auto& Part : Parts) {
        const auto Text = Part.text_.toHtmlEscaped();
        if (Part.group_ == filetools::MaskGroup::Literal) Html += Text;
        else if (Part.group_ == filetools::MaskGroup::Manual) Html += QStringLiteral("<i>%1</i>").arg(Text);
        else Html += QStringLiteral("<span style=\"color:%1\">%2</span>").arg(fm::ui::renameToneColor(ToneOf(Part.group_)).name(), Text);
    }
    return Html;
}
struct Scan {
    QList<filetools::Entry> entries_;
    QSet<QString> names_;
    QString error_;
    std::vector<operations::OperationSource> archiveSources_;
};
// Names replaces the sources of the request by the entries which have these names now.
Scan ScanArchive(operations::ArchiveOperationRequest Request, const std::shared_ptr<storage::ISelectionManifest>& Selection, std::uint64_t Count,
    std::stop_token Stop, const QStringList& Names = {}) {
    Scan S;
    using namespace storage;
    OperationContext Context; Context.stopToken_ = Stop; Context.freshEnumerationMetadata_ = true;
    const auto& Folder = Request.destination_;
    const bool Remote = Folder.kind_ == LocatorKind::Plugin && remote::panel::IsRemote(Folder);
    const auto& Reader = Request.reader_;
    const auto Fail = [&](const Error& Failure) { S.error_ = hc::ui::ErrorText(Failure); return std::move(S); };
    if (Selection) {
        while (Request.sources_.size() < Count) {
            const auto Remaining = Count - Request.sources_.size();
            auto Page = Selection->Read(Request.sources_.size(), std::min<std::uint64_t>(256, Remaining), Context);
            if (!Page.HasValue()) return Fail(Page.Failure());
            if (Page.Value().entries_.empty() || Page.Value().entries_.size() > Remaining
                || (Page.Value().end_ && Page.Value().entries_.size() != Remaining))
                return Fail({ErrorCategory::StaleRevision, "selection-page-size"});
            for (auto& Entry : Page.Value().entries_) Request.sources_.push_back({std::move(Entry), Reader, {}});
        }
    }
    if (!Names.isEmpty()) {
        std::map<std::string, EntrySnapshot> Entries;
        auto Listed = Reader->Enumerate(Folder, Context).get();
        if (!Listed.HasValue()) return Fail(Listed.Failure());
        for (;;) {
            auto Page = Listed.Value()->Next(256, Context).get();
            if (!Page.HasValue()) return Fail(Page.Failure());
            if (Page.Value().entries_.empty() && !Page.Value().end_) return Fail({ErrorCategory::Internal, "archive-cursor-no-progress"});
            for (auto& Entry : Page.Value().entries_) { auto Name = Entry.name_; Entries.insert_or_assign(std::move(Name), std::move(Entry)); }
            if (Page.Value().end_) break;
        }
        Request.sources_.clear();
        for (const auto& Name : Names) {
            const auto Found = Entries.find(Name.toStdString());
            if (Found == Entries.end()) return Fail({ErrorCategory::StaleRevision, "archive-source-changed"});
            Request.sources_.push_back({Found->second, Reader, {}});
        }
    }
    auto Cursor = Reader->Enumerate(Folder, Context).get();
    if (!Cursor.HasValue()) return Fail(Cursor.Failure());
    std::map<std::string, ResourceId> Selected;
    for (const auto& Source : Request.sources_) {
        const auto& Entry = Source.entry_;
        auto Expected = Folder;
        if (Remote) {
            if (remote::Parent(Entry.locator_) != Folder)
                return Fail({ErrorCategory::InvalidRequest, "remote-source-outside-folder"});
            Expected = Entry.locator_;
        } else {
            auto& Member = Expected.nesting_.back().entry_;
            if (!Member.ends_with('/')) Member += '/';
            Member += Entry.name_;
        }
        const auto& Path = Remote ? Expected.root_ : Expected.nesting_.back().entry_;
        const auto Name = QString::fromStdString(Entry.name_);
        if (Expected != Entry.locator_ || Entry.hints_.contains("virtualArchiveRoot")
            || Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT || !filetools::NameError(Name).isEmpty()
            || !Selected.emplace(Path, Entry.id_).second)
            return Fail({ErrorCategory::InvalidRequest, "invalid-archive-batch-rename"});
    }
    for (;;) {
        auto Page = Cursor.Value()->Next(256, Context).get();
        if (!Page.HasValue()) return Fail(Page.Failure());
        if (Page.Value().entries_.empty() && !Page.Value().end_) return Fail({ErrorCategory::Internal, "archive-cursor-no-progress"});
        for (const auto& Entry : Page.Value().entries_) {
            if (Remote ? remote::Parent(Entry.locator_) != Folder : !SameArchiveContainer(Entry.locator_, Folder))
                return Fail({ErrorCategory::InvalidRequest, "invalid-batch-rename-folder"});
            const auto Key = QString::fromStdString(Entry.name_).toCaseFolded();
            if (S.names_.contains(Key)) return Fail({ErrorCategory::InvalidRequest, "archive-native-name-collision"});
            S.names_.insert(Key);
            const auto Found = Selected.find(Remote ? Entry.locator_.root_ : Entry.locator_.nesting_.back().entry_);
            if (Found != Selected.end() && Found->second == Entry.id_) Selected.erase(Found);
        }
        if (Page.Value().end_) break;
    }
    if (!Selected.empty()) return Fail({ErrorCategory::StaleRevision, "archive-source-changed"});
    for (const auto& Source : Request.sources_) {
        const auto& Entry = Source.entry_;
        QDateTime Modified;
        if (Entry.modifiedUtcMs_ && (!Entry.hints_.contains("isoHasTime") || Entry.hints_.at("isoHasTime") == "1"))
            Modified = QDateTime::fromMSecsSinceEpoch(Entry.modifiedUtcMs_);
        filetools::Entry Item;
        Item.path_ = Remote ? "/" + QString::fromStdString(Entry.name_) : QString::fromStdString(Entry.locator_.nesting_.back().entry_);
        Item.identity_ = QByteArray::fromStdString(Serialize(Entry.id_));
        Item.modified_ = Modified; Item.directory_ = Entry.directory_; Item.size_ = Entry.size_; Item.attributes_ = Entry.attributes_;
        S.entries_.append(Item);
    }
    S.archiveSources_ = std::move(Request.sources_);
    return S;
}
}

QJsonObject BatchRenameDialog::RulesToJson(const filetools::Rules& R) {
    return {{"grammar", 2}, {"name", R.name_}, {"extension", R.extension_}, {"find", R.find_}, {"replace", R.replace_}, {"regex", R.regex_},
        {"sensitive", R.caseSensitive_}, {"includeExtension", R.includeExtension_}, {"firstOnly", R.firstOnly_}, {"nameCase", R.nameCase_},
        {"extensionCase", R.extensionCase_}, {"start", R.start_}, {"step", R.step_}, {"digits", R.digits_}, {"counterOrder", R.counterOrder_},
        {"pairs", R.pairs_}, {"date", R.dateFormat_}, {"dateSource", R.dateSource_}, {"dateFallback", R.dateFallback_},
        {"dateOffset", R.dateOffsetSeconds_}, {"conflict", R.conflict_}};
}
filetools::Rules BatchRenameDialog::RulesFromJson(const QJsonObject& Raw) {
    const auto P = filetools::MigrateRenamePreset(Raw); filetools::Rules R;
    R.name_ = P.value("name").toString(R.name_); R.extension_ = P.value("extension").toString(R.extension_);
    R.find_ = P.value("find").toString(R.find_); R.replace_ = P.value("replace").toString(R.replace_);
    R.regex_ = P.value("regex").toBool(R.regex_); R.caseSensitive_ = P.value("sensitive").toBool(R.caseSensitive_);
    R.includeExtension_ = P.value("includeExtension").toBool(R.includeExtension_); R.firstOnly_ = P.value("firstOnly").toBool(R.firstOnly_);
    R.nameCase_ = qBound(0, P.value("nameCase").toInt(R.nameCase_), 3); R.extensionCase_ = qBound(0, P.value("extensionCase").toInt(R.extensionCase_), 2);
    R.start_ = P.value("start").toInt(R.start_); R.step_ = P.value("step").toInt(R.step_); R.digits_ = qBound(0, P.value("digits").toInt(R.digits_), 12);
    R.counterOrder_ = qBound(0, P.value("counterOrder").toInt(R.counterOrder_), 5); R.pairs_ = P.value("pairs").toBool(R.pairs_);
    R.dateFormat_ = P.value("date").toString(R.dateFormat_); R.dateSource_ = qBound(0, P.value("dateSource").toInt(R.dateSource_), 2);
    R.dateFallback_ = P.value("dateFallback").toBool(R.dateFallback_); R.dateOffsetSeconds_ = P.value("dateOffset").toInt(R.dateOffsetSeconds_);
    R.conflict_ = qBound(0, P.value("conflict").toInt(R.conflict_), 2);
    return R;
}

BatchRenameDialog::BatchRenameDialog(const QStringList& Paths, bool Supported, QWidget* Parent, std::shared_ptr<storage::ISelectionManifest> Selection, filetools::RenameJobController* Jobs, std::optional<ArchiveInput> Archive)
    : DialogShell(tr("다중 이름 변경"), Parent), archive_(std::move(Archive)), jobs_(Jobs ? Jobs : dynamic_cast<filetools::RenameJobController*>(permissions::Controller())), jobOwner_(jobs_ ? jobs_->RenameOwner() : nullptr) {
    const bool InArchive = archive_.has_value();
    setObjectName("hc.batchRename"); resize(1150, 820);
    SetSummary(tr("%1개 · %2").arg(Selection ? Selection->Count() : Paths.size()).arg(Paths.isEmpty() ? QString() : QDir::toNativeSeparators(QFileInfo(Paths.first()).absolutePath())));
    geometryRestored_ = RestoreToolGeometry(this, GeometryKey);
    if (!geometryRestored_) RestoreToolGeometry(this, LegacyGeometryKey);
    previewTimer_ = new QTimer(this); previewTimer_->setSingleShot(true); previewTimer_->setInterval(80);
    controls_ = new QWidget(this); auto* Layout = new QVBoxLayout(controls_); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(8);
    BodyLayout()->setSpacing(6); BodyLayout()->addWidget(controls_, 1);
    if (!InArchive && tagsEnabled()) {
        auto Fields = columns::PluginFields::Instance().Fields();
        if (!columns::PluginFields::Instance().SnapshotSource()) Fields += columns::TagFields();
        for (const auto& Field : Fields) if (Field.provider_==columns::ProviderKind::Tag) {
            auto Body = "="+Field.id_;
            if (Field.type_==columns::FieldType::Timestamp) Body += "|yyyyMMdd-HHmmss";
            tagTokens_.append({Body,Field.title_,tr("태그") + " · " + Field.group_});
        }
    }
    buildMaskRow();
    columns_ = new QBoxLayout(QBoxLayout::LeftToRight); columns_->setSpacing(12); Layout->addLayout(columns_, 1);
    buildRules(); buildPreview(); buildTokens();
    auto* Note = new QLabel(InArchive
        ? tr("압축 파일의 변경을 작업 하나로 적용합니다. 실행하면 이 자리에 진행 상태를 표시합니다.")
        : tr("최대 100,000개를 계획합니다. 작업 관리자에서 일시 중지·취소할 수 있으며 이력은 재시작 후에도 유지됩니다. 중단된 작업은 이력에서 이어 실행하거나 원래 이름으로 복구하세요."), this);
    Note->setWordWrap(true); Note->setObjectName("hc.rename.note");
    // The note and the progress share one place, so a running job moves neither the table nor the buttons.
    noteRow_ = new QStackedWidget(this); noteRow_->addWidget(Note);
    progress_ = new JobProgressRow(noteRow_, 0.4, 600); progress_->setObjectName("hc.rename.progress"); noteRow_->addWidget(progress_);
    BodyLayout()->addWidget(noteRow_);
    buildFooter(); buildHeader();
    for (auto* Button : {undoButton_, redoButton_, historyButton_}) Button->setVisible(!InArchive);
    AcceptButton()->setText(tr("이름 바꾸기(&R)")); CancelButton()->setText(tr("닫기(&C)")); SetAcceptEnabled(false);
    setControlsEnabled(false);
    setupTabOrder();
    const auto Shortcut = [this](const QKeySequence& Key, auto Slot) { auto* S = new QShortcut(Key, this); S->setContext(Qt::WindowShortcut); connect(S, &QShortcut::activated, this, Slot); };
    Shortcut(QKeySequence(Qt::Key_F6), [this] { moveZone(1); });
    Shortcut(QKeySequence(Qt::SHIFT | Qt::Key_F6), [this] { moveZone(-1); });
    Shortcut(QKeySequence(Qt::Key_F8), [this] { nextError(1); });
    Shortcut(QKeySequence(Qt::SHIFT | Qt::Key_F8), [this] { nextError(-1); });
    Shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this] { if (tokenToggle_->isEnabled()) tokenToggle_->click(); });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* Now) {
        if (!Now || Now->window() != this) return;
        for (int Zone = 0; Zone < zones_.size(); ++Zone)
            for (auto* Widget : zones_[Zone]) if (Widget && (Widget == Now || Widget->isAncestorOf(Now))) zoneFocus_[Zone] = Now;
        for (auto* Edit : {mask_, extension_, find_, replace_}) if (Edit == Now && lastInput_ != Edit) { lastInput_ = Edit; updateDescription(); }
    });
    lastInput_ = mask_;
    const auto Count = Selection ? Selection->Count() : std::uint64_t(InArchive ? archive_->request_.sources_.size() : Paths.size());
    if (!jobOwner_ || !Supported || !Count || Count > 100000) { SetMessage(tr("지원 위치에서 1~100,000개 항목을 선택하세요."), true); return; }
    if (InArchive) {
        const auto& At = archive_->request_.destination_;
        if (At.kind_ == storage::LocatorKind::Plugin) SetSummary(tr("%1개 · %2").arg(Count).arg(remote::panel::Readable(remote::panel::Path(At))));
        else SetSummary(tr("%1개 · %2 · %3").arg(Count).arg(QDir::toNativeSeparators(QString::fromStdString(At.root_)), QString::fromStdString(At.nesting_.back().entry_)));
    }
    SetMessage(tr("선택한 원본을 256개씩 확인하고 있습니다…"));
    scanStarted_ = true;
    auto* Watcher = new QFutureWatcher<Scan>(this); const auto Stop = scanStop_.get_token();
    connect(Watcher, &QFutureWatcher<Scan>::finished, this, [this, Watcher] {
        auto S = Watcher->future().takeResult(); Watcher->deleteLater();
        if (scanStop_.stop_requested()) return;
        if (!S.error_.isEmpty()) { scanFailed_ = true; SetMessage(S.error_, true); notifyAuto(); return; }
        if (archive_) archive_->request_.sources_ = std::move(S.archiveSources_);
        sources_ = std::move(S.entries_); existing_ = std::move(S.names_);
        applySelectionOrder(); computeStemLengths(); updateSummaryHeader();
        ready_ = true; setControlsEnabled(true); SetMessage({}); loadDates();
    });
    Watcher->setFuture(QtConcurrent::run([Paths, Selection, Stop, Count,
        Archive = InArchive ? std::optional(archive_->request_) : std::nullopt]() mutable {
        if (Archive) return ScanArchive(std::move(*Archive), Selection, Count, Stop);
        Scan S;
        QStringList Selected = Paths;
        if (Selection) {
            storage::OperationContext Context; Context.stopToken_ = Stop;
            for (std::uint64_t Offset = 0; Offset < Count;) {
                if (Stop.stop_requested()) return S;
                auto Page = Selection->Read(Offset, std::size_t((std::min)(std::uint64_t(256), Count-Offset)), Context);
                if (!Page.HasValue()) { S.error_ = hc::ui::ErrorText(Page.Failure()); return S; }
                if (Page.Value().entries_.empty() || Page.Value().entries_.size() > Count-Offset || Page.Value().entries_.size() > 256) { S.error_ = QObject::tr("선택 목록이 변경되었거나 페이지가 누락되었습니다."); return S; }
                for (const auto& Entry : Page.Value().entries_) {
                    if (Entry.locator_.kind_ != storage::LocatorKind::Local && Entry.locator_.kind_ != storage::LocatorKind::Smb) { S.error_ = QObject::tr("선택 항목의 공급자를 지원하지 않습니다."); return S; }
                    if (!Selection->Provider()) { S.error_ = QObject::tr("선택 공급자의 수명이 종료되었습니다."); return S; }
                    auto Current = Selection->Provider()->Stat(Entry.id_, Context).get();
                    if (!Current.HasValue() || Current.Value().id_ != Entry.id_) { S.error_ = QObject::tr("선택 후 원본이 변경되었습니다."); return S; }
                    Selected.append(QString::fromStdString(Entry.locator_.root_));
                }
                Offset += Page.Value().entries_.size();
                if (Page.Value().end_ && Offset != Count) { S.error_ = QObject::tr("전체 선택에 누락된 항목이 있습니다."); return S; }
            }
        }
        QSet<QString> Unique; QString Folder;
        for (const auto& Path : Selected) {
            if (Stop.stop_requested()) return S;
            const auto Parent = QFileInfo(Path).absolutePath(); if (Folder.isEmpty()) Folder = Parent;
            if (Parent.compare(Folder, Qt::CaseInsensitive) || Unique.contains(Path.toCaseFolded())) { S.error_ = QObject::tr("동일 폴더의 중복 없는 선택이 필요합니다."); return S; }
            Unique.insert(Path.toCaseFolded()); auto Entry = filetools::Inspect(Path);
            if (Entry.identity_.isEmpty()) { S.error_ = QObject::tr("원본 확인 실패 또는 링크 미지원: %1").arg(QDir::toNativeSeparators(Path)); return S; }
            S.entries_.append(Entry);
        }
        QDirIterator Names(Folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        while (Names.hasNext()) { if (Stop.stop_requested()) return S; Names.next(); S.names_.insert(Names.fileName().toCaseFolded()); }
        return S;
    }));
    connect(previewTimer_, &QTimer::timeout, this, [this] {
        const auto Generation = generation_; const auto Stop = planStop_.get_token(); const auto R = rules();
        filetools::RenamePlanInput Input; Input.sources_ = sources_; Input.displayOrder_ = displayOrder_; Input.manualOrder_ = manualOrder_;
        Input.excluded_ = excluded_; Input.manual_ = manual_; Input.affix_ = affix_; Input.existing_ = existing_;
        QStringList Fields;
        for (const auto* Edit : {mask_,extension_,find_,replace_})
            for (const auto& Id : programOf(Edit).Columns())
                if (columns::IsTagField(Id) && !Fields.contains(Id)) Fields.append(Id);
        const auto Config = !archive_ && !Fields.isEmpty() && tagsEnabled() ? settings::Paths().directory_ : QString{};
        auto Keys = std::make_shared<QHash<QString,meta::FileKey>>();
        if (archive_ && archive_->request_.destination_.kind_ == storage::LocatorKind::Plugin) {
            Input.parentName_ = remote::panel::LastSegment(archive_->request_.destination_,
                settings::AppSettings().CommittedObject()["connections"].toObject());
        } else if (archive_ && archive_->request_.destination_.nesting_.back().entry_ == "/") {
            const auto& Root = archive_->request_.archive_;
            Input.parentName_ = QFileInfo(QString::fromStdString(Root.nesting_.size() == 1 ? Root.root_ : Root.nesting_[Root.nesting_.size() - 2].entry_)).fileName();
        }
        using Preview = QList<RenameRow>; auto* Watcher = new QFutureWatcher<Preview>(this);
        connect(Watcher, &QFutureWatcher<Preview>::finished, this, [this, Watcher, Generation, Keys] {
            auto Rows = Watcher->future().takeResult(); Watcher->deleteLater();
            if (Generation != generation_ || !ready_ || busy_ || metadataLoading_) return;
            tagKeys_ = std::move(*Keys);
            applyPlan(std::move(Rows));
        });
        Watcher->setFuture(QtConcurrent::run([Input = std::move(Input), R, Stop, Fields, Config, Generation, Keys]() mutable {
            if (!Config.isEmpty()) loadTags(Input,Fields,Config,Generation,Stop,*Keys);
            return filetools::PlanRename(Input, R, [Stop] { return Stop.stop_requested(); });
        }));
    });
}

void BatchRenameDialog::buildMaskRow() {
    maskRow_ = new QWidget(controls_); auto* Grid = new QGridLayout(maskRow_); Grid->setContentsMargins(0, 0, 0, 0); Grid->setHorizontalSpacing(8); Grid->setVerticalSpacing(4);
    mask_ = new MaskEdit(maskRow_); mask_->setObjectName("hc.rename.mask"); mask_->setText(hc::defaults::DefaultValue("rename/name").toString());
    extension_ = new MaskEdit(maskRow_); extension_->setObjectName("hc.rename.extension"); extension_->setText(hc::defaults::DefaultValue("rename/extension").toString());
    mask_->setAccessibleName(tr("이름 마스크")); extension_->setAccessibleName(tr("확장자 마스크"));
    for (auto* Edit : {mask_, extension_}) { Edit->setMinimumWidth(40); Edit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); }
    auto* MaskLabel = new QLabel(tr("이름 마스크(&M)"), maskRow_); MaskLabel->setBuddy(mask_);
    auto* ExtensionLabel = new QLabel(tr("확장자(&E)"), maskRow_); ExtensionLabel->setBuddy(extension_);
    recent_ = new fm::ui::Button(tr("최근 ▾"), maskRow_); recent_->setObjectName("hc.rename.recent"); recent_->setAutoDefault(false);
    recent_->setToolTip(tr("최근에 쓴 마스크 (마스크 칸에서 Ctrl+↑ · Ctrl+↓)"));
    // The apply order sits beside the mask label, on its line and vertically centred; steps 2 and 3 are the rule cards' badges.
    applyOrder_ = new fm::ui::RenameStepStrip(maskRow_); applyOrder_->setObjectName("hc.rename.applyOrder"); applyOrder_->setLead(tr("적용 순서"));
    applyOrder_->setSteps({{QStringLiteral("1"), tr("마스크")}, {QStringLiteral("2"), tr("찾기·바꾸기")}, {QStringLiteral("3"), tr("대소문자")},
                           {QStringLiteral("✎"), tr("직접 입력·붙이기"), true}});
    auto* MaskHead = new QHBoxLayout; MaskHead->setSpacing(12);
    MaskHead->addWidget(MaskLabel, 0, Qt::AlignVCenter); MaskHead->addWidget(applyOrder_, 0, Qt::AlignVCenter); MaskHead->addStretch(1);
    Grid->addLayout(MaskHead, 0, 0); Grid->addWidget(ExtensionLabel, 0, 1, Qt::AlignVCenter);
    Grid->addWidget(mask_, 1, 0); Grid->addWidget(extension_, 1, 1); Grid->addWidget(recent_, 1, 2);
    Grid->setColumnStretch(0, 4); Grid->setColumnStretch(1, 1);
    auto* Line = new QHBoxLayout; Line->setSpacing(6);
    description_ = new QLabel(maskRow_); description_->setObjectName("hc.rename.description"); description_->setTextFormat(Qt::RichText);
    description_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); description_->setMinimumHeight(fontMetrics().height() + 6);
    description_->installEventFilter(this);
    fix_ = new fm::ui::Button(QString(), maskRow_); fix_->setObjectName("hc.rename.fix"); fix_->setAutoDefault(false); fix_->hide();
    Line->addWidget(description_, 1); Line->addWidget(fix_);
    Grid->addLayout(Line, 2, 0, 1, 3);
    controls_->layout()->addWidget(maskRow_);
    connect(fix_, &QPushButton::clicked, this, [this] { if (fixField_) fixField_->applyFix(fixValue_.begin_, fixValue_.end_, fixValue_.text_); });
    connect(recent_, &QPushButton::clicked, this, [this] {
        QMenu Menu(this); Menu.setObjectName("hc.rename.recentMenu"); QSet<QString> Seen;
        for (const auto& Value : Options()["renameRecent"].toArray()) {
            const auto Rule = RulesFromJson(Value.toObject()); const auto Key = Rule.name_ + '\n' + Rule.extension_;
            if (Seen.contains(Key)) continue; Seen.insert(Key);
            auto* Action = Menu.addAction(Rule.extension_ == "[E]" ? Rule.name_ : QStringLiteral("%1  ·  %2").arg(Rule.name_, Rule.extension_));
            connect(Action, &QAction::triggered, this, [this, Rule] { mask_->replaceAll(Rule.name_); extension_->replaceAll(Rule.extension_); });
        }
        if (Menu.isEmpty()) Menu.addAction(tr("최근 마스크가 없습니다"))->setEnabled(false);
        Menu.exec(recent_->mapToGlobal(QPoint(0, recent_->height())));
        (lastInput_ ? lastInput_.data() : mask_)->setFocus(Qt::OtherFocusReason);
    });
}

void BatchRenameDialog::buildRules() {
    auto* Scroll = new QScrollArea(controls_); Scroll->setObjectName("hc.rename.rulesScroll"); Scroll->setWidgetResizable(true); Scroll->setFrameShape(QFrame::NoFrame);
    Scroll->setFocusPolicy(Qt::NoFocus); Scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    rulesPanel_ = Scroll;
    auto* Panel = new QWidget(Scroll); Panel->setObjectName("hc.rename.rules"); Scroll->setWidget(Panel);
    auto* V = new QVBoxLayout(Panel); V->setContentsMargins(0, 0, 8, 0); V->setSpacing(8);
    // Four cards keep the groups apart: the apply steps carry the number of the strip beside the mask in front of the
    // title, the token settings a chip in the token's own colour after it. The cards share one label column.
    using fm::ui::RenameBadge; using fm::ui::RenameTone;
    const int LabelWidth = fontMetrics().horizontalAdvance(tr("[date] 형식(W)")) + 4;
    const auto Card = [&](const QString& Title, const char* Object, RenameBadge* Badge, const QString& Meta) {
        auto* Box = new fm::ui::Card(Title, Panel); Box->setObjectName(Object); Box->setCompact(true); Box->setMeta(Meta);
        if (Badge->kind() == RenameBadge::Kind::Token) Box->setTitleWidget(Badge); else Box->setLeadingWidget(Badge);
        // 가장 긴 레이블에 맞춰 네 카드의 입력 칸을 정렬하고 남는 폭은 미리 보기에 준다.
        auto* Grid = new QGridLayout(Box); Grid->setContentsMargins(10, fm::ui::cardform::kMargin, 10, fm::ui::cardform::kMargin);
        Grid->setHorizontalSpacing(8); Grid->setVerticalSpacing(fm::ui::cardform::kRowGap);
        Grid->setColumnMinimumWidth(0, LabelWidth); V->addWidget(Box);
        return Grid;
    };
    const auto Label = [&](const QString& Text, QWidget* Buddy) { auto* Name = new QLabel(Text, Panel); Name->setBuddy(Buddy); return Name; };
    auto* Search = Card(tr("찾기 · 바꾸기"), "hc.rename.searchCard", new RenameBadge(RenameBadge::Kind::Step, QStringLiteral("2")), tr("적용 2단계"));
    find_ = new MaskEdit(Panel); find_->setObjectName("hc.rename.find");
    replace_ = new MaskEdit(Panel); replace_->setObjectName("hc.rename.replace");
    find_->setAccessibleName(tr("찾기")); replace_->setAccessibleName(tr("바꾸기"));
    Search->addWidget(Label(tr("찾기(&F)"), find_), 0, 0); Search->addWidget(find_, 0, 1);
    Search->addWidget(Label(tr("바꾸기(&H)"), replace_), 1, 0); Search->addWidget(replace_, 1, 1);
    // 찾기 · 바꾸기 옵션 넷은 칸 열에 한 줄씩(두 칸으로 나누면 칸 열 폭에서 '대소문자 구분(A)'가 꺾인다 — 시안 12차)
    regex_ = new fm::ui::WrapCheckBox(tr("정규식(&X)"), Panel); regex_->setObjectName("hc.rename.regex");
    sensitive_ = new fm::ui::WrapCheckBox(tr("대소문자 구분(&A)"), Panel); sensitive_->setObjectName("hc.rename.sensitive");
    includeExtension_ = new fm::ui::WrapCheckBox(tr("확장자 포함(&I)"), Panel); includeExtension_->setObjectName("hc.rename.includeExtension");
    firstOnly_ = new fm::ui::WrapCheckBox(tr("첫 번째만(&1)"), Panel); firstOnly_->setObjectName("hc.rename.firstOnly");
    // 넷은 한 묶음 — 줄 사이를 띄우지 않는다(체크박스 높이 28 = 시안의 줄 간격 28)
    auto* Flags = new QVBoxLayout; Flags->setContentsMargins(0, 0, 0, 0); Flags->setSpacing(0); Search->addLayout(Flags, 2, 1);
    for (QCheckBox* Flag : {regex_, sensitive_, includeExtension_, firstOnly_}) Flags->addWidget(Flag);
    auto* Cases = Card(tr("대소문자"), "hc.rename.caseCard", new RenameBadge(RenameBadge::Kind::Step, QStringLiteral("3")), tr("적용 3단계"));
    nameCase_ = new fm::ui::SegmentedControl({tr("그대로"), tr("소문자"), tr("대문자"), tr("단어 첫 글자")}, Panel); nameCase_->setObjectName("hc.rename.nameCase");
    extensionCase_ = new fm::ui::SegmentedControl({tr("그대로"), tr("소문자"), tr("대문자")}, Panel); extensionCase_->setObjectName("hc.rename.extensionCase");
    for (auto* Control : {nameCase_, extensionCase_}) { Control->setSegmentSize(fm::ui::SegmentedControl::Small); Control->setExpanding(true); Control->setCurrentIndex(0); Control->setSingleTabStop(true); }
    Cases->addWidget(new QLabel(tr("이름"), Panel), 0, 0); Cases->addWidget(nameCase_, 0, 1);
    Cases->addWidget(new QLabel(tr("확장자"), Panel), 1, 0); Cases->addWidget(extensionCase_, 1, 1);
    // Start · step and digits · order share a line each, so the four cards fit the default height without scrolling.
    auto* Counter = Card(tr("번호"), "hc.rename.counterCard", new RenameBadge(QStringLiteral("[C]"), RenameTone::Counter), tr("토큰 설정"));
    start_ = new QSpinBox(Panel); step_ = new QSpinBox(Panel); digits_ = new QSpinBox(Panel);
    start_->setRange(0, 100000000); step_->setRange(0, 100000); digits_->setRange(0, 12); digits_->setSpecialValueText(tr("자동"));
    start_->setValue(hc::defaults::DefaultValue("rename/start").toInt()); step_->setValue(hc::defaults::DefaultValue("rename/step").toInt()); digits_->setValue(hc::defaults::DefaultValue("rename/digits").toInt());
    start_->setObjectName("hc.rename.start"); step_->setObjectName("hc.rename.step"); digits_->setObjectName("hc.rename.digits");
    counterOrder_ = new QComboBox(Panel); counterOrder_->setObjectName("hc.rename.counterOrder"); counterOrder_->addItems(OrderNames());
    counterOrder_->setCurrentIndex(hc::defaults::DefaultValue("rename/counterOrder").toInt());
    counterOrder_->setToolTip(tr("[C] 번호를 매기는 순서. 기본은 파일 패널에서 고른 순서입니다."));
    // The order combo keeps its longest item whole (the column widens for it); the spin boxes take what is left.
    counterOrder_->setSizeAdjustPolicy(QComboBox::AdjustToContents); counterOrder_->setMinimumWidth(counterOrder_->sizeHint().width());
    // The spin boxes' hints follow their ranges (nine digits); the columns share the card's width instead.
    for (QSpinBox* Field : {start_, step_, digits_}) { Field->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); Field->setMinimumWidth(56); }
    pairs_ = new fm::ui::WrapCheckBox(tr("확장자만 다른 파일은 같은 번호(&J)"), Panel); pairs_->setObjectName("hc.rename.pairs"); pairs_->setChecked(hc::defaults::DefaultValue("rename/pairs").toBool());
    Counter->addWidget(Label(tr("시작(&B)"), start_), 0, 0); Counter->addWidget(start_, 0, 1); Counter->addWidget(Label(tr("증가(&G)"), step_), 0, 2); Counter->addWidget(step_, 0, 3);
    Counter->addWidget(Label(tr("자릿수(&D)"), digits_), 1, 0); Counter->addWidget(digits_, 1, 1); Counter->addWidget(Label(tr("순서(&O)"), counterOrder_), 1, 2); Counter->addWidget(counterOrder_, 1, 3);
    Counter->addWidget(pairs_, 2, 1, 1, 3); Counter->setColumnStretch(1, 1); Counter->setColumnStretch(3, 1);
    auto* Dates = Card(tr("날짜 · 시간"), "hc.rename.dateCard", new RenameBadge(QStringLiteral("[Y] [M] [D] [date]"), RenameTone::Date), tr("토큰 설정"));
    dateSource_ = new QComboBox(Panel); dateSource_->setObjectName("hc.rename.dateSource"); dateSource_->addItem(tr("수정한 날짜"));
    if (!archive_) { dateSource_->addItem(tr("촬영한 날짜(EXIF · JPEG/TIFF)")); dateSource_->addItem(tr("만든 날짜")); }
    dateSource_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); dateSource_->setMinimumContentsLength(10);
    dateFallback_ = new fm::ui::WrapCheckBox(tr("촬영 날짜가 없으면 수정한 날짜(&K)"), Panel); dateFallback_->setObjectName("hc.rename.dateFallback");
    dateFallback_->setChecked(hc::defaults::DefaultValue("rename/dateFallback").toBool()); dateFallback_->setEnabled(false);
    dateOffset_ = new fm::ui::OffsetSpinBox(Panel); dateOffset_->setObjectName("hc.rename.dateOffset");
    date_ = new QLineEdit(hc::defaults::DefaultValue("rename/date").toString(), Panel); date_->setObjectName("hc.rename.date");
    Dates->addWidget(Label(tr("기준(&T)"), dateSource_), 0, 0); Dates->addWidget(dateSource_, 0, 1);
    Dates->addWidget(dateFallback_, 1, 1);
    Dates->addWidget(Label(tr("보정(&Z)"), dateOffset_), 2, 0); Dates->addWidget(dateOffset_, 2, 1);
    Dates->addWidget(Label(tr("[date] 형식(&W)"), date_), 3, 0); Dates->addWidget(date_, 3, 1);
    V->addStretch();
    columns_->addWidget(rulesPanel_);
    // The fields only paint; each edit is compiled here and its spans handed back.
    for (auto* Edit : {mask_, extension_, find_, replace_}) {
        connect(Edit, &QLineEdit::textChanged, this, [this, Edit] { compileField(Edit); preview(); updateDescription(); });
        connect(Edit, &MaskEdit::hintChanged, this, [this] { updateDescription(); });
        compileField(Edit);
    }
    connect(regex_, &QCheckBox::toggled, this, [this] { compileField(find_); compileField(replace_); updateDescription(); });
    for (auto* Box : {regex_, sensitive_, includeExtension_, firstOnly_, pairs_, dateFallback_}) connect(Box, &QCheckBox::toggled, this, [this] { preview(); });
    for (auto* Control : {nameCase_, extensionCase_}) connect(Control, &fm::ui::SegmentedControl::currentIndexChanged, this, [this] { preview(); });
    for (auto* Spin : {start_, step_, digits_, dateOffset_}) connect(Spin, &QSpinBox::valueChanged, this, [this] { preview(); });
    connect(date_, &QLineEdit::textChanged, this, [this] { preview(); });
    connect(counterOrder_, &QComboBox::currentIndexChanged, this, [this](int Index) {
        orderButton_->setText(tr("번호 순서: %1 ▾").arg(OrderNames().value(Index))); updateSummaryHeader(); preview();
    });
    connect(dateSource_, &QComboBox::currentIndexChanged, this, [this](int Index) { dateFallback_->setEnabled(Index == 1); if (!applying_) loadDates(); });
}

void BatchRenameDialog::buildPreview() {
    previewPanel_ = new QWidget(controls_); previewPanel_->setObjectName("hc.rename.previewPanel");
    auto* V = new QVBoxLayout(previewPanel_); V->setContentsMargins(0, 0, 0, 0); V->setSpacing(6);
    auto* Bar = new fm::ui::WrapLayout; V->addLayout(Bar);
    filter_ = new fm::ui::SegmentedControl({tr("전체"), tr("변경"), tr("오류"), tr("경고"), tr("변경 없음")}, previewPanel_); filter_->setObjectName("hc.rename.filter");
    filter_->setSegmentSize(fm::ui::SegmentedControl::Small); filter_->setCurrentIndex(0); filter_->setSingleTabStop(true);
    nextError_ = new fm::ui::Button(tr("다음 오류 (F8)"), previewPanel_); nextError_->setObjectName("hc.rename.nextError"); nextError_->setAutoDefault(false);
    modes_ = new fm::ui::SegmentedControl({tr("1줄"), tr("2줄"), tr("자동")}, previewPanel_); modes_->setObjectName("hc.rename.mode");
    modes_->setSegmentSize(fm::ui::SegmentedControl::Small); modes_->setCurrentIndex(2); modes_->setSingleTabStop(true);
    orderButton_ = new fm::ui::Button(tr("번호 순서: %1 ▾").arg(OrderNames().value(hc::defaults::DefaultValue("rename/counterOrder").toInt())), previewPanel_);
    orderButton_->setObjectName("hc.rename.orderMenu"); orderButton_->setAutoDefault(false);
    // 같은 Small 변형도 일반 버튼과 세그먼트의 높이가 테마마다 다르다.
    for (auto* Button : {nextError_, orderButton_}) {
        fm::style::setSmall(Button);
        Button->setFont(filter_->button(0)->font());
        Button->setFixedHeight(filter_->sizeHint().height());
    }
    Bar->addWidget(filter_); Bar->addWidget(nextError_); Bar->addWidget(modes_); Bar->addWidget(orderButton_);
    comparison_ = new fm::ui::RenamePlanView(previewPanel_); comparison_->setObjectName("hc.rename.preview"); comparison_->setMinimumHeight(120);
    comparison_->planModel()->setPartsProvider([this](int Key) { const auto* Row = planRowOf(Key); return Row ? PartsOf(*Row) : QList<fm::ui::RenamePart>{}; });
    comparison_->planModel()->setStatusProvider([this](int Key) { const auto* Row = planRowOf(Key); return Row ? StatusText(*Row) : QString(); });
    comparison_->planModel()->setToolTipProvider([this](int Key) { const auto* Row = planRowOf(Key); return Row ? ToolTipOf(*Row) : QString(); });
    comparison_->setAccessibleName(tr("미리보기: Space 빼기 · Alt+↑↓ 순서 · F4 고치기"));
    V->addWidget(comparison_, 1);
    auto* Bottom = new QHBoxLayout; V->addLayout(Bottom);
    summary_ = new hc::qt::ElidedLabel(previewPanel_); summary_->setObjectName("hc.rename.summary"); Bottom->addWidget(summary_, 1);
    nameList_ = new fm::ui::Button(tr("이름 목록 ▾"), previewPanel_); nameList_->setObjectName("hc.rename.nameList"); nameList_->setAutoDefault(false); Bottom->addWidget(nameList_);
    columns_->addWidget(previewPanel_, 1);
    connect(filter_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) {
        const int Keep = comparison_->currentKey(); comparison_->planModel()->setFilter(PreviewModel::Filter(qBound(0, Index, 4)));
        if (Keep >= 0) comparison_->selectKey(Keep);
    });
    connect(nextError_, &QPushButton::clicked, this, [this] { nextError(1); });
    connect(modes_, &fm::ui::SegmentedControl::currentIndexChanged, comparison_, &fm::ui::RenamePlanView::setMode);
    const auto OrderMenu = [this](const QPoint& At) {
        QMenu Menu(this); Menu.setObjectName("hc.rename.orderMenuPopup"); auto* Group = new QActionGroup(&Menu);
        for (int I = 0; I < OrderNames().size(); ++I) {
            auto* Action = Menu.addAction(OrderNames()[I]); Action->setCheckable(true); Action->setChecked(I == counterOrder_->currentIndex()); Group->addAction(Action);
            connect(Action, &QAction::triggered, this, [this, I] { setCounterOrder(I); });
        }
        Menu.exec(At);
    };
    connect(orderButton_, &QPushButton::clicked, this, [this, OrderMenu] { OrderMenu(orderButton_->mapToGlobal(QPoint(0, orderButton_->height()))); orderButton_->setFocus(Qt::OtherFocusReason); });
    connect(comparison_, &fm::ui::RenamePlanView::orderMenuRequested, this, OrderMenu);
    connect(comparison_, &fm::ui::RenamePlanView::nameOrderRequested, this, [this] { setCounterOrder(int(filetools::CounterOrder::Name)); });
    connect(comparison_, &fm::ui::RenamePlanView::moveRequested, this, [this](int Source, int Delta) { moveRow(Source, Delta); });
    connect(comparison_, &fm::ui::RenamePlanView::returnRequested, this, [this] { (lastInput_ ? lastInput_.data() : mask_)->setFocus(Qt::OtherFocusReason); });
    connect(comparison_, &fm::ui::RenamePlanView::currentKeyChanged, this, [this] { updateDescription(); updateTokens(); });
    connect(comparison_->planModel(), &PreviewModel::includeToggled, this, [this](int Source) {
        if (excluded_.contains(Source)) excluded_.remove(Source); else excluded_.insert(Source);
        preview();
    });
    connect(comparison_->planModel(), &PreviewModel::edited, this, [this](int Source, const QString& Name, int Mode) {
        QTimer::singleShot(0, this, [this, Source, Name, Mode] { exampleEdit(Source, Name, Mode); });
    });
    connect(nameList_, &QPushButton::clicked, this, [this] { showNameListMenu(); });
}

void BatchRenameDialog::buildTokens() {
    tokenPanel_ = new QWidget(controls_); tokenPanel_->hide(); tokenPanel_->setObjectName("hc.rename.tokenPanel");
    auto* V = new QVBoxLayout(tokenPanel_); V->setContentsMargins(0, 0, 0, 0); V->setSpacing(6);
    auto* Title = new QLabel(tr("토큰 · 누르면 마지막 입력 칸에 넣기"), tokenPanel_); Title->setWordWrap(true); V->addWidget(Title);
    tokens_ = new fm::ui::TokenPalette(tokenPanel_); V->addWidget(tokens_, 1);
    tokens_->filterEdit()->setObjectName("hc.rename.tokenFilter"); tokens_->tokenTree()->setObjectName("hc.rename.tokens");
    tokens_->tokenTree()->header()->setDefaultAlignment(Qt::AlignCenter);
    tokens_->rangePicker()->setObjectName("hc.rename.range"); tokens_->fromEndBox()->setObjectName("hc.rename.rangeFromEnd");
    tokens_->insertButton()->setObjectName("hc.rename.rangeInsert"); tokens_->rangeInfo()->setObjectName("hc.rename.rangeInfo");
    QList<fm::ui::TokenPalette::Item> Items;
    for (const auto& Item : filetools::MaskCatalog()) Items.append({Item.body_, Item.raw_ ? Item.body_ : '[' + Item.body_ + ']', Item.label_, Item.group_, Item.raw_});
    for (const auto& Item : tagTokens_) Items.append({Item.body_,'['+Item.body_+']',Item.label_,Item.group_,false});
    tokens_->setItems(Items);
    tokens_->rangePicker()->setFormatter(&filetools::MaskRangeToken);
    tokens_->setValueProvider([this](const fm::ui::TokenPalette::Item& Item) -> QString {
        if (sampleEntry_.path_.isEmpty()) return {};
        if (Item.raw) return Item.body == QStringLiteral("[[") ? QStringLiteral("[") : QStringLiteral("]");
        filetools::MaskRow Row; Row.entry_ = &sampleEntry_;
        const auto Name = Leaf(sampleEntry_.path_); const auto Dot = sampleEntry_.directory_ ? -1 : Name.lastIndexOf('.');
        Row.stem_ = Dot >= 0 ? Name.left(Dot) : Name; Row.extension_ = Dot >= 0 ? Name.mid(Dot + 1) : QString();
        return filetools::EvaluateTokenText(Item.body, Row, sampleEnvironment_);
    });
    columns_->addWidget(tokenPanel_);
    connect(tokens_, &fm::ui::TokenPalette::insertRequested, this, [this](const QString& Body, bool Raw, bool Stay) {
        auto* Target = lastInput_ ? lastInput_.data() : mask_;
        auto* From = QApplication::focusWidget();
        Target->insertToken(Body, Raw);
        if (Stay && From) From->setFocus(Qt::OtherFocusReason);
    });
}

void BatchRenameDialog::buildFooter() {
    undoButton_ = new fm::ui::Button(tr("되돌리기(&U)"), this); redoButton_ = new fm::ui::Button(tr("다시 실행(&Y)"), this);
    historyButton_ = new fm::ui::Button(tr("이력(&L)"), this);
    undoButton_->setObjectName("hc.rename.undo"); redoButton_->setObjectName("hc.rename.redo"); historyButton_->setObjectName("hc.rename.history");
    undoButton_->setToolTip(tr("마지막 이름 변경 되돌리기")); historyButton_->setToolTip(tr("이름 변경 이력"));
    for (auto* Button : {undoButton_, redoButton_, historyButton_}) Button->setAutoDefault(false);
    undoButton_->setEnabled(false); redoButton_->setEnabled(false);
    connect(undoButton_, &QPushButton::clicked, this, [this] { run(true); }); connect(redoButton_, &QPushButton::clicked, this, [this] { run(true); });
    connect(historyButton_, &QPushButton::clicked, this, [this] { RenameHistoryDialog History(jobs_, this); History.exec(); if (onChanged_) onChanged_(); });
    conflict_ = new QComboBox(this); conflict_->setObjectName("hc.rename.conflict");
    conflict_->addItems({tr("충돌·오류: 막기"), tr("충돌은 번호 붙이기"), tr("오류 행 건너뛰기")});
    conflict_->setCurrentIndex(hc::defaults::DefaultValue("rename/conflict").toInt());
    conflict_->setToolTip(tr("막기: 충돌·오류가 있으면 실행하지 않습니다.\n번호 붙이기: 겹치는 이름 뒤에 (2), (3)…을 붙입니다. 다른 오류는 계속 막습니다.\n건너뛰기: 오류 행은 원래 이름을 유지합니다."));
    conflict_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); conflict_->setMinimumContentsLength(9);
    connect(conflict_, &QComboBox::currentIndexChanged, this, [this] { preview(); });
    background_ = AddBackgroundButton("hc.rename.background", [this] {
        if (!busy_) run(false, true);
        else if (jobOwner_ && !jobId_.empty() && jobs_->BackgroundRename(jobId_)) QDialog::accept();
    });
    auto* Footer = FooterLayout();
    Footer->removeWidget(background_);
    Footer->insertWidget(0, undoButton_); Footer->insertWidget(1, redoButton_); Footer->insertWidget(2, historyButton_);
    // 충돌 처리 · 백그라운드로는 바닥 단추 묶음(종이색: 닫기 · 이름 바꾸기, 시안 hc-30 .df) 바로 앞
    const int Accept = std::min(Footer->indexOf(AcceptButton()), Footer->indexOf(CancelButton()));
    Footer->insertWidget(Accept, conflict_); Footer->insertWidget(Accept + 1, background_);
}

void BatchRenameDialog::buildHeader() {
    auto* Box = new QWidget(this); Box->setObjectName("hc.rename.header"); auto* H = new QHBoxLayout(Box); H->setContentsMargins(0, 0, 0, 0); H->setSpacing(6);
    preset_ = new QComboBox(Box); preset_->setEditable(true); preset_->setInsertPolicy(QComboBox::NoInsert); preset_->setObjectName("hc.rename.preset");
    preset_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); preset_->setMinimumContentsLength(12);
    preset_->lineEdit()->setPlaceholderText(tr("프리셋")); preset_->setAccessibleName(tr("프리셋: 고르면 바로 적용"));
    preset_->installEventFilter(this); preset_->lineEdit()->installEventFilter(this);
    presetState_ = new QLabel(tr("• 수정됨"), Box); presetState_->setObjectName("hc.rename.presetState"); presetState_->hide();
    presetMenu_ = new fm::ui::Button(tr("프리셋 ▾"), Box); presetMenu_->setObjectName("hc.rename.presetMenu"); presetMenu_->setAutoDefault(false);
    tokenToggle_ = new fm::ui::Button(tr("토큰 패널"), Box); tokenToggle_->setObjectName("hc.rename.tokenToggle"); tokenToggle_->setCheckable(true);
    tokenToggle_->setAutoDefault(false); tokenToggle_->setToolTip(tr("토큰 패널 보이기 · 숨기기 (Ctrl+Shift+T)"));
    H->addWidget(preset_); H->addWidget(presetState_); H->addWidget(presetMenu_); H->addWidget(tokenToggle_);
    AddHeaderWidget(Box);
    auto* Menu = new QMenu(presetMenu_); Menu->setObjectName("hc.rename.presetMenuPopup");
    const auto Add = [&](const QString& Text, const char* Object) { auto* Action = Menu->addAction(Text); Action->setObjectName(Object); return Action; };
    auto* Save = Add(tr("이 이름으로 저장(&S)"), "hc.rename.presetSave");
    auto* Overwrite = Add(tr("덮어쓰기(&O)"), "hc.rename.presetOverwrite");
    auto* Delete = Add(tr("삭제(&D)"), "hc.rename.presetDelete");
    auto* Favorite = Add(tr("즐겨찾기(&F)"), "hc.rename.presetFavorite"); Favorite->setCheckable(true);
    auto* Group = Add(tr("그룹 지정…(&G)"), "hc.rename.presetGroup");
    Menu->addSeparator();
    auto* Import = Add(tr("가져오기…(&I)"), "hc.rename.presetImport");
    auto* Export = Add(tr("내보내기…(&E)"), "hc.rename.presetExport");
    Menu->addSeparator();
    auto* Last = Add(tr("마지막 규칙 다시 적용(&L)"), "hc.rename.lastRule");
    auto* Recent = Menu->addMenu(tr("최근 규칙(&R)")); Recent->setObjectName("hc.rename.recentRules");
    Menu->addSeparator();
    auto* Copy = Add(tr("명령으로 복사 (오른쪽 메뉴 · 자동화용)(&C)"), "hc.rename.copyCommand");
    presetMenu_->setMenu(Menu);
    const auto CurrentName = [this] {
        const int Index = preset_->currentIndex();
        if (Index >= 0 && preset_->itemText(Index) == preset_->currentText()) return preset_->itemData(Index).toString();
        return preset_->currentText().trimmed();
    };
    connect(Menu, &QMenu::aboutToShow, this, [this, CurrentName, Overwrite, Delete, Favorite, Group, Last, Recent, Copy] {
        const auto Presets = Options()["renamePresets"].toObject(); const auto Name = CurrentName();
        const bool Exists = Presets.contains(Name);
        Overwrite->setEnabled(Exists); Delete->setEnabled(Exists); Favorite->setEnabled(Exists); Group->setEnabled(Exists);
        Favorite->setChecked(Exists && Presets[Name].toObject()["favorite"].toBool());
        const auto History = Options()["renameRecent"].toArray(); Last->setEnabled(!History.isEmpty());
        Recent->clear();
        for (int I = 0; I < History.size(); ++I) {
            const auto Rule = RulesFromJson(History[I].toObject());
            QString Text = Rule.name_; if (Rule.extension_ != "[E]") Text += "  ·  " + Rule.extension_;
            if (!Rule.find_.isEmpty()) Text += QStringLiteral("  ·  %1 → %2").arg(Rule.find_, Rule.replace_);
            auto* Action = Recent->addAction(Text);
            connect(Action, &QAction::triggered, this, [this, Rule] { applyRules(Rule); loadedPreset_ = {}; updatePresetState(); });
        }
        Recent->setEnabled(!History.isEmpty()); Copy->setEnabled(ready_);
    });
    connect(Save, &QAction::triggered, this, [this] { savePreset(false); });
    connect(Overwrite, &QAction::triggered, this, [this] { savePreset(true); });
    connect(Delete, &QAction::triggered, this, [this, CurrentName] {
        auto& Store = hc::settings::AppSettings(); if (Store.Editing()) { SetMessage(tr("설정 편집을 닫은 뒤 삭제하세요."), true); return; }
        auto All = Store.Read(hc::settings::Section::Options).toObject(); auto Presets = All["renamePresets"].toObject(); Presets.remove(CurrentName()); All["renamePresets"] = Presets;
        if (!Store.Put(hc::settings::Section::Options, All)) { Store.Reload(); SetMessage(tr("프리셋 삭제 실패. 디스크 설정을 다시 읽었습니다."), true); return; }
        loadedPreset_ = {}; reloadPresets(); preset_->setEditText({}); updatePresetState(); SetMessage(tr("프리셋을 삭제했습니다."));
    });
    const auto Modify = [this, CurrentName](const std::function<void(QJsonObject&)>& Change) {
        auto& Store = hc::settings::AppSettings(); if (Store.Editing()) { SetMessage(tr("설정 편집을 닫은 뒤 바꾸세요."), true); return; }
        auto All = Store.Read(hc::settings::Section::Options).toObject(); auto Presets = All["renamePresets"].toObject(); const auto Name = CurrentName();
        auto Preset = Presets[Name].toObject(); Change(Preset); Presets[Name] = Preset; All["renamePresets"] = Presets;
        if (!Store.Put(hc::settings::Section::Options, All)) { Store.Reload(); SetMessage(tr("프리셋 저장 실패. 디스크 설정을 다시 읽었습니다."), true); return; }
        reloadPresets(Name);
    };
    connect(Favorite, &QAction::triggered, this, [Modify](bool On) { Modify([On](QJsonObject& P) { P["favorite"] = On; }); });
    connect(Group, &QAction::triggered, this, [this, Modify, CurrentName] {
        bool Ok = false; const auto Current = Options()["renamePresets"].toObject()[CurrentName()].toObject()["group"].toString();
        const auto Text = QInputDialog::getText(this, tr("프리셋 그룹"), tr("그룹 이름 (비우면 그룹 없음)"), QLineEdit::Normal, Current, &Ok);
        if (Ok) Modify([Text](QJsonObject& P) { if (Text.trimmed().isEmpty()) P.remove("group"); else P["group"] = Text.trimmed(); });
        presetMenu_->setFocus(Qt::OtherFocusReason);
    });
    connect(Import, &QAction::triggered, this, [this] {
        const auto Path = QFileDialog::getOpenFileName(this, tr("프리셋 가져오기"), {}, tr("JSON (*.json)")); if (Path.isEmpty()) return;
        QFile File(Path); if (!File.open(QIODevice::ReadOnly)) { SetMessage(tr("파일을 열 수 없습니다."), true); return; }
        const auto Document = QJsonDocument::fromJson(File.readAll()); auto Source = Document.object();
        if (Source.contains("renamePresets")) Source = Source["renamePresets"].toObject();
        auto& Store = hc::settings::AppSettings(); if (Store.Editing()) { SetMessage(tr("설정 편집을 닫은 뒤 가져오세요."), true); return; }
        auto All = Store.Read(hc::settings::Section::Options).toObject(); auto Presets = All["renamePresets"].toObject(); int Count = 0;
        for (auto It = Source.begin(); It != Source.end(); ++It) if (It.value().isObject() && !It.key().trimmed().isEmpty()) { Presets[It.key().trimmed()] = filetools::MigrateRenamePreset(It.value().toObject()); ++Count; }
        All["renamePresets"] = Presets;
        if (!Count || !Store.Put(hc::settings::Section::Options, All)) { SetMessage(Count ? tr("프리셋 저장 실패.") : tr("가져올 프리셋이 없습니다."), true); return; }
        reloadPresets(); SetMessage(tr("프리셋 %1개를 가져왔습니다.").arg(Count));
    });
    connect(Export, &QAction::triggered, this, [this] {
        const auto Path = QFileDialog::getSaveFileName(this, tr("프리셋 내보내기"), QStringLiteral("rename-presets.json"), tr("JSON (*.json)")); if (Path.isEmpty()) return;
        QFile File(Path);
        if (!File.open(QIODevice::WriteOnly | QIODevice::Truncate) || File.write(QJsonDocument(QJsonObject{{"version", 1}, {"renamePresets", Options()["renamePresets"].toObject()}}).toJson()) < 0)
            SetMessage(tr("파일을 쓸 수 없습니다."), true);
        else SetMessage(tr("프리셋을 내보냈습니다."));
    });
    connect(Last, &QAction::triggered, this, [this] { ApplyPreset(QStringLiteral("!last")); });
    connect(Copy, &QAction::triggered, this, [this, CurrentName] {
        const auto Name = CurrentName(); const bool Saved = Options()["renamePresets"].toObject().contains(Name) && presetState_->isHidden();
        const auto Preset = Saved ? Name : QStringLiteral("!last");
        const QJsonObject Item{{"id", QStringLiteral("rename-%1").arg(Saved ? Name : QStringLiteral("last"))}, {"label", tr("다중 이름 변경 · %1").arg(Saved ? Name : tr("마지막 규칙"))},
            {"command", "hc.file.batchRename"}, {"parameters", QJsonObject{{"preset", Preset}}}};
        QGuiApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(Item).toJson(QJsonDocument::Indented)));
        SetMessage(Saved ? tr("오른쪽 메뉴 · 자동화 항목을 복사했습니다. 프리셋 “%1”로 대화상자 없이 실행합니다.").arg(Name)
                         : tr("저장한 프리셋이 아니라 마지막 규칙(preset=!last)으로 복사했습니다."));
    });
    connect(preset_, &QComboBox::activated, this, [this](int Index) { if (Index >= 0) ApplyPreset(preset_->itemData(Index).toString()); });
    connect(tokenToggle_, &QPushButton::toggled, this, [this] { updateLayout(); });
    reloadPresets();
    const auto History = Options()["renameRecent"].toArray(); QStringList Names, Extensions, Finds, Replaces;
    for (const auto& Value : History) {
        const auto Rule = RulesFromJson(Value.toObject());
        if (!Names.contains(Rule.name_)) Names.append(Rule.name_);
        if (!Extensions.contains(Rule.extension_)) Extensions.append(Rule.extension_);
        if (!Rule.find_.isEmpty() && !Finds.contains(Rule.find_)) Finds.append(Rule.find_);
        if (!Rule.replace_.isEmpty() && !Replaces.contains(Rule.replace_)) Replaces.append(Rule.replace_);
    }
    mask_->setRecent(Names); extension_->setRecent(Extensions); find_->setRecent(Finds); replace_->setRecent(Replaces);
}

void BatchRenameDialog::setupTabOrder() {
    QList<QWidget*> Header{preset_, presetMenu_, tokenToggle_};
    QList<QWidget*> Mask{mask_, extension_, recent_, fix_};
    QList<QWidget*> Rules{find_, replace_, regex_, sensitive_, includeExtension_, firstOnly_};
    for (auto* Button : nameCase_->segmentButtons()) Rules.append(Button);
    for (auto* Button : extensionCase_->segmentButtons()) Rules.append(Button);
    Rules += QList<QWidget*>{start_, step_, digits_, counterOrder_, pairs_, dateSource_, dateFallback_, dateOffset_, date_};
    QList<QWidget*> Preview; for (auto* Button : filter_->segmentButtons()) Preview.append(Button);
    Preview.append(nextError_); for (auto* Button : modes_->segmentButtons()) Preview.append(Button);
    Preview += QList<QWidget*>{orderButton_, comparison_, nameList_};
    QList<QWidget*> Tokens{tokens_->filterEdit(), tokens_->tokenTree(), tokens_->rangePicker(), tokens_->fromEndBox(), tokens_->insertButton()};
    QList<QWidget*> Footer{undoButton_, redoButton_, historyButton_, conflict_, background_, AcceptButton(), CancelButton()};
    zones_ = {Header, Mask, Rules, Preview, Tokens, Footer};
    const auto Chain = Mask + Rules + Preview + Tokens + Footer + Header;
    for (int I = 0; I + 1 < Chain.size(); ++I) QWidget::setTabOrder(Chain[I], Chain[I + 1]);
    // Only these stops take Tab, so Tab and Shift+Tab cycle inside them (40 → 1). Closing the cycle with
    // setTabOrder(last, first) would move the first stop and break 1 → 2. Caption buttons stay mouse-only
    // (the header band has Alt+Space).
    for (auto* Widget : findChildren<QWidget*>()) {
        if (!(Widget->focusPolicy() & Qt::TabFocus) || Widget->isWindow()) continue;
        bool Listed = false; for (auto* Stop : Chain) if (Stop == Widget || Stop->isAncestorOf(Widget)) { Listed = true; break; }
        if (!Listed) Widget->setFocusPolicy(Widget->focusPolicy() & Qt::ClickFocus ? Qt::ClickFocus : Qt::NoFocus);
    }}

void BatchRenameDialog::moveZone(int Delta) {
    auto* Focus = QApplication::focusWidget(); const int Count = int(zones_.size()); int Current = 1;
    for (int Zone = 0; Zone < Count; ++Zone) for (auto* Widget : zones_[Zone]) if (Widget && Focus && (Widget == Focus || Widget->isAncestorOf(Focus))) Current = Zone;
    const auto Usable = [](QWidget* Widget) { return Widget && Widget->isVisible() && Widget->isEnabled() && (Widget->focusPolicy() & Qt::TabFocus); };
    for (int Step = 1; Step <= Count; ++Step) {
        const int Zone = ((Current + Delta * Step) % Count + Count) % Count;
        QWidget* Target = zoneFocus_.value(Zone);
        if (!Usable(Target)) { Target = nullptr; for (auto* Widget : zones_[Zone]) if (Usable(Widget)) { Target = Widget; break; } }
        if (Target) { Target->setFocus(Qt::OtherFocusReason); return; }
    }
}

void BatchRenameDialog::updateLayout() {
    const int Width = width(); const bool Narrow = Width < 760;
    columns_->setDirection(Narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    if (Narrow) { rulesPanel_->setMinimumWidth(0); rulesPanel_->setMaximumWidth(QWIDGETSIZE_MAX); rulesPanel_->setMaximumHeight(240); tokenPanel_->setMinimumWidth(0); tokenPanel_->setMaximumWidth(QWIDGETSIZE_MAX); tokenPanel_->setMaximumHeight(300); }
    else {
        // The cards' minimum (labels, the four-part case switch, the start/step line) sets the column so nothing is cut,
        // also when a capped window shows the scroll bar (it takes its whole width from the viewport).
        auto* Rules = static_cast<QScrollArea*>(rulesPanel_);
        const int Need = Rules->widget()->minimumSizeHint().width() + Rules->verticalScrollBar()->sizeHint().width() + 2 * Rules->frameWidth();
        rulesPanel_->setFixedWidth(qMax(RulesWidth, Need)); rulesPanel_->setMaximumHeight(QWIDGETSIZE_MAX);
        tokenPanel_->setFixedWidth(TokensWidth); tokenPanel_->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    const bool Tokens = tokenToggle_->isChecked();
    applyOrder_->setVisible(Width >= 980);     // beside the mask label only while the mask column has room for it
    tokenPanel_->setVisible(Tokens);
    const bool Compact = Width < 900;
    undoButton_->setText(Compact ? QStringLiteral("↶") : tr("되돌리기(&U)")); redoButton_->setText(Compact ? QStringLiteral("↷") : tr("다시 실행(&Y)"));
    if (Tokens) updateTokens();
}
void BatchRenameDialog::resizeEvent(QResizeEvent* Event) { DialogShell::resizeEvent(Event); updateLayout(); }

void BatchRenameDialog::setControlsEnabled(bool Enabled) {
    controls_->setEnabled(Enabled);
    for (QWidget* Widget : {static_cast<QWidget*>(preset_), static_cast<QWidget*>(presetMenu_), static_cast<QWidget*>(conflict_)}) Widget->setEnabled(Enabled);
    // The scan may finish after showEvent. A rename also moves focus
    // to the job buttons until editing becomes available again.
    if (Enabled) {
        mask_->setFocus(Qt::OtherFocusReason);
        mask_->deselect();
        mask_->end(false);
    }
}

void BatchRenameDialog::showEvent(QShowEvent* Event) {
    DialogShell::showEvent(Event);
    if (!defaultSized_) { defaultSized_ = true; if (!geometryRestored_) fitDefaultSize(); }
    const auto Area = screen()->availableGeometry();
    resize(size().boundedTo(Area.size() - (frameGeometry().size() - size())));
    const auto Frame = frameGeometry();
    move(qBound(Area.left(), Frame.left(), qMax(Area.left(), Area.right() - Frame.width() + 1)),
         qBound(Area.top(), Frame.top(), qMax(Area.top(), Area.bottom() - Frame.height() + 1)));
    updateLayout();
}
// Grows (never shrinks) the window so the preview shows all six columns on one line for an everyday name and the rule
// cards need no scroll bar. Measured after a layout pass, so every part's own chrome counts; showEvent then fits the
// result to the screen. The window keeps its centre.
void BatchRenameDialog::fitDefaultSize() {
    updateLayout();
    for (int Pass = 0; Pass < 3; ++Pass) QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    static const QString EverydayName = QStringLiteral("가나.v09.(eBook)_001.zip");
    const int Wide = qMax(0, comparison_->preferredWidth(comparison_->fontMetrics().horizontalAdvance(EverydayName)) - comparison_->width());
    auto* Rules = static_cast<QScrollArea*>(rulesPanel_);
    const int Tall = qMax(0, Rules->widget()->sizeHint().height() - Rules->viewport()->height());
    if (!Wide && !Tall) return;
    const auto Centre = frameGeometry().center();
    resize(width() + Wide, height() + Tall);
    auto Frame = frameGeometry(); Frame.moveCenter(Centre); move(Frame.topLeft());
}
BatchRenameDialog::~BatchRenameDialog() { scanStop_.request_stop(); planStop_.request_stop(); metadataStop_.request_stop(); }
void BatchRenameDialog::beginRun(const QString& Stage) {
    ++generation_; planStop_.request_stop(); previewTimer_->stop(); cancelWhenReady_ = false;
    busy_ = true; setControlsEnabled(false);
    SetAcceptEnabled(false); undoButton_->setEnabled(false); redoButton_->setEnabled(false); historyButton_->setEnabled(false);
    CancelButton()->setText(tr("중지(&C)")); CancelButton()->setEnabled(true);
    SetMessage({});
    jobs::JobProgressLine Line; Line.stage_ = Stage; Line.cancellable_ = true;
    progress_->SetLine(Line); revealProgress();
}
void BatchRenameDialog::endRun() {
    busy_ = false; setControlsEnabled(true); historyButton_->setEnabled(true);
    CancelButton()->setText(tr("닫기(&C)")); CancelButton()->setEnabled(true);
}
void BatchRenameDialog::showResult(bool Success, const QString& Text, const QString& Detail) {
    progress_->SetResult(Success, Text, Detail); revealProgress();
}
void BatchRenameDialog::revealProgress() {
    noteRow_->setCurrentWidget(progress_);
    // In a small work area the body scrolls, and this is its last line. The
    // message in the footer changes with it, so scroll after that layout.
    QTimer::singleShot(0, this, [this] {
        for (auto* Parent = noteRow_->parentWidget(); Parent; Parent = Parent->parentWidget())
            if (auto* Scroll = qobject_cast<QScrollArea*>(Parent)) { Scroll->ensureWidgetVisible(noteRow_, 0, 0); return; }
    });
}
void BatchRenameDialog::watch(const operations::JobHandle& Handle, std::function<void(const operations::JobResult&)> Finished) {
    jobId_ = Handle.id_;
    setProperty(filetools::HostedJobProperty, QString::fromStdString(jobId_));
    background_->setEnabled(!cancelWhenReady_);
    if (isVisible() && background_->isEnabled()) background_->setFocus(Qt::OtherFocusReason);
    auto* Timer = new QTimer(this);
    const auto Update = [this, Timer, Handle, Finished = std::move(Finished)] {
        if (Handle.completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto Result = Handle.completion_.get(); Timer->stop(); Timer->deleteLater(); jobId_.clear(); background_->setEnabled(false);
            Finished(Result); return;
        }
        if (!jobOwner_) return;
        const auto Snapshot = jobs_->RenameScheduler().Snapshot(Handle.id_);
        if (!Snapshot.HasValue() || operations::IsTerminal(Snapshot.Value().state_)) return;
        const auto Line = jobs::DescribeJobProgress(Snapshot.Value());
        progress_->SetLine(Line); CancelButton()->setEnabled(Line.cancellable_);
    };
    connect(Timer, &QTimer::timeout, this, Update); Timer->start(50);
}
void BatchRenameDialog::done(int Result) {
    scanStop_.request_stop(); planStop_.request_stop(); metadataStop_.request_stop();
    if (isVisible()) SaveToolGeometry(this, GeometryKey);
    finished_ = true; QDialog::done(Result); notifyAuto();
}
void BatchRenameDialog::notifyAuto() { if (autoLoop_) autoLoop_->quit(); }

void BatchRenameDialog::SetSelectionOrder(const QStringList& Paths) {
    selectionOrder_ = Paths;
    if (ready_ && !busy_) {
        applySelectionOrder();
        computeStemLengths();
        if (metadataLoading_) loadDates(); else preview();
    }
}
void BatchRenameDialog::applySelectionOrder() {
    const int Count = int(sources_.size()); QList<int> Permutation; Permutation.reserve(Count);
    if (!selectionOrder_.isEmpty() && !archive_) {
        QHash<QString, int> Index; for (int I = 0; I < Count; ++I) Index.insert(QDir::toNativeSeparators(sources_[I].path_).toCaseFolded(), I);
        QList<bool> Used(Count, false);
        for (const auto& Path : selectionOrder_)
            if (const auto It = Index.constFind(QDir::toNativeSeparators(Path).toCaseFolded()); It != Index.cend() && !Used[*It]) { Permutation.append(*It); Used[*It] = true; }
        for (int I = 0; I < Count; ++I) if (!Used[I]) Permutation.append(I);
    } else for (int I = 0; I < Count; ++I) Permutation.append(I);
    // The scan order is the panel's display order: displayOrder_[k] is the new index of the k-th displayed entry.
    QList<filetools::Entry> Ordered; Ordered.reserve(Count); QList<int> Inverse(Count, 0);
    for (int Position = 0; Position < Count; ++Position) { Ordered.append(sources_[Permutation[Position]]); Inverse[Permutation[Position]] = Position; }
    const auto OldDisplay = displayOrder_.size() == Count ? displayOrder_ : QList<int>{};
    sources_ = std::move(Ordered); displayOrder_.clear();
    for (int K = 0; K < Count; ++K) displayOrder_.append(Inverse[OldDisplay.isEmpty() ? K : OldDisplay[K]]);
    excluded_.clear(); manual_.clear(); affix_.clear(); manualOrder_.clear();
}
void BatchRenameDialog::computeStemLengths() {
    stemLengths_.clear(); stemLengths_.reserve(sources_.size());
    for (const auto& Entry : sources_) {
        const auto Leaf = QStringView(Entry.path_).mid(qMax(Entry.path_.lastIndexOf('/'), Entry.path_.lastIndexOf('\\')) + 1);
        const auto Dot = Entry.directory_ ? -1 : Leaf.lastIndexOf('.');
        const auto Stem = Dot >= 0 ? Leaf.left(Dot) : Leaf;
        int Length = int(Stem.size()); for (const QChar C : Stem) if (C.isHighSurrogate()) --Length;
        stemLengths_.append(Length);
    }
}
void BatchRenameDialog::updateSummaryHeader() {
    if (sources_.isEmpty()) return;
    const auto Where = archive_ && archive_->request_.destination_.kind_ == storage::LocatorKind::Plugin
        ? remote::panel::Readable(remote::panel::Path(archive_->request_.destination_))
        : archive_ ? QString::fromStdString(archive_->request_.destination_.nesting_.back().entry_) : QDir::toNativeSeparators(QFileInfo(sources_.first().path_).absolutePath());
    SetSummary(tr("%1개 · %2 · 번호 순서: %3").arg(sources_.size()).arg(Where, OrderNames().value(counterOrder_->currentIndex())));
}

void BatchRenameDialog::loadDates() {
    metadataStop_.request_stop(); metadataStop_ = std::stop_source{}; ++generation_; planStop_.request_stop(); previewTimer_->stop(); SetAcceptEnabled(false); planReady_ = false;
    if (!ready_) return;
    const bool Need = !archive_ && (dateSource_->currentIndex() == 1 || exifUsed_);
    if (!Need) { metadataLoading_ = false; undoButton_->setEnabled(!undo_.isEmpty() && !undone_); redoButton_->setEnabled(!undo_.isEmpty() && undone_); preview(); return; }
    metadataLoading_ = true; undoButton_->setEnabled(false); redoButton_->setEnabled(false); SetMessage(tr("EXIF 촬영일·카메라 정보를 읽고 있습니다. 닫기로 조회를 취소할 수 있습니다…"));
    const auto Generation = generation_; const auto Stop = metadataStop_.get_token(); auto* Watcher = new QFutureWatcher<QList<filetools::Entry>>(this);
    connect(Watcher, &QFutureWatcher<QList<filetools::Entry>>::finished, this, [this, Watcher, Generation] {
        const auto Entries = Watcher->result(); Watcher->deleteLater(); if (Generation != generation_ || metadataStop_.stop_requested()) return;
        sources_ = Entries; metadataLoading_ = false; undoButton_->setEnabled(!undo_.isEmpty() && !undone_); redoButton_->setEnabled(!undo_.isEmpty() && undone_); preview();
    });
    Watcher->setFuture(QtConcurrent::run([Sources = sources_, Stop]() mutable {
        if (Stop.stop_requested()) return Sources;
        for (auto& Entry : Sources) {
            if (Stop.stop_requested()) return Sources;
            if (Entry.directory_) continue;
            filetools::ReadExif(Entry); const auto After = filetools::Inspect(Entry.path_);
            if (Entry.identity_ != After.identity_ || Entry.size_ != After.size_ || Entry.modified_ != After.modified_) { Entry.captured_ = {}; Entry.cameraModel_.clear(); Entry.lensModel_.clear(); Entry.identity_.clear(); }
        }
        return Sources;
    }));
}

filetools::Rules BatchRenameDialog::rules() const {
    filetools::Rules R; R.name_ = mask_->text(); R.extension_ = extension_->text(); R.find_ = find_->text(); R.replace_ = replace_->text();
    R.regex_ = regex_->isChecked(); R.caseSensitive_ = sensitive_->isChecked(); R.includeExtension_ = includeExtension_->isChecked(); R.firstOnly_ = firstOnly_->isChecked();
    R.nameCase_ = qMax(0, nameCase_->currentIndex()); R.extensionCase_ = qMax(0, extensionCase_->currentIndex());
    R.start_ = start_->value(); R.step_ = step_->value(); R.digits_ = digits_->value(); R.counterOrder_ = counterOrder_->currentIndex(); R.pairs_ = pairs_->isChecked();
    R.dateFormat_ = date_->text(); R.dateSource_ = dateSource_->currentIndex(); R.dateFallback_ = dateFallback_->isChecked(); R.dateOffsetSeconds_ = dateOffset_->value();
    R.conflict_ = conflict_->currentIndex();
    return R;
}

void BatchRenameDialog::preview(const QString& ExecutionError) {
    planReady_ = false;
    if (applying_ || !ready_ || busy_ || metadataLoading_) return;
    noteRow_->setCurrentIndex(0);
    const bool Exif = !archive_ && (programOf(mask_).UsesExif() || programOf(extension_).UsesExif() || programOf(find_).UsesExif() || programOf(replace_).UsesExif());
    if (Exif && !exifUsed_) { exifUsed_ = true; loadDates(); return; }
    exifUsed_ = Exif;
    allowExecute_ = true; ++generation_; planStop_.request_stop(); planStop_ = std::stop_source{}; SetAcceptEnabled(false);
    // Rebuilding the preview after a failed run must not erase the reason it failed.
    executionError_ = ExecutionError;
    if (executionError_.isEmpty()) SetMessage(tr("이름 변경 계획을 계산하고 있습니다…"));
    else SetMessage(executionError_, true);
    previewTimer_->start();
    updatePresetState();
}

void BatchRenameDialog::applyPlan(QList<RenameRow> Rows) {
    const int Keep = comparison_->currentKey();
    plan_ = std::move(Rows);
    planRow_.fill(-1, sources_.size());
    for (int I = 0; I < plan_.size(); ++I) if (plan_[I].sourceIndex_ >= 0 && plan_[I].sourceIndex_ < planRow_.size()) planRow_[plan_[I].sourceIndex_] = I;
    int Changes = 0, Errors = 0, Unchanged = 0, Warnings = 0, Excluded = 0, Skipped = 0, Numbered = 0;
    for (const auto& Row : plan_) {
        if (IsErrorRow(Row)) ++Errors;
        else if (Row.status_ == RenameStatus::Ok) ++Changes;
        else if (Row.status_ == RenameStatus::Unchanged) ++Unchanged;
        else if (Row.status_ == RenameStatus::Excluded) ++Excluded;
        else if (Row.status_ == RenameStatus::Skipped) ++Skipped;
        if (!Row.warnings_.isEmpty()) ++Warnings;
        if (Row.numbered_) ++Numbered;
    }
    QString Text = tr("%1개 중 변경 %2 · 충돌/오류 %3").arg(plan_.size()).arg(Changes).arg(Errors);
    if (Warnings) Text += tr(" · 경고 %1").arg(Warnings);
    Text += tr(" · 변경 없음 %1").arg(Unchanged);
    if (Excluded) Text += tr(" · 제외 %1").arg(Excluded);
    if (Skipped) Text += tr(" · 건너뜀 %1").arg(Skipped);
    if (Numbered) Text += tr(" · 번호 붙임 %1").arg(Numbered);
    static_cast<hc::qt::ElidedLabel*>(summary_)->SetText(Text);
    auto* Model = comparison_->planModel(); showRows();
    const QStringList Chips{tr("전체 %1"), tr("변경 %1"), tr("오류 %1"), tr("경고 %1"), tr("변경 없음 %1")};
    for (int I = 0; I < Chips.size(); ++I) if (auto* Button = filter_->button(I)) Button->setText(Chips[I].arg(Model->count(PreviewModel::Filter(I))));
    if (Keep >= 0 && Model->rowOfKey(Keep) >= 0) comparison_->selectKey(Keep, false);
    else if (Model->rowCount()) comparison_->selectKey(Model->rowAt(0)->key, false);
    nextError_->setEnabled(Errors + Skipped > 0);
    SetAcceptEnabled(allowExecute_ && Changes > 0 && !Errors);
    if (allowExecute_ && executionError_.isEmpty()) SetMessage(Errors ? tr("충돌·오류 %1개 때문에 실행할 수 없습니다. F8로 찾아 고치거나 처리 방식을 바꾸세요.").arg(Errors) : QString(), Errors > 0);
    planReady_ = true;
    updateDescription(); updateTokens(); updatePresetState(); notifyAuto();
}

bool BatchRenameDialog::eventFilter(QObject* Watched, QEvent* Event) {
    if (Watched == description_ && Event->type() == QEvent::MouseButtonPress) {
        // Next error of the field the line describes; the cursor goes to it.
        auto* Field = fixField_ ? fixField_.data() : (lastInput_ ? lastInput_.data() : mask_);
        const auto& Diagnostics = programOf(Field).Diagnostics();
        if (!Diagnostics.isEmpty()) {
            diagnosticAt_ = (diagnosticAt_ + 1) % int(Diagnostics.size());
            Field->setFocus(Qt::OtherFocusReason); Field->setCursorPosition(Diagnostics[diagnosticAt_].begin_);
        }
        return true;
    }
    if ((Watched == preset_ || Watched == preset_->lineEdit()) && Event->type() == QEvent::KeyPress) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) {
            const int Index = preset_->findText(preset_->currentText());
            if (Index >= 0) ApplyPreset(preset_->itemData(Index).toString());
            return true;
        }
    }
    return DialogShell::eventFilter(Watched, Event);
}

void BatchRenameDialog::updateDescription() {
    fix_->hide(); fixField_ = nullptr;
    const auto Where = [this](MaskEdit* Field) { return Field == mask_ ? tr("이름") : Field == extension_ ? tr("확장자") : Field == find_ ? tr("찾기") : tr("바꾸기"); };
    auto* Focus = lastInput_ ? lastInput_.data() : mask_;
    QList<MaskEdit*> Fields{Focus}; for (auto* Field : {mask_, extension_, find_, replace_}) if (Field != Focus) Fields.append(Field);
    for (auto* Field : Fields) {
        const auto& Diagnostics = programOf(Field).Diagnostics();
        if (Diagnostics.isEmpty() || (Field != Focus && !Diagnostics.first().error_)) continue;
        const auto& First = Diagnostics.first();
        QString Text = tr("%1 %2번째 글자: %3").arg(Where(Field)).arg(First.begin_ + 1).arg(First.message_);
        if (Diagnostics.size() > 1) Text += tr(" · 외 %1건").arg(Diagnostics.size() - 1);
        const auto Color = fm::style::ThemeManager::instance().colors()[First.error_ ? fm::style::Token::Danger : fm::style::Token::Warn].name();
        description_->setText(QStringLiteral("<span style=\"color:%1\">%2</span>").arg(Color, Text.toHtmlEscaped()));
        description_->setToolTip(tr("누르면 다음 오류로 커서를 옮깁니다"));
        description_->setCursor(Qt::PointingHandCursor);
        if (!First.fixes_.isEmpty()) { fixField_ = Field; fixValue_ = First.fixes_.first(); fix_->setText(fixValue_.label_); fix_->show(); }
        else fixField_ = Field;
        return;
    }
    description_->unsetCursor(); description_->setToolTip({}); diagnosticAt_ = 0;
    if (Focus->hasFocus()) if (const auto Hint = filetools::MaskFunctionHint(Focus->text(), Focus->cursorPosition()); !Hint.isEmpty()) { description_->setText(Hint.toHtmlEscaped()); return; }
    if (const auto* Found = planRowOf(comparison_->currentKey())) {
        const auto& Row = *Found;
        QString Html = QStringLiteral("%1 → %2").arg(Leaf(Row.source_.path_).toHtmlEscaped(),
            Row.status_ == RenameStatus::Skipped || Row.status_ == RenameStatus::Excluded ? Leaf(Row.source_.path_).toHtmlEscaped() : PartsHtml(Row));
        QStringList Notes; if (!Row.error_.isEmpty()) Notes.append(Row.error_); Notes += Row.warnings_;
        if (!Notes.isEmpty()) Html += QStringLiteral(" · <span style=\"color:%1\">%2</span>").arg(fm::style::ThemeManager::instance().colors()[IsErrorRow(Row) ? fm::style::Token::Danger : fm::style::Token::Warn].name(), Notes.join(QStringLiteral(" · ")).toHtmlEscaped());
        description_->setText(Html); return;
    }
    description_->setText(tr("[ 를 입력하면 토큰 목록이 열립니다 (Ctrl+Space). 토큰 패널에서 고르면 마지막 입력 칸에 들어갑니다.").toHtmlEscaped());
}

void BatchRenameDialog::updateTokens() {
    if (!tokenPanel_->isVisible() || sources_.isEmpty()) return;
    const int Source = comparison_->currentKey();
    const auto& Entry = Source >= 0 && Source < sources_.size() ? sources_[Source] : sources_.first();
    const auto R = rules(); filetools::MaskEnvironment Environment;
    const auto Dir = QFileInfo(Entry.path_).dir();
    Environment.parentName_ = Dir.dirName(); if (!Dir.isRoot()) Environment.grandName_ = QDir(QFileInfo(Dir.path()).path()).dirName();
    Environment.start_ = R.start_; Environment.step_ = R.step_; Environment.digits_ = R.digits_; Environment.counterCount_ = qMax(1, int(sources_.size()));
    Environment.dateSource_ = R.dateSource_; Environment.dateFallback_ = R.dateFallback_; Environment.offsetSeconds_ = R.dateOffsetSeconds_;
    Environment.dateFormat_ = R.dateFormat_.isEmpty() ? QStringLiteral("yyyy-MM-dd") : R.dateFormat_;
    // Plans and selection changes land here often; recompute the ~45 values only when the sample changed.
    const auto Key = QStringList{Entry.path_, QString::number(Entry.captured_.toMSecsSinceEpoch()), QString::number(Entry.modified_.toMSecsSinceEpoch()),
        Entry.cameraModel_, Entry.lensModel_, Environment.parentName_, Environment.grandName_, Environment.dateFormat_,
        QStringLiteral("%1/%2/%3/%4/%5/%6/%7/%8").arg(Environment.start_).arg(Environment.step_).arg(Environment.digits_).arg(Environment.counterCount_)
            .arg(Environment.dateSource_).arg(Environment.dateFallback_).arg(Environment.offsetSeconds_).arg(stemLengths_.size())}.join(QChar(0x1f));
    if (Key == sampleKey_) return;
    sampleKey_ = Key; sampleEntry_ = Entry; sampleEnvironment_ = Environment;
    tokens_->refreshValues();
    const auto Name = Leaf(Entry.path_); const auto Dot = Entry.directory_ ? -1 : Name.lastIndexOf('.');
    tokens_->rangePicker()->setSample(Dot >= 0 ? Name.left(Dot) : Name, stemLengths_);
}

void BatchRenameDialog::reloadPresets(const QString& Select) {
    const auto Presets = Options()["renamePresets"].toObject(); const auto Text = preset_->currentText();
    struct Item { QString name_, group_; bool favorite_; };
    QList<Item> Items;
    for (auto It = Presets.begin(); It != Presets.end(); ++It) { const auto P = It.value().toObject(); Items.append({It.key(), P["group"].toString(), P["favorite"].toBool()}); }
    std::stable_sort(Items.begin(), Items.end(), [](const Item& A, const Item& B) {
        if (A.favorite_ != B.favorite_) return A.favorite_;
        if (A.group_ != B.group_) return A.group_.localeAwareCompare(B.group_) < 0;
        return A.name_.localeAwareCompare(B.name_) < 0;
    });
    const QSignalBlocker Block(preset_); preset_->clear();
    QString Group; bool First = true;
    for (const auto& Item : Items) {
        if (!Item.favorite_ && Item.group_ != Group && !First) preset_->insertSeparator(preset_->count());
        if (!Item.favorite_) Group = Item.group_;
        First = false;
        preset_->addItem(Item.favorite_ ? QStringLiteral("★ %1").arg(Item.name_) : Item.group_.isEmpty() ? Item.name_ : QStringLiteral("%1 / %2").arg(Item.group_, Item.name_), Item.name_);
    }
    const int Index = Select.isEmpty() ? -1 : preset_->findData(Select);
    preset_->setCurrentIndex(Index);
    if (Index < 0) preset_->setEditText(Select.isEmpty() ? Text : Select);
}
void BatchRenameDialog::savePreset(bool Overwrite) {
    const int Index = preset_->currentIndex();
    const auto Name = Index >= 0 && preset_->itemText(Index) == preset_->currentText() ? preset_->itemData(Index).toString() : preset_->currentText().trimmed();
    if (Name.isEmpty()) { SetMessage(tr("프리셋 이름을 입력하세요."), true); preset_->setFocus(Qt::OtherFocusReason); return; }
    if (Name == QStringLiteral("!last")) { SetMessage(tr("!last는 마지막 규칙에 예약된 이름입니다."), true); return; }
    auto& Store = hc::settings::AppSettings(); if (Store.Editing()) { SetMessage(tr("설정 편집을 닫은 뒤 저장하세요."), true); return; }
    auto All = Store.Read(hc::settings::Section::Options).toObject(); auto Presets = All["renamePresets"].toObject();
    if (Presets.contains(Name) && !Overwrite
        && MessageDialog::question(this, tr("프리셋 저장"), tr("“%1” 프리셋이 이미 있습니다. 덮어쓸까요?").arg(Name)) != QMessageBox::Yes) return;
    auto Preset = RulesToJson(rules()); const auto Old = Presets[Name].toObject();
    if (Old.contains("favorite")) Preset["favorite"] = Old["favorite"]; if (Old.contains("group")) Preset["group"] = Old["group"];
    Presets[Name] = Preset; All["renamePresets"] = Presets;
    if (!Store.Put(hc::settings::Section::Options, All)) { Store.Reload(); SetMessage(tr("프리셋 저장 실패. 디스크 설정을 다시 읽었습니다."), true); return; }
    loadedPreset_ = RulesToJson(rules()); reloadPresets(Name); updatePresetState(); SetMessage(tr("프리셋을 저장했습니다."));
}
bool BatchRenameDialog::ApplyPreset(const QString& Name) {
    QJsonObject Stored;
    if (Name == QStringLiteral("!last")) { const auto History = Options()["renameRecent"].toArray(); if (!History.isEmpty()) Stored = History.first().toObject(); }
    else Stored = Options()["renamePresets"].toObject()[Name].toObject();
    if (Stored.isEmpty()) { SetMessage(tr("프리셋 “%1”을 찾을 수 없습니다.").arg(Name), true); return false; }
    applyRules(RulesFromJson(Stored));
    if (Name == QStringLiteral("!last")) { loadedPreset_ = {}; const QSignalBlocker Block(preset_); preset_->setCurrentIndex(-1); preset_->setEditText({}); }
    else { loadedPreset_ = RulesToJson(rules()); const QSignalBlocker Block(preset_); preset_->setCurrentIndex(preset_->findData(Name)); }
    updatePresetState();
    return true;
}
bool BatchRenameDialog::ApplyStartRules() {
    if (!Options().value("renameRestoreLast").toBool(hc::defaults::DefaultValue("rename/restoreLast").toBool())) return false;
    const auto History = Options()["renameRecent"].toArray(); if (History.isEmpty()) return false;
    applyRules(RulesFromJson(History.first().toObject())); return true;
}
void BatchRenameDialog::applyRules(const filetools::Rules& R) {
    {
        const QScopedValueRollback Guard(applying_, true);
        mask_->replaceAll(R.name_); extension_->replaceAll(R.extension_);
        regex_->setChecked(R.regex_); find_->replaceAll(R.find_); replace_->replaceAll(R.replace_);
        sensitive_->setChecked(R.caseSensitive_); includeExtension_->setChecked(R.includeExtension_); firstOnly_->setChecked(R.firstOnly_);
        nameCase_->setCurrentIndex(R.nameCase_); extensionCase_->setCurrentIndex(R.extensionCase_);
        start_->setValue(R.start_); step_->setValue(R.step_); digits_->setValue(R.digits_); counterOrder_->setCurrentIndex(R.counterOrder_); pairs_->setChecked(R.pairs_);
        date_->setText(R.dateFormat_); dateSource_->setCurrentIndex(qBound(0, R.dateSource_, dateSource_->count() - 1)); dateFallback_->setChecked(R.dateFallback_);
        dateOffset_->setValue(R.dateOffsetSeconds_); conflict_->setCurrentIndex(R.conflict_);
    }
    loadDates();
}
void BatchRenameDialog::updatePresetState() {
    if (loadedPreset_.isEmpty()) { presetState_->hide(); return; }
    presetState_->setVisible(RulesToJson(rules()) != loadedPreset_);
}
void BatchRenameDialog::rememberRules() {
    auto& Store = hc::settings::AppSettings(); if (Store.Editing()) return;
    auto All = Store.Read(hc::settings::Section::Options).toObject(); auto History = All["renameRecent"].toArray();
    const auto Current = RulesToJson(rules());
    for (int I = int(History.size()) - 1; I >= 0; --I) if (History[I].toObject() == Current) History.removeAt(I);
    History.prepend(Current); while (History.size() > RecentLimit) History.removeLast();
    All["renameRecent"] = History; Store.Put(hc::settings::Section::Options, All);
}

void BatchRenameDialog::compileField(MaskEdit* Field) {
    const bool Find = Field == find_, Replace = Field == replace_, Regex = regex_->isChecked();
    auto& Program = programs_[Field];
    // Find with regex is a plain regular expression: no mask, no completion. Replace with regex takes $n groups.
    Program = Find && Regex ? filetools::MaskProgram{} : filetools::CompileMask(Field->text(), {Replace && Regex, Find});
    QList<MaskEdit::Span> Spans;
    for (const auto& Span : Program.Spans()) Spans.append({Span.begin_, Span.length_, ToneOf(Span.group_)});
    Field->setSpans(Spans);
    auto List = Find && Regex ? QList<MaskEdit::Completion>{} : Completions(Find);
    if (!(Find && Regex)) for (const auto& Item : tagTokens_) List.append({Item.body_,Item.label_,Item.group_});
    Field->setCompletions(List);
    QString First; for (const auto& Diagnostic : Program.Diagnostics()) if (Diagnostic.error_) { First = Diagnostic.message_; break; }
    Field->setAccessibleDescription(First);
}
const filetools::MaskProgram& BatchRenameDialog::programOf(const MaskEdit* Field) const {
    static const filetools::MaskProgram Empty;
    const auto Found = programs_.constFind(Field); return Found == programs_.cend() ? Empty : *Found;
}
void BatchRenameDialog::showRows() {
    auto* Model = comparison_->planModel();
    const int Source = dateSource_->currentIndex(), Offset = dateOffset_->value();
    Model->setDateTitle(Source == 1 ? tr("촬영 날짜") : Source == 2 ? tr("만든 날짜") : tr("수정 날짜"));
    QList<PreviewRow> Rows; Rows.reserve(plan_.size());
    for (const auto& Row : plan_) {
        PreviewRow Item; Item.key = Row.sourceIndex_; Item.original = Leaf(Row.source_.path_); Item.proposed = Leaf(Row.target_);
        Item.state = Row.status_ == RenameStatus::Ok ? PreviewRow::State::Changed : Row.status_ == RenameStatus::Unchanged ? PreviewRow::State::Unchanged
                   : Row.status_ == RenameStatus::Excluded ? PreviewRow::State::Excluded : Row.status_ == RenameStatus::Skipped ? PreviewRow::State::Skipped : PreviewRow::State::Error;
        Item.warning = !Row.warnings_.isEmpty(); Item.manual = Row.manual_; Item.directory = Row.source_.directory_;
        Item.size = Row.source_.directory_ ? -1 : qint64(Row.source_.size_);
        const auto& E = Row.source_; const auto& Date = Source == 1 ? E.captured_ : Source == 2 ? E.created_ : E.modified_;
        if (Date.isValid()) Item.date = Date.addSecs(Offset);
        Rows.append(std::move(Item));
    }
    Model->setRows(std::move(Rows));
}
const RenameRow* BatchRenameDialog::planRowOf(int Source) const {
    const int Row = Source >= 0 && Source < planRow_.size() ? planRow_[Source] : -1;
    return Row >= 0 && Row < plan_.size() ? &plan_[Row] : nullptr;
}
QList<int> BatchRenameDialog::currentOrder() const {
    QList<int> Order; for (const auto& Row : plan_) Order.append(Row.sourceIndex_);
    if (Order.size() != sources_.size()) { Order.clear(); for (int I = 0; I < sources_.size(); ++I) Order.append(I); }
    return Order;
}
void BatchRenameDialog::setCounterOrder(int Order) {
    if (counterOrder_->currentIndex() == Order) preview(); else counterOrder_->setCurrentIndex(Order);
}
void BatchRenameDialog::moveRow(int Source, int Delta) {
    auto Order = currentOrder(); const int At = Order.indexOf(Source), To = At + Delta;
    if (At < 0 || To < 0 || To >= Order.size()) return;
    Order.swapItemsAt(At, To); manualOrder_ = Order;
    setCounterOrder(int(filetools::CounterOrder::Manual));
}
void BatchRenameDialog::nextError(int Direction) {
    auto* Model = comparison_->planModel(); const int Rows = Model->rowCount(); if (!Rows) return;
    const int Start = comparison_->currentIndex().isValid() ? comparison_->currentIndex().row() : (Direction > 0 ? -1 : Rows);
    for (int Step = 1; Step <= Rows; ++Step) {
        const int Row = ((Start + Direction * Step) % Rows + Rows) % Rows;
        const auto* Item = Model->rowAt(Row);
        if (Item && (Item->state == PreviewRow::State::Error || Item->state == PreviewRow::State::Skipped)) { comparison_->selectKey(Item->key); return; }
    }
    SetMessage(tr("오류가 있는 행이 없습니다."));
}
void BatchRenameDialog::exampleEdit(int Source, const QString& Name, int Mode) {
    const auto* Row = planRowOf(Source);
    if (!Row || Name.trimmed().isEmpty()) return;
    const auto Pin = [&](const QString& Note) { manual_[Source] = Name.trimmed(); preview(); SetMessage(Note); };
    if (Mode == 2) { Pin(tr("이 행만 직접 입력했습니다. 규칙을 바꿔도 유지됩니다.")); return; }
    const auto Extension = Joined(Row->extParts_);
    if (!Extension.isEmpty() && !Name.endsWith('.' + Extension, Qt::CaseInsensitive)) { Pin(tr("확장자를 바꾸는 편집은 이 행만 적용했습니다.")); return; }
    const auto Derived = filetools::DeriveExampleRule(rules(), *Row, Name, Mode == 1);
    if (!Derived.ok_) { Pin(tr("모든 행 규칙으로 만들 수 없어 이 행만 직접 입력했습니다: %1").arg(Derived.message_)); return; }
    if (Derived.mask_) mask_->replaceAll(Derived.name_);
    else { regex_->setChecked(true); find_->replaceAll(Derived.find_); replace_->replaceAll(Derived.replace_); }
    SetMessage(Derived.message_);
}
void BatchRenameDialog::showNameListMenu() {
    QMenu Menu(this); Menu.setObjectName("hc.rename.nameListMenu"); auto* Model = comparison_->planModel();
    const auto Visible = [this, Model] {
        QList<const RenameRow*> Rows;
        for (int I = 0; I < Model->rowCount(); ++I) if (const auto* Row = planRowOf(Model->rowAt(I)->key)) Rows.append(Row);
        return Rows;
    };
    auto* CopyOriginal = Menu.addAction(tr("원래 이름 복사(&O)")); CopyOriginal->setObjectName("hc.rename.copyOriginal");
    auto* CopyNew = Menu.addAction(tr("새 이름 복사(&N)")); CopyNew->setObjectName("hc.rename.copyNew");
    Menu.addSeparator();
    auto* Paste = Menu.addAction(tr("새 이름 붙여넣기 (행마다 직접 입력)(&P)")); Paste->setObjectName("hc.rename.pasteNames");
    auto* Affix = Menu.addAction(tr("앞·뒤에 붙이기…(&A)")); Affix->setObjectName("hc.rename.affix");
    auto* Clear = Menu.addAction(tr("직접 입력 · 붙임 모두 지우기(&C)")); Clear->setObjectName("hc.rename.clearManual");
    Clear->setEnabled(!manual_.isEmpty() || !affix_.isEmpty());
    Paste->setEnabled(!QGuiApplication::clipboard()->text().trimmed().isEmpty());
    connect(CopyOriginal, &QAction::triggered, this, [Visible] { QStringList Lines; for (const auto* Row : Visible()) Lines.append(Leaf(Row->source_.path_)); QGuiApplication::clipboard()->setText(Lines.join("\r\n")); });
    connect(CopyNew, &QAction::triggered, this, [Visible] { QStringList Lines; for (const auto* Row : Visible()) Lines.append(Leaf(Row->target_)); QGuiApplication::clipboard()->setText(Lines.join("\r\n")); });
    connect(Paste, &QAction::triggered, this, [this, Visible] {
        const auto Lines = QGuiApplication::clipboard()->text().split('\n'); int Count = 0; const auto Rows = Visible();
        for (int I = 0; I < Rows.size() && I < Lines.size(); ++I) {
            const auto Line = Lines[I].trimmed(); if (Line.isEmpty() || Rows[I]->status_ == RenameStatus::Excluded) continue;
            manual_[Rows[I]->sourceIndex_] = Line; ++Count;
        }
        preview(); SetMessage(tr("새 이름 %1개를 행마다 직접 입력했습니다.").arg(Count));
    });
    connect(Affix, &QAction::triggered, this, [this] { editAffixes(); });
    connect(Clear, &QAction::triggered, this, [this] { manual_.clear(); affix_.clear(); preview(); });
    Menu.exec(nameList_->mapToGlobal(QPoint(0, -Menu.sizeHint().height())));
    nameList_->setFocus(Qt::OtherFocusReason);
}
void BatchRenameDialog::editAffixes() {
    QDialog Editor(this); Editor.setObjectName("hc.rename.affixDialog"); Editor.setWindowTitle(tr("앞·뒤에 붙이기"));
    auto* Layout = new QVBoxLayout(&Editor);
    auto* Help = new QLabel(tr("한 줄이면 모든 행에, 여러 줄이면 지금 보이는 순서대로 행마다 붙입니다. 줄이 모자라면 처음부터 되풀이합니다. 규칙 결과에 붙으므로 규칙을 바꿔도 따라갑니다."), &Editor);
    Help->setWordWrap(true); Layout->addWidget(Help);
    auto* PrefixLabel = new QLabel(tr("앞에 붙일 글자(&B)"), &Editor); auto* Prefix = new QPlainTextEdit(&Editor); Prefix->setObjectName("hc.rename.affixPrefix"); PrefixLabel->setBuddy(Prefix);
    auto* SuffixLabel = new QLabel(tr("뒤에 붙일 글자(&A)"), &Editor); auto* Suffix = new QPlainTextEdit(&Editor); Suffix->setObjectName("hc.rename.affixSuffix"); SuffixLabel->setBuddy(Suffix);
    for (auto* Edit : {Prefix, Suffix}) { Edit->setTabChangesFocus(true); Edit->setMaximumHeight(110); }
    Layout->addWidget(PrefixLabel); Layout->addWidget(Prefix); Layout->addWidget(SuffixLabel); Layout->addWidget(Suffix);
    auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &Editor); Layout->addWidget(Buttons);
    connect(Buttons, &QDialogButtonBox::accepted, &Editor, &QDialog::accept); connect(Buttons, &QDialogButtonBox::rejected, &Editor, &QDialog::reject);
    Editor.resize(420, 360);
    if (Editor.exec() != QDialog::Accepted) { nameList_->setFocus(Qt::OtherFocusReason); return; }
    const auto Split = [](const QString& Text) { auto Lines = Text.split('\n'); if (!Lines.isEmpty() && Lines.last().isEmpty()) Lines.removeLast(); return Lines; };
    const auto Before = Split(Prefix->toPlainText()), After = Split(Suffix->toPlainText());
    auto* Model = comparison_->planModel(); int Position = 0;
    for (int I = 0; I < Model->rowCount(); ++I) {
        const auto* Row = planRowOf(Model->rowAt(I)->key); if (!Row || Row->status_ == RenameStatus::Excluded) continue;
        const auto A = Before.isEmpty() ? QString() : Before[Position % Before.size()], B = After.isEmpty() ? QString() : After[Position % After.size()];
        if (A.isEmpty() && B.isEmpty()) affix_.remove(Row->sourceIndex_); else affix_[Row->sourceIndex_] = {A, B};
        ++Position;
    }
    preview(); nameList_->setFocus(Qt::OtherFocusReason);
}

bool BatchRenameDialog::RunWithoutDialog() {
    if (!scanStarted_) return false;
    const auto Wait = [this](const std::function<bool()>& Done) {
        while (!Done()) { QEventLoop Loop; autoLoop_ = &Loop; Loop.exec(); autoLoop_ = nullptr; }
    };
    Wait([this] { return scanFailed_ || finished_ || (planReady_ && !metadataLoading_); });
    if (scanFailed_ || finished_ || !AcceptButton()->isEnabled()) return false;
    run(false, true);
    Wait([this] { return finished_ || !busy_; });
    return finished_;
}

void BatchRenameDialog::accept() { if (AcceptButton()->isEnabled()) run(false); }
void BatchRenameDialog::run(bool Undo, bool Background) {
    if (!Undo && (!planReady_ || !AcceptButton()->isEnabled() || (!tagKeys_.isEmpty() && !tagsEnabled()))) return;
    if (!jobOwner_ || !ready_ || busy_ || metadataLoading_ || (Undo && (undo_.isEmpty() || recordId_.isEmpty()))) return;
    QList<RenameRow> Changed;
    for (const auto& Row : plan_) if (Row.status_ == RenameStatus::Ok && Row.target_ != Row.source_.path_) { auto Item = Row; Item.error_.clear(); Changed.append(Item); }
    if (archive_) {
        if (!AcceptButton()->isEnabled()) return;
        auto Request = archive_->request_;
        Request.sources_.clear();
        QStringList Names;
        for (const auto& Source : archive_->request_.sources_) Names.append(QString::fromStdString(Source.entry_.name_));
        for (const auto& Row : Changed) {
            if (Row.sourceIndex_ < 0 || std::size_t(Row.sourceIndex_) >= archive_->request_.sources_.size()) continue;
            Names[Row.sourceIndex_] = Leaf(Row.target_);
            Request.sources_.push_back(archive_->request_.sources_[std::size_t(Row.sourceIndex_)]);
            Request.renameNames_.push_back(Leaf(Row.target_).toStdString());
        }
        const auto Started = archive_->submit_(std::move(Request), Background);
        if (!Started.HasValue()) { SetMessage(hc::ui::ErrorText(Started.Failure()), true); notifyAuto(); return; }
        rememberRules();
        if (Background || archive_->request_.destination_.kind_ == storage::LocatorKind::Plugin) { QDialog::accept(); return; }
        beginRun(tr("압축 파일 확인 중"));
        watch(Started.Value(), [this, Names](const operations::JobResult& Result) { finishArchive(Result, Names); });
        return;
    }
    if (!Undo && (Changed.isEmpty() || !meta::expandRename(this, Changed))) { notifyAuto(); return; }
    const auto Plan = Undo ? undo_ : Changed;
    beginRun(tr("이름 변경 준비 중"));
    using Prepared = storage::Result<operations::PreparedJob>; auto* Watcher = new QFutureWatcher<Prepared>(this);
    connect(Watcher, &QFutureWatcher<Prepared>::finished, this, [this, Watcher, Plan, Undo, Background] {
        auto Prepared = Watcher->future().takeResult(); Watcher->deleteLater();
        const auto Failed = [this](const QString& Error) {
            endRun(); preview(Error);
            undoButton_->setEnabled(!undo_.isEmpty() && !undone_); redoButton_->setEnabled(!undo_.isEmpty() && undone_);
            notifyAuto();
        };
        if (!Prepared.HasValue() || !jobOwner_) {
            Failed(Prepared.HasValue() ? tr("작업 관리자가 종료되었습니다.") : hc::ui::ErrorText(Prepared.Failure()));
            return;
        }
        pendingRecordId_ = QString::fromStdString(Prepared.Value().request_.metadata_.options_).mid(14);
        Prepared.Value().request_.deferred_ = cancelWhenReady_;
        auto Started = jobs_->SubmitRename(std::move(Prepared.Value()), Undo ? undone_ ? tr("이름 변경 다시 실행") : tr("이름 변경 실행 취소") : tr("다중 이름 변경"), Background, false);
        if (!Started.HasValue()) { Failed(hc::ui::ErrorText(Started.Failure())); return; }
        const auto Handle = Started.Value();
        if (onSubmitted_) onSubmitted_(Handle.id_);
        if (!Undo) rememberRules();
        if (cancelWhenReady_) jobs_->RenameScheduler().Cancel(Handle.id_);
        else if (Background) { QDialog::accept(); return; }
        watch(Handle, [this, Plan, Undo](const operations::JobResult& JobResult) {
            auto* ResultWatcher = new QFutureWatcher<filetools::BatchResult>(this);
            connect(ResultWatcher, &QFutureWatcher<filetools::BatchResult>::finished, this, [this, ResultWatcher, Plan, Undo] { const auto Result = ResultWatcher->result(); ResultWatcher->deleteLater(); finish(Result, Plan, Undo); });
            ResultWatcher->setFuture(QtConcurrent::run([Plan, Directory = filetools::RenameJournalDirectory(), Id = pendingRecordId_, JobResult] {
                filetools::BatchResult Result; auto Record = filetools::ReadRenameRecord(Directory, Id);
                Result.complete_ = Record.HasValue() && Record.Value().state_ == filetools::RenameState::Completed;
                for (int I = 0; I < Plan.size(); ++I) {
                    auto Entry = Plan[I].source_;
                    if (Result.complete_) Entry.path_ = Plan[I].target_;
                    else if (!Record.HasValue() || Record.Value().state_ != filetools::RenameState::Restored) {
                        Entry.identity_.clear();
                        const auto Temporary = Record.HasValue() ? Record.Value().temporary_.value(I) : QString();
                        for (const auto& Path : {Plan[I].source_.path_, Plan[I].target_, Temporary}) {
                            if (Path.isEmpty()) continue; const auto Actual = filetools::Inspect(Path);
                            if (Actual.identity_ == Plan[I].source_.identity_) { Entry = Actual; break; }
                        }
                    }
                    Result.current_.append(Entry);
                }
                Result.cancelled_ = !Result.complete_ && JobResult.snapshot_.state_ == operations::JobState::Cancelled;
                if (!Result.complete_) Result.error_ = JobResult.snapshot_.error_ ? hc::ui::ErrorText(*JobResult.snapshot_.error_) : QObject::tr("작업을 취소하고 원래 이름으로 복구했습니다.");
                return Result;
            }));
        });
    });
    Watcher->setFuture(QtConcurrent::run([Plan, Undo, Id = recordId_, Directory = filetools::RenameJournalDirectory(), Keys=tagKeys_]() -> Prepared {
        if (Undo) return filetools::PrepareRenameUndo(Directory,Id);
        for (const auto& Row : Plan) {
            const auto It = Keys.constFind(Row.source_.path_);
            if (It!=Keys.cend() && !meta::Service::Current(*It))
                return storage::Error{storage::ErrorCategory::InvalidRequest,"tag-changed"};
        }
        return filetools::PrepareBatchRename(Directory,Plan);
    }));
}
void BatchRenameDialog::finish(const filetools::BatchResult& Result, const QList<RenameRow>& Plan, bool Undo) {
    endRun();
    // Results are indexed by plan row; sources_ keeps the selection order.
    const auto Store = [this, &Result, &Plan] {
        for (const auto& Entry : sources_) existing_.remove(Leaf(Entry.path_).toCaseFolded());
        for (int I = 0; I < Plan.size(); ++I) if (Plan[I].sourceIndex_ >= 0 && Plan[I].sourceIndex_ < sources_.size()) sources_[Plan[I].sourceIndex_] = Result.current_[I];
        for (const auto& Entry : sources_) existing_.insert(Leaf(Entry.path_).toCaseFolded());
        computeStemLengths();
    };
    if (Result.complete_) {
        recordId_ = pendingRecordId_;
        undo_.clear();
        for (int I = 0; I < Plan.size(); ++I) { RenameRow Back{Result.current_[I], Plan[I].source_.path_, {}}; Back.sourceIndex_ = Plan[I].sourceIndex_; undo_.append(Back); }
        undone_ = Undo ? !undone_ : false;
        Store(); manual_.clear(); affix_.clear();
        preview(); allowExecute_ = false; SetAcceptEnabled(false); SetMessage({});
        if (undone_) showResult(true, tr("원래 이름으로 되돌렸습니다 · %1개.").arg(Plan.size()), tr("다시 실행할 수 있습니다."));
        else showResult(true, tr("이름 변경 완료 · %1개.").arg(Plan.size()), tr("다음 실행은 마스크를 수정한 뒤 진행하세요."));
    } else {
        bool Restored = true; for (int I = 0; I < Plan.size(); ++I) if (Result.current_[I].path_ != Plan[I].source_.path_ || Result.current_[I].identity_.isEmpty()) Restored = false;
        Store();
        if (Restored) {
            preview();
            showResult(false, Result.cancelled_ ? tr("이름 변경을 중지했습니다. 원래 이름으로 되돌렸습니다.") : tr("이름을 변경하지 못했습니다. 원래 이름으로 되돌렸습니다."),
                Result.cancelled_ ? QString() : Result.error_);
        }
        else {
            preview(Result.error_);
            undo_.clear(); ready_ = false; setControlsEnabled(false); SetAcceptEnabled(false);
            QList<RenameRow> Rows;
            for (int I = 0; I < Plan.size(); ++I) {
                RenameRow Row{Plan[I].source_, Result.current_[I].path_, tr("복구 결과 · 실제 경로: %1").arg(QDir::toNativeSeparators(Result.current_[I].path_))};
                Row.status_ = RenameStatus::Error; Row.sourceIndex_ = Plan[I].sourceIndex_; Row.nameParts_ = {{Leaf(Result.current_[I].path_), filetools::MaskGroup::Literal}}; Rows.append(Row);
            }
            // Show where each file really is; nothing runs until the dialog is reopened (controls stay off).
            plan_ = Rows; planRow_.fill(-1, sources_.size());
            for (int I = 0; I < plan_.size(); ++I) if (plan_[I].sourceIndex_ >= 0 && plan_[I].sourceIndex_ < planRow_.size()) planRow_[plan_[I].sourceIndex_] = I;
            showRows();
        }
    }
    undoButton_->setEnabled(!undo_.isEmpty() && !undone_); redoButton_->setEnabled(!undo_.isEmpty() && undone_); if (onChanged_) onChanged_();
}
void BatchRenameDialog::finishArchive(const operations::JobResult& Result, const QStringList& Names) {
    const auto& Snapshot = Result.snapshot_;
    const bool Committed = std::ranges::any_of(Result.items_, [](const auto& Item) { return Item.destinationCommitted_; });
    const bool Complete = Snapshot.state_ == operations::JobState::Completed && !Snapshot.failedItems_ && !Snapshot.skippedItems_
        && !Snapshot.error_ && Result.cleanupErrors_.empty();
    const auto CloseWhenDone = hc::settings::AppSettings().CommittedObject()["options"].toObject()["jobCloseOnSuccess"]
        .toBool(hc::defaults::DefaultValue("options/jobCloseOnSuccess").toBool());
    if (Complete && CloseWhenDone) { busy_ = false; QDialog::accept(); return; }
    QString Text, Detail;
    if (Complete) { Text = tr("이름 변경 완료 · %1개.").arg(Snapshot.completedItems_); Detail = tr("다음 실행은 마스크를 수정한 뒤 진행하세요."); }
    else if (Snapshot.state_ == operations::JobState::Cancelled) Text = tr("이름 변경을 중지했습니다. 압축 파일은 변경되지 않았습니다.");
    else {
        Text = Committed ? tr("일부 이름을 변경하지 못했습니다.") : tr("이름을 변경하지 못했습니다. 압축 파일은 변경되지 않았습니다.");
        if (Snapshot.error_) Detail = hc::ui::ErrorText(*Snapshot.error_);
        for (const auto& Item : Result.items_) if (Detail.isEmpty() && Item.error_) Detail = hc::ui::ErrorText(*Item.error_);
    }
    if (!Committed) { endRun(); preview(); showResult(false, Text, Detail); notifyAuto(); return; }
    // The archive is a new file. Read it again before the next run can use the list.
    endRun(); ready_ = false; setControlsEnabled(false); SetAcceptEnabled(false);
    showResult(Complete, Text, Detail);
    manual_.clear(); affix_.clear();
    const auto Failed = [Guard = QPointer(this)](const QString& Error) {
        if (!Guard) return;
        Guard->SetMessage(tr("변경된 목록을 다시 읽지 못했습니다. 계속하려면 창을 닫고 다시 여세요. %1").arg(Error)); Guard->notifyAuto();
    };
    if (!Complete || !archive_->refresh_) { Failed({}); return; }
    archive_->refresh_([this, Guard = QPointer(this), Names, Failed, Text, Detail](std::optional<operations::ArchiveOperationRequest> Current) {
        if (!Guard || scanStop_.stop_requested()) return;
        if (!Current) { Failed({}); return; }
        auto* Watcher = new QFutureWatcher<Scan>(this); const auto Stop = scanStop_.get_token();
        connect(Watcher, &QFutureWatcher<Scan>::finished, this, [this, Watcher, Failed, Text, Detail, Request = *Current] {
            auto S = Watcher->future().takeResult(); Watcher->deleteLater();
            if (scanStop_.stop_requested()) return;
            if (!S.error_.isEmpty()) { Failed(S.error_); return; }
            archive_->request_ = Request; archive_->request_.sources_ = std::move(S.archiveSources_);
            sources_ = std::move(S.entries_); existing_ = std::move(S.names_);
            ready_ = true; setControlsEnabled(true); computeStemLengths(); updateSummaryHeader();
            preview(); allowExecute_ = false; SetAcceptEnabled(false); SetMessage({}); showResult(true, Text, Detail); notifyAuto();
        });
        Watcher->setFuture(QtConcurrent::run([Request = *Current, Names, Stop] { return ScanArchive(Request, {}, std::uint64_t(Names.size()), Stop, Names); }));
    });
}
void BatchRenameDialog::reject() {
    if (!busy_) { QDialog::reject(); return; }
    if (!CancelButton()->isEnabled()) return;
    if (jobOwner_ && !jobId_.empty()) jobs_->RenameScheduler().Cancel(jobId_); else cancelWhenReady_ = true;
    CancelButton()->setEnabled(false); background_->setEnabled(false);
    jobs::JobProgressLine Line; Line.stage_ = tr("중지하는 중"); Line.state_ = jobs::JobProgressLine::State::Paused; progress_->SetLine(Line);
}
void BatchRenameDialog::closeEvent(QCloseEvent* Event) { if (busy_) { reject(); Event->ignore(); } else DialogShell::closeEvent(Event); }
}
