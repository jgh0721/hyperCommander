#include "stdafx.h"
#include "fileJobUi.hpp"
#include "gitExtraction.hpp"
#include "gitDisplay.hpp"
#include "commonLibs/operations/remotePath.hpp"
#include "HyperCommander/UIs/dialogShell.hpp"
#include <QClipboard>
#include <QDesktopServices>
#include <QTableWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include "UniqueLibs/remote/resumeUpload.hpp"
#include "meta/companionDialog.hpp"
#include "media/mediaDialog.hpp"
#include "plugin/wfxMount.hpp"
#include "ProductContants.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include <QDir>
#include "fileOperationErrorText.hpp"
#include "fileJobInteraction.hpp"
#include "jobProgressText.hpp"
#include "recycle/recycleBin.hpp"
#include "HyperCommander/UIs/permissionDialogs.hpp"
#include "qtMessageDialog.hpp"
#include "qtPathRow.hpp"
#include "commonLibs/Qt/elidedLabel.hpp"
#include "UniqueLibs/qtArchivePassword.hpp"
#include "HyperCommander/UIs/fileToolsDialogs.hpp"
#include "HyperCommander/UIs/fileLockDialog.hpp"
#include "nativeFileLocks.hpp"
#include "settings/appSettings.hpp"
#include "remote/panelLocation.hpp"
#include "remote/peerCommands.hpp"
#include <fmwidgets/JobDelegate.h>
#include <fmwidgets/LabelTone.h>
#include <QGridLayout>
#include "qtJobJournal.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include "HyperCommander/UIs/Components/cmpView.hpp"
#include "commonLibs/columns/builtInColumns.hpp"
#include "nativeWritableStorage.hpp"
#include "nativeFileElevation.hpp"
#include "storageProviders.hpp"
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/operations/writeRecovery.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include <QtConcurrent>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QHeaderView>
#include <QCheckBox>
#include <QSpinBox>
#include <QDateTime>
#include <QStatusBar>
#include <QSignalBlocker>
#include <QGroupBox>
#include <QMenu>
#include <QAction>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include "productFont.hpp"
#include <fmstyle/ThemeManager.h>
#include "qtDialogFrame.hpp"
#include <QScrollArea>
#include <QScreen>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/WrapLayout.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/TransferGraph.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ReorderList.h>
#include <QGridLayout>
#include <QAbstractNativeEventFilter>
#include <shobjidl.h>
#include <wrl/client.h>

using namespace hc::operations;
using namespace hc::storage;
using namespace hc::jobs;

namespace
{
    // Git은 이름을 바꾸거나 서브모듈을 내려받지 않는다. 제외한 항목도 작업 결과에 남긴다.
    struct GitSkips
    {
        std::mutex mutex_;
        std::map<std::string, ItemOutcome> items_;

        bool Exclude(const EntrySnapshot& Entry)
        {
            auto Item = hc::git::Skipped(Entry);
            if (!Item) return false;
            const std::lock_guard Lock(mutex_);
            items_.try_emplace(Entry.id_.key_, std::move(*Item));
            return true;
        }
    };

    class GitCopyCursor final : public IEntryCursor
    {
    public:
        std::unique_ptr<IEntryCursor> inner_;
        std::shared_ptr<GitSkips> skips_;
        Task<EntryPage> Next(std::size_t Max, OperationContext Context) override
        {
            for (;;) {
                auto Page = inner_->Next(Max, Context).get();
                if (!Page.HasValue()) return Ready<EntryPage>(Page.Failure());
                auto& Rows = Page.Value().entries_;
                std::erase_if(Rows, [&](const auto& Row) { return skips_->Exclude(Row); });
                if (Max == 0 || !Rows.empty() || Page.Value().end_) return Ready<EntryPage>(std::move(Page.Value()));
            }
        }
    };

    class GitCopyReader final : public IStorageProvider
    {
    public:
        std::shared_ptr<IStorageProvider> inner_;
        std::shared_ptr<GitSkips> skips_;
        ProviderId Id() const override { return inner_->Id(); }
        ProviderCapabilities Capabilities() const override { return inner_->Capabilities(); }
        bool SupportsFreshEnumerationMetadata() const override { return inner_->SupportsFreshEnumerationMetadata(); }
        Task<SupportDecision> Supports(Operation Op, OperationContext Context) override { return inner_->Supports(Op, Context); }
        Task<EntrySnapshot> Stat(ResourceId Id, OperationContext Context) override { return inner_->Stat(Id, Context); }
        Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext Context) override
        { return inner_->OpenRead(Id, Context); }
        Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
        {
            // 부적합한 이름도 사유와 함께 받아 정상 파일의 날짜와 필터 설정을 유지한다.
            Context.archivePlanning_ = true;
            auto Page = inner_->Enumerate(At, Context).get();
            if (!Page.HasValue()) return Ready<std::unique_ptr<IEntryCursor>>(Page.Failure());
            auto Cursor = std::make_unique<GitCopyCursor>();
            Cursor->inner_ = std::move(Page.Value());
            Cursor->skips_ = skips_;
            std::unique_ptr<IEntryCursor> Result = std::move(Cursor);
            return Ready<std::unique_ptr<IEntryCursor>>(std::move(Result));
        }
    };

    template<class RequestType>
    Result<PreparedJob> PrepareGitCopy(RequestType Request, OperationContext Context);

    template<class RequestType>
    class GitCopyTask final : public IJobTask
    {
    public:
        std::unique_ptr<IJobTask> inner_;
        std::shared_ptr<GitSkips> skips_ = std::make_shared<GitSkips>();
        std::optional<RequestType> selection_;

        // 대화형 작업의 바깥 어댑터는 종료 뒤의 효과를 전달하지 않는다. 복사와
        // 같은 결과 경로로 보내되, 기존 항목 교체 번호가 달라지지 않게 끝에 붙인다.
        bool copied_ = false;
        JobStep Advance(JobStepContext Context) override
        {
            if (!copied_ && inner_) {
                auto Step = inner_->Advance(std::move(Context));
                if (Step.next_ != JobState::Completed) return Step;
                copied_ = true;
                const std::lock_guard Lock(skips_->mutex_);
                if (!skips_->items_.empty()) Step.next_ = JobState::Running;
                return Step;
            }
            if (!selection_) {
                const std::lock_guard Lock(skips_->mutex_);
                JobStep Step{JobState::Completed};
                while (!skips_->items_.empty() && Step.items_.size() < 128) {
                    auto It = skips_->items_.begin();
                    Step.items_.push_back(std::move(It->second));
                    skips_->items_.erase(It);
                }
                if (!skips_->items_.empty()) Step.next_ = JobState::Running;
                return Step;
            }
            // 전체 선택은 패널의 불변 목록을 작업 스레드에서 나누어 읽는다. 폴더의 끝 /와
            // 인코딩된 이름을 파일 시스템 경로로 재조립하면 원본과 달라진다.
            auto& Request = *selection_;
            auto Reader = Request.selection_->Provider();
            const auto Offset = Request.sources_.size();
            auto Page = Request.selection_->Read(Offset, 256, Context.operation_);
            const auto Failed = [](Error Reason) {
                JobStep Step{JobState::Failed};
                Step.error_ = std::move(Reason);
                return Step;
            };
            if (!Page.HasValue()) return Failed(Page.Failure());
            const auto Count = Request.selection_->Count();
            if (Page.Value().entries_.empty() || Page.Value().entries_.size() > Count - Offset)
                return Failed({ErrorCategory::InvalidRequest, "invalid-selection-batch"});
            for (auto& Row : Page.Value().entries_) {
                if (Row.id_.providerId_ != Reader->Id() || !hc::git::InSelection(Row, Request.selectionRoot_))
                    return Failed({ErrorCategory::InvalidRequest, "selection-container-mismatch"});
                Request.sources_.push_back({std::move(Row), Reader, {}});
            }
            JobStep Step{JobState::Preparing};
            if (Request.sources_.size() < Count) return Step;
            Request.selection_.reset();
            auto Work = PrepareGitCopy(std::move(Request), Context.operation_);
            selection_.reset();
            if (!Work.HasValue()) return Failed(Work.Failure());
            inner_ = std::move(Work.Value().task_);
            Step.nextLanes_ = TakeJobLanes(Work.Value().request_);
            return Step;
        }
        CompletedEffects TakeCompletedEffects() override
        {
            auto Effects = inner_ ? inner_->TakeCompletedEffects() : CompletedEffects{};
            const std::lock_guard Lock(skips_->mutex_);
            for (auto& [Key, Item] : skips_->items_) Effects.items_.push_back(std::move(Item));
            return Effects;
        }
        std::vector<Error> Finalize(JobState State) override
        {
            if (!inner_) return {};
            inner_->finalizeProgress_ = finalizeProgress_;
            return inner_->Finalize(State);
        }
    };

    template<class RequestType>
    Result<PreparedJob> PrepareGitCopy(RequestType Request, OperationContext Context)
    {
        const auto Prepare = [&](RequestType Input) {
            if constexpr (std::is_same_v<RequestType, FileOperationRequest>) return PrepareFileOperation(std::move(Input), Context);
            else return PrepareArchiveOperation(std::move(Input), Context);
        };
        auto Task = std::make_unique<GitCopyTask<RequestType>>();
        if (Request.selection_) {
            // 선택 크기와 대상 유효성 검사는 일반 복사와 동일하게 수행한다.
            auto Prepared = Prepare(Request);
            if (!Prepared.HasValue()) return Prepared.Failure();
            Task->selection_ = std::move(Request);
            Prepared.Value().task_ = std::move(Task);
            return Prepared;
        }
        // 같은 이름의 서로 다른 변경 파일이 덮이지 않게, 저장소 기준 원래 경로를 사용한다.
        // 이름을 표시할 때만 쓰는 화살표와 인코딩된 주소는 대상 경로에 들어가지 않는다.
        QSet<QString> Destinations;
        for (auto& Source : Request.sources_) {
            auto& Entry = Source.entry_;
            if (!Entry.hints_.contains("git.path")) continue;
            if (hc::git::Skipped(Entry)) continue;
            const auto Relative = hc::git::RelativePath(Entry);
            const bool Gather = Entry.hints_.contains("git.gather");
            if (const auto Slash = Relative.lastIndexOf('/'); Slash > 0) {
                if constexpr (std::is_same_v<RequestType, FileOperationRequest>) {
                    if (!Request.destinationName_.empty()) continue;
                    Request.createParents_ = true;
                }
                Source.relativeParent_ = Relative.left(Slash).replace('/', '\\').toStdString();
            }
            const auto Key = QString::fromUtf8(Relative).toCaseFolded();
            if (Destinations.contains(Key)) {
                if (Gather) return Error{ErrorCategory::InvalidRequest, "windows-name-collision"};
                Entry.hints_["git.copyError"] = "windows-name-collision";
            } else Destinations.insert(Key);
        }
        std::erase_if(Request.sources_, [&](const auto& Source) { return Task->skips_->Exclude(Source.entry_); });
        for (auto& Source : Request.sources_) {
            if (!Source.entry_.directory_ || !Source.reader_ || Source.reader_->Id().value_ != "git") continue;
            auto Reader = std::make_shared<GitCopyReader>();
            Reader->inner_ = Source.reader_;
            Reader->skips_ = Task->skips_;
            Source.reader_ = Reader;
        }
        if (Request.sources_.empty()) {
            PreparedJob Empty;
            Empty.task_ = std::move(Task);
            return Empty;
        }
        if constexpr (std::is_same_v<RequestType, FileOperationRequest>)
            Request.continueSelectedFiles_ = Request.sources_.size() <= 64 &&
                std::none_of(Request.sources_.begin(), Request.sources_.end(), [](const auto& Item) { return Item.entry_.directory_; });
        auto Prepared = Prepare(std::move(Request));
        if (!Prepared.HasValue()) return Prepared.Failure();
        Task->inner_ = std::move(Prepared.Value().task_);
        Prepared.Value().task_ = std::move(Task);
        return Prepared;
    }

    // The dialog which shows this job by itself, if it is still open.
    QWidget* HostOf(const std::string& Id)
    {
        for (auto* Window : QApplication::topLevelWidgets())
            if (Window->isVisible() && Window->property(hc::filetools::HostedJobProperty).toString() == QString::fromStdString(Id)) return Window;
        return nullptr;
    }
    // 화면에서 시작한 작업의 쓰기 방식. 설정을 읽지 않는 호출자는 기본값(강제 저장, 서버 측 복사 꺼짐)을 쓴다.
    void ApplyWriteSettings(hc::storage::OperationContext& Context)
    {
        const auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject();
        const auto Enabled = [&](const char* Key) { return Options[QLatin1String(Key)].toBool(hc::defaults::DefaultValue(QStringLiteral("options/") + QLatin1String(Key)).toBool()); };
        Context.flushFileContents_ = !Enabled("delayedFileWrites");
        Context.serverSideCopy_ = Enabled("serverSideCopy");
    }
    enum ManagerTab { IncompleteTab, DeferredTab, ResponseTab, HistoryTab };
    constexpr int managerWideWidth = 900;
    class FileProgressDialog final : public QDialog
    {
    public:
        using QDialog::QDialog;
        std::function<void()> background_;
        void reject() override { if (background_) background_(); else QDialog::reject(); }
    };
    QString StateText(JobState State)
    {
        switch (State)
        {
        case JobState::Queued: return QObject::tr("대기");
        case JobState::Preparing: return QObject::tr("항목 확인 중");
        case JobState::Running: return QObject::tr("실행 중");
        case JobState::WaitingForUser: return QObject::tr("응답 필요");
        case JobState::Paused: return QObject::tr("일시 중지");
        case JobState::Committing: return QObject::tr("변경 확정 중");
        case JobState::Completed: return QObject::tr("완료");
        case JobState::Failed: return QObject::tr("실패");
        case JobState::Cancelled: return QObject::tr("취소됨");
        }
        return {};
    }
    // 작업 기록에는 원래 위치를 그대로 남긴다. 화면에 보일 때는 DisplayPath를 쓴다.
    QString StoredPath(const std::string& Value)
    {
        if (Value == Serialize(Locator{})) return {};
        if (Value.starts_with("git://")) return QString::fromStdString(Value);
        const auto At = ParseLocator(Value);
        if (At.HasValue() && hc::remote::panel::IsRemote(At.Value())) return hc::remote::panel::Path(At.Value());
        if (hc::remote::panel::IsRemote(QString::fromStdString(Value))) return QString::fromStdString(Value);
        if (!At.HasValue()) return QDir::toNativeSeparators(QString::fromStdString(Value));
        auto Path = QString::fromStdString(At.Value().root_);
        if (At.Value().kind_ == LocatorKind::Plugin && Path.startsWith("git://")) return Path;
        if (At.Value().nesting_.empty() && At.Value().kind_ == LocatorKind::Local) return hc::recycle::DisplayPath(QDir::toNativeSeparators(Path));
        for (const auto& Hop : At.Value().nesting_) {
            const auto Entry = QString::fromStdString(Hop.entry_);
            // The archive boundary already separates a root item from its container.
            Path += " > " + (Entry == "/" || Entry == "\\" ? QString{} : Entry);
        }
        return QDir::toNativeSeparators(Path);
    }
    QString DisplayPath(const std::string& Value)
    {
        const auto Path = StoredPath(Value);
        return Path.startsWith("git://") ? hc::ui::GitDisplay(Path) : hc::remote::panel::Readable(Path);
    }
    // 머리와 본문에 같은 여백을 적용한다. 표준 스타일의 항목 안쪽 여백은 DPI에 따라 달라진다.
    constexpr int GitCellInset = 16;
    class GitReportHeader final : public QHeaderView
    {
    public:
        explicit GitReportHeader(QWidget* Owner) : QHeaderView(Qt::Horizontal, Owner) {}
    private:
        void paintSection(QPainter* Painter, const QRect& Area, int Column) const override
        {
            using fm::style::Token;
            const auto& Colors = fm::style::themeColorsFor(this);
            QLinearGradient Shade(Area.topLeft(), Area.bottomLeft());
            Shade.setColorAt(0, Colors[Token::Surface]);
            Shade.setColorAt(1, Colors[Token::Alt]);
            Painter->save();
            Painter->fillRect(Area, Shade);
            Painter->setPen(Colors[Token::Line]);
            Painter->drawLine(Area.bottomLeft(), Area.bottomRight());
            if (Column == 0) Painter->drawLine(Area.topRight(), Area.bottomRight());
            Painter->setPen(Colors[Token::Fg]);
            Painter->drawText(Area.adjusted(GitCellInset, 0, -GitCellInset, 0), Qt::AlignVCenter | Qt::AlignLeft,
                model()->headerData(Column, Qt::Horizontal).toString());
            Painter->restore();
        }
    };

    class GitReportCell final : public QStyledItemDelegate
    {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
        {
            using fm::style::Token;
            auto Item = Option;
            initStyleOption(&Item, Index);
            const auto Text = std::exchange(Item.text, QString{});
            const auto* Widget = Option.widget;
            if (!Widget) return;
            Widget->style()->drawControl(QStyle::CE_ItemViewItem, &Item, Painter, Widget);
            const auto& Colors = fm::style::themeColorsFor(Widget);
            const auto Area = Item.rect.adjusted(GitCellInset, 0, -GitCellInset, 0);
            Painter->save();
            Painter->setFont(Item.font);
            Painter->setPen(Item.state & QStyle::State_Selected ? Item.palette.color(QPalette::HighlightedText)
                : Colors[Index.column() ? Token::Fg2 : Token::Fg]);
            Painter->drawText(Area, Qt::AlignVCenter | Qt::AlignLeft, Item.fontMetrics.elidedText(Text, Qt::ElideRight, Area.width()));
            Painter->restore();
        }
    };

    class GitCopyReport final : public hc::ui::DialogShell
    {
    public:
        GitCopyReport(QWidget* Parent, const JobResult& Result)
            : DialogShell(tr("커밋 폴더에서 복사한 결과"), Parent)
        {
            setAttribute(Qt::WA_DeleteOnClose);
            setObjectName("hc.git.copyResult");
            EnableCompactLayout(720);
            const auto& Snapshot = Result.snapshot_;
            const auto Folder = QDir::toNativeSeparators(StoredPath(Snapshot.metadata_.destination_));
            auto Title = tr("%1개를 복사했고 %2개는 건너뛰었습니다").arg(Snapshot.completedItems_).arg(Snapshot.skippedItems_);
            if (Snapshot.failedItems_) Title += tr(" · %1개는 실패했습니다").arg(Snapshot.failedItems_);
            SetTitle(Title);
            SetSummary(tr("%1 · %2").arg(Folder, QLocale().formattedDataSize(qint64(Snapshot.progress_.bytesDone_), 1)));
            if (auto* Header = findChild<fm::ui::DialogHeader*>()) {
                Header->setGlyph(Snapshot.failedItems_ ? fm::ui::glyph::Warning : fm::ui::glyph::CheckCircle);
                Header->setTone(Snapshot.failedItems_ ? fm::ui::DialogHeader::Warn : fm::ui::DialogHeader::Info);
            }
            auto* Table = new QTableWidget(0, 2, this);
            Table->setObjectName("hc.git.skipped");
            Table->setHorizontalHeader(new GitReportHeader(Table));
            Table->setItemDelegate(new GitReportCell(Table));
            Table->setHorizontalHeaderLabels({tr("건너뛴 항목"), tr("이유")});
            Table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            Table->horizontalHeader()->setFixedHeight(32);
            Table->horizontalHeader()->setStretchLastSection(true);
            Table->verticalHeader()->setMinimumSectionSize(32);
            Table->verticalHeader()->setDefaultSectionSize(32);
            Table->setShowGrid(false);
            Table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            const auto Style = [Table] {
                const auto& Colors = fm::style::themeColorsFor(Table);
                Table->setStyleSheet(QString("QTableWidget { border:1px solid %1; border-radius:6px; background:%2; }")
                    .arg(Colors[fm::style::Token::Line].name(), Colors[fm::style::Token::Surface].name()));
                Table->horizontalHeader()->viewport()->update();
                Table->viewport()->update();
            };
            Style();
            connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Table, Style);
            Table->setColumnWidth(0, 250);
            Table->verticalHeader()->hide();
            Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
            Table->setSelectionBehavior(QAbstractItemView::SelectRows);
            QStringList Text;
            for (const auto& Item : Result.items_) {
                if (Item.status_ != ItemOutcome::Status::Skipped || !Item.error_) continue;
                const auto& Code = Item.error_->code_;
                const auto Reason = Code == "git.submodule" ? tr("다른 저장소를 가리키는 서브모듈이라 내용이 없음") :
                    Code == "windows-name-invalid" ? tr("Windows에서 쓸 수 없는 이름") :
                    Code == "windows-name-collision" ? tr("Windows에서 이름이 겹칩니다.") : hc::ui::ErrorText(*Item.error_);
                const auto At = hc::git::ParseLocation(StoredPath(Item.item_));
                const auto Name = QDir::toNativeSeparators(At ? hc::git::DisplayPath(At->path_) : DisplayPath(Item.item_));
                const int Row = Table->rowCount();
                Table->insertRow(Row);
                Table->setItem(Row, 0, new QTableWidgetItem(Name));
                Table->setItem(Row, 1, new QTableWidgetItem(Reason));
                Text << Name + "\t" + Reason;
            }
            Table->setFixedHeight(34 + qBound(1, Table->rowCount(), 8) * 32);
            BodyLayout()->addWidget(Table);
            if (quint64(Table->rowCount()) < Snapshot.skippedItems_)
                SetMessage(tr("나머지 항목은 파일 작업 이력에서 확인하십시오."));
            auto* Copy = new fm::ui::Button(tr("목록 복사(&L)"), this);
            auto* Open = new fm::ui::Button(tr("폴더 열기(&F)"), this);
            Copy->setEnabled(!Text.isEmpty());
            Open->setEnabled(QDir::isAbsolutePath(Folder));
            connect(Copy, &QPushButton::clicked, this, [Text] { QApplication::clipboard()->setText(Text.join("\n")); });
            connect(Open, &QPushButton::clicked, this, [Folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(Folder)); });
            FooterLayout()->insertStretch(1);
            FooterLayout()->insertWidget(2, Copy);
            FooterLayout()->insertWidget(3, Open);
            CancelButton()->hide();
            AcceptButton()->setText(tr("닫기(&C)"));
            FitToContents();
        }
    };

    QString Toward(const QString& Name)
    {
        // 번역한 문장은 조사가 없어 두 문장을 따로 둔다.
        return hc::ui::DirectionParticle(Name) == QStringLiteral("으로") ? QObject::tr("%1으로").arg(Name) : QObject::tr("%1로").arg(Name);
    }
    // 여러 개를 고른 작업은 첫 항목보다 고른 폴더의 이름이 알아보기 쉽다. 드라이브 맨 위에서 골랐으면 첫 항목으로 부른다.
    std::string CountedLabel(const std::string& First, const Locator& At, uint64_t Count)
    {
        if (Count < 2) return First;
        namespace R = hc::remote::panel;
        QString Folder;
        if (!R::IsRemote(At)) Folder = QFileInfo(QDir::fromNativeSeparators(QString::fromStdString(At.root_))).dir().dirName();
        else if (const auto Parent = R::Up(At)) Folder = R::LastSegment(*Parent, hc::settings::AppSettings().CommittedObject()["connections"].toObject());
        if (Folder.endsWith('!')) Folder.chop(1);
        if (Folder.isEmpty() || Folder.endsWith(':')) Folder = QString::fromStdString(First);
        return QObject::tr("%1 (%2개)").arg(Folder, QLocale().toString(qulonglong(Count))).toStdString();
    }
    // Read the current connection name from the UUID. Opening history never contacts the remote side.
    struct JobEndpoints
    {
        // The row already names the server, so the details show only the folder on it.
        QString source_, destination_, note_, folder_;
        QJsonObject connection_;
        bool upload_ = false, wfx_ = false;
        // 다른 PC가 끼는 작업. runs_는 그 PC가 혼자 실행하는 작업일 때 그 PC의 이름이다.
        bool peer_ = false;
        QString runs_;
        explicit JobEndpoints(const JobMetadata& Meta)
            : source_(StoredPath(Meta.source_)), destination_(StoredPath(Meta.destination_))
        {
            namespace R = hc::remote::panel;
            peer_ = R::IsPeer(source_) || R::IsPeer(destination_);
            if (peer_) {
                upload_ = R::IsPeer(destination_);
                const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
                const auto Place = [&](QString& Path) {
                    if (Path.startsWith("wfx:")) return Path.section(':', 1, 1);
                    const auto At = R::IsRemote(Path) ? R::ParsePath(Path) : std::nullopt;
                    if (!At) return QObject::tr("내 PC");
                    const auto Name = R::IsPeer(*At) ? R::PcLabel(R::Id(*At)) : R::Profile(Profiles, R::Id(*At))["name"].toString();
                    if (&Path == &destination_) folder_ = R::IsPeer(*At) ? R::PcFolder(*At) : R::Label(*At, Profiles, true);
                    Path = R::Label(*At, Profiles, true);
                    return Name;
                };
                const auto From = Place(source_);
                const bool Alone = destination_.isEmpty();
                const auto To = Alone ? From : Place(destination_);
                if (QString::fromStdString(Meta.requestedBy_).startsWith("hc://"))
                    runs_ = R::PcLabel(QString::fromStdString(Meta.requestedBy_).section('/', 2, 2));
                note_ = !runs_.isEmpty() || Alone ? QObject::tr("%1에서 실행").arg(runs_.isEmpty() ? From : runs_)
                    : QObject::tr("%1에서 %2").arg(From, Toward(To));
                return;
            }
            upload_ = R::IsRemote(destination_);
            auto& Endpoint = upload_ ? destination_ : source_;
            if (R::IsRemote(Endpoint)) {
                const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
                const auto Id = Endpoint.section('/', 2, 2);
                connection_ = R::Profile(Profiles, Id);
                const auto Name = connection_["name"].toString(Id);
                note_ = upload_ ? Toward(Name) : QObject::tr("%1에서").arg(Name);
                if (auto L = R::ParsePath(Endpoint, R::Charset(connection_))) {
                    Endpoint = R::Label(*L, Profiles);
                    const auto Folder = R::Label(*L, Profiles, true);
                    if (upload_ && Folder.startsWith(Name + ":/")) folder_ = Folder.mid(Name.size() + 1);
                }
            } else if (destination_.startsWith("wfx:") || source_.startsWith("wfx:")) {
                wfx_ = true;
                upload_ = destination_.startsWith("wfx:");
                auto& Path = upload_ ? destination_ : source_;
                // 연결 번호 대신 플러그인이 정한 이름을 보인다. 끊긴 연결이면 전과 같다.
                const auto Mounted = hc::wfx::Mounts::Shared().Find(Path);
                const auto Name = Mounted ? Mounted->Name() : Path.section(':', 1, 1);
                note_ = upload_ ? QObject::tr("%1 플러그인으로").arg(Name) : QObject::tr("%1 플러그인에서").arg(Name);
            } else if (!Meta.requestedBy_.empty()) {
                note_ = QString::fromStdString(Meta.requestedBy_);
            } else {
                note_ = destination_.isEmpty() ? QFileInfo(source_).dir().dirName() : QDir(destination_).dirName();
                if (note_.isEmpty()) note_ = destination_.isEmpty() ? source_ : destination_;
            }
        }
    };
    QStringList RemoteKeys(const JobSnapshot& Snapshot)
    {
        QStringList Keys;
        for (const auto& Path : {StoredPath(Snapshot.metadata_.source_), StoredPath(Snapshot.metadata_.destination_)})
            if (hc::remote::panel::IsRemote(Path) && !Keys.contains(Path.section('/', 2, 2))) Keys.append(Path.section('/', 2, 2));
        return Keys;
    }
    bool Disconnected(const JobSnapshot& Snapshot)
    {
        return Snapshot.interaction_ && Snapshot.interaction_->reason_.starts_with("network-disconnected:");
    }
    // 그 PC에서 계속 실행 중이지만 지금은 상태를 알 수 없는 작업.
    bool Unseen(const JobSnapshot& Snapshot) { return Snapshot.external_ && Snapshot.lostUtcMs_ && !IsTerminal(Snapshot.state_); }
    QString UnseenText(const JobSnapshot& Snapshot)
    {
        const auto Seen = QDateTime::fromMSecsSinceEpoch(Snapshot.lostUtcMs_);
        return QObject::tr("%1에서 계속하는 중 · 마지막 확인 %2").arg(JobEndpoints(Snapshot.metadata_).runs_,
            Seen.toString(Seen.date() == QDate::currentDate() ? "HH:mm" : "M/d HH:mm"));
    }
    QString OperationText(JobKind Kind)
    {
        switch (Kind) {
        case JobKind::Copy: return QObject::tr("복사");
        case JobKind::Move: return QObject::tr("이동");
        case JobKind::Delete: return QObject::tr("영구 삭제");
        case JobKind::Recycle: return QObject::tr("휴지통으로 이동");
        case JobKind::RecycleRestore: return QObject::tr("휴지통에서 복원");
        case JobKind::RecycleEmpty: return QObject::tr("휴지통 비우기");
        case JobKind::Extract: return QObject::tr("압축 해제");
        case JobKind::ArchiveCreate: return QObject::tr("압축 파일 생성");
        case JobKind::ArchiveSeparate: return QObject::tr("압축 파일 개별 생성");
        case JobKind::IsoCreate: return QObject::tr("ISO 생성");
        case JobKind::ArchiveAdd: return QObject::tr("압축에 추가");
        case JobKind::ArchiveMove: return QObject::tr("압축 내부 이동");
        case JobKind::ArchiveDelete: return QObject::tr("압축 내부 삭제");
        case JobKind::ArchiveRename: return QObject::tr("압축 내부 이름 변경");
        case JobKind::ArchiveMakeDirectory: return QObject::tr("압축 내부 새 폴더");
        case JobKind::Rename: return QObject::tr("이름 변경");
        case JobKind::BatchRename: return QObject::tr("다중 이름 변경");
        case JobKind::RenameUndo: return QObject::tr("이름 변경 실행 취소");
        case JobKind::RenameRedo: return QObject::tr("이름 변경 다시 실행");
        case JobKind::RenameResume: return QObject::tr("중단된 이름 변경 이어 실행");
        case JobKind::RenameRestore: return QObject::tr("중단된 이름 변경 원래 이름 복구");
        case JobKind::MediaConvert: return QObject::tr("포맷 변환");
        case JobKind::ComicInfoSave: return QObject::tr("만화 정보 저장");
        case JobKind::ComicInfoUndo: return QObject::tr("만화 정보 되돌리기");
        case JobKind::MakeLink: return QObject::tr("링크 만들기");
        case JobKind::MakeFile: return QObject::tr("새 파일");
        case JobKind::MakeDirectory: return QObject::tr("새 폴더");
        case JobKind::SecurityChange: return QObject::tr("소유권·권한 변경");
        case JobKind::SecurityRestore: return QObject::tr("원래 권한 복원");
        default: return {};
        }
    }
    // 다른 PC의 작업 이름. 압축 만들기는 시안(PeerJobs)처럼 '압축 · 이름'으로 줄인다.
    QString PeerJobName(JobKind Kind, const QString& Label)
    {
        return (Kind == JobKind::ArchiveCreate ? QObject::tr("압축") : OperationText(Kind)) + QStringLiteral(" · ") + Label;
    }
    QString JobStatusText(const JobSnapshot& Snapshot)
    {
        if (Snapshot.error_ && Snapshot.error_->code_ == "job-interrupted") return QObject::tr("중단 · 확인 필요");
        if (!IsTerminal(Snapshot.state_)) {
            if (Snapshot.external_ && (Unseen(Snapshot) || Snapshot.state_ == JobState::Queued) && !Snapshot.deferred_) {
                namespace R = hc::remote::panel;
                const auto Link = R::Sessions::Shared().Status(QString::fromStdString(Snapshot.metadata_.requestedBy_).section('/', 2, 2));
                if (Link == R::State::Updating) return QObject::tr("업데이트 기다리는 중");
                if (Unseen(Snapshot)) return QObject::tr("연결 끊김");
                if (Link != R::State::Ready) return QObject::tr("연결 기다리는 중");
            }
            if (Snapshot.cancelRequested_) return QObject::tr("취소 후 정리 중");
            if (Snapshot.interaction_ && Snapshot.interaction_->reason_ == "network-disconnected:auth.wait")
                return QObject::tr("비밀번호 필요");
            if (Snapshot.interaction_ && Snapshot.interaction_->reason_.starts_with("network-disconnected:")) {
                namespace R = hc::remote::panel;
                auto Now = R::State::Ready;
                const auto Keys = RemoteKeys(Snapshot);
                for (const auto& Key : Keys)
                    if (const auto Link = R::Sessions::Shared().Status(Key); Link != R::State::Ready) Now = Link;
                if (Now == R::State::Waiting) return QObject::tr("비밀번호 필요");
                if (Now == R::State::Updating) return QObject::tr("업데이트 기다리는 중");
                if (Now == R::State::Connecting || Now == R::State::Retrying || (Now == R::State::Ready && !Keys.isEmpty()))
                    return QObject::tr("다시 연결 중");
                if (!Keys.isEmpty()) return QObject::tr("연결 끊김");
            }
            if (Snapshot.interaction_ && Snapshot.interaction_->provider_
                && Snapshot.interaction_->provider_->kind_ == hc::storage::ProviderInteractionKind::WfxResume) return QObject::tr("이어받기 선택");
            if (Snapshot.progress_.noTransferProgress_) return QObject::tr("진행 알림 없음");
            if (Snapshot.deferred_) return Snapshot.pauseRequested_ ? QObject::tr("대기열 · 일시 중지 요청됨") : QObject::tr("대기열 · 시작 대기");
            if (Snapshot.pauseRequested_ && Snapshot.state_ != JobState::Paused)
                return StateText(Snapshot.state_) + QObject::tr(" · 일시 중지 요청 중");
            if (Snapshot.wait_.reason_ == JobWaitReason::BackgroundLimit) return QObject::tr("실행 슬롯 대기");
            if (Snapshot.wait_.reason_ == JobWaitReason::Resource)
                return Snapshot.wait_.IsPathConflict() ? QObject::tr("경로 대기") : QObject::tr("처리기 대기");
        }
        const auto Kind = BaseKind(Snapshot.metadata_.kind_);
        if (Snapshot.state_ == JobState::Running && (Kind == JobKind::Copy || Kind == JobKind::Move)
            && Snapshot.progress_.phase_ == JobPhase::Copying) {
            const JobEndpoints Paths(Snapshot.metadata_);
            if (Paths.wfx_ || !Paths.connection_.isEmpty() || (Paths.peer_ && Paths.runs_.isEmpty())) return QObject::tr("전송 중");
        }
        if ((Kind == JobKind::Copy || Kind == JobKind::Move || Kind == JobKind::Delete || Kind == JobKind::Recycle)
            && (Snapshot.state_ == JobState::Preparing || Snapshot.state_ == JobState::Running || Snapshot.state_ == JobState::Committing)) {
            const auto Phase = Snapshot.progress_.phase_;
            if (Phase == JobPhase::None) return QObject::tr("작업 대상 확인 중");
            return QObject::tr("%1 중").arg(PhaseText(Phase, Snapshot.metadata_.kind_));
        }
        // Reading the list keeps "항목 확인 중"; a rewrite names its stage.
        if (IsArchiveChange(Kind) && (Snapshot.state_ == JobState::Preparing || Snapshot.state_ == JobState::Running)
            && Snapshot.progress_.phase_ != JobPhase::None && Snapshot.progress_.phase_ != JobPhase::Preparing)
            return QObject::tr("%1 중").arg(PhaseText(Snapshot.progress_.phase_, Kind));
        return StateText(Snapshot.state_);
    }
    QString DurationText(qint64 Seconds)
    {
        Seconds = std::max<qint64>(0, Seconds);
        if (Seconds >= 3600) return QObject::tr("%1시간 %2분 %3초").arg(Seconds / 3600).arg(Seconds / 60 % 60).arg(Seconds % 60);
        if (Seconds >= 60) return QObject::tr("%1분 %2초").arg(Seconds / 60).arg(Seconds % 60);
        return QObject::tr("%1초").arg(Seconds);
    }
    uint64_t RateValue(const JobSnapshot& Snapshot)
    {
        const auto Mode = ProgressRate(Snapshot);
        return Mode == RateMode::Files ? Snapshot.progress_.deletedFiles_.value_or(0)
            : Mode == RateMode::Items ? ProcessedItems(Snapshot)
            : Snapshot.progress_.workTotal_ ? Snapshot.progress_.workDone_.value_or(0) : Snapshot.progress_.bytesDone_;
    }
    std::optional<uint64_t> DiscoveredTransferTotal(const JobSnapshot& Snapshot, RateMode Mode)
    {
        const auto Kind = BaseKind(Snapshot.metadata_.kind_);
        const auto& Progress = Snapshot.progress_;
        if (Mode == RateMode::Bytes && (Kind == JobKind::Copy || Kind == JobKind::Move)
            && !Progress.bytesTotal_ && !Progress.workTotal_ && Progress.discoveredBytes_.value_or(0) > 0 && !IsTerminal(Snapshot.state_))
            return Progress.discoveredBytes_;
        return {};
    }
    QString RemainingTime(const JobSnapshot& Snapshot, double Rate)
    {
        if (IsTerminal(Snapshot.state_) || Snapshot.state_ == JobState::Paused || Rate <= 0) return {};
        const auto& Progress = Snapshot.progress_;
        const auto Mode = ProgressRate(Snapshot);
        auto Total = Mode == RateMode::Files ? (Progress.plannedItems_ ? Progress.discoveredFiles_ : std::optional<uint64_t>{})
            : Mode == RateMode::Items ? Progress.plannedItems_ : Progress.workTotal_ ? Progress.workTotal_ : Progress.bytesTotal_;
        const auto DiscoveredTotal = DiscoveredTransferTotal(Snapshot, Mode);
        if (DiscoveredTotal) Total = DiscoveredTotal;
        const auto Done = RateValue(Snapshot);
        if (!Total || *Total <= Done) return {};
        const auto Seconds = std::round((*Total - Done) / Rate);
        const auto Format = DiscoveredTotal ? QObject::tr("약 %1 (확인한 항목 기준)") : QObject::tr("약 %1");
        return Seconds < double(INT64_MAX) ? Format.arg(DurationText(qint64(Seconds))) : QString{};
    }
    bool CloseFinishedJob(const JobResult& Result)
    {
        const auto& Snapshot = Result.snapshot_;
        if ((Snapshot.state_ != JobState::Completed && Snapshot.state_ != JobState::Cancelled) || !Result.cleanupErrors_.empty()) return false;
        if (Snapshot.error_ && Snapshot.error_->category_ != ErrorCategory::Cancelled) return false;
        const auto CancelledFailures = std::ranges::count_if(Result.items_, [](const auto& Item) {
            return Item.status_ == ItemOutcome::Status::Failed && Item.error_ && Item.error_->category_ == ErrorCategory::Cancelled;
        });
        return Snapshot.failedItems_ == 0 || (Snapshot.state_ == JobState::Cancelled && Snapshot.failedItems_ == uint64_t(CancelledFailures));
    }
}

class FileJobUi::TaskbarProgress final : public QAbstractNativeEventFilter
{
public:
    explicit TaskbarProgress(QWidget* Window) : window_(Window), buttonCreated_(RegisterWindowMessageW(L"TaskbarButtonCreated"))
    {
        qApp->installNativeEventFilter(this);
    }

    ~TaskbarProgress() override
    {
        qApp->removeNativeEventFilter(this);
        if (taskbar_ && window_ && window_->internalWinId())
            taskbar_->SetProgressState(reinterpret_cast<HWND>(window_->internalWinId()), TBPF_NOPROGRESS);
    }

    void Update(const std::vector<JobSnapshot>& Snapshots)
    {
        size_t Active = 0, Known = 0;
        double Sum = 0;
        for (const auto& Snapshot : Snapshots) {
            if (IsTerminal(Snapshot.state_) || Snapshot.deferred_) continue;
            ++Active;
            if (const auto Fraction = JobFraction(Snapshot)) {
                ++Known;
                Sum += *Fraction;
            }
        }
        // Average percentages so byte-counted and item-counted jobs can share
        // the same bar. An unknown total makes the entire estimate indeterminate.
        const auto State = !Active ? TBPF_NOPROGRESS : Known < Active ? TBPF_INDETERMINATE : TBPF_NORMAL;
        publish(State, State == TBPF_NORMAL ? static_cast<int>(1000 * Sum / Active) : 0);
    }

private:
    bool nativeEventFilter(const QByteArray& Type, void* Message, qintptr*) override
    {
        if (Type != "windows_generic_MSG" || !buttonCreated_ || !window_) return false;
        const auto* Native = static_cast<MSG*>(Message);
        if (Native->message == buttonCreated_ && Native->hwnd == reinterpret_cast<HWND>(window_->internalWinId())) {
            taskbar_.Reset();
            published_.reset();
        }
        return false;
    }

    void publish(TBPFLAG State, int Value)
    {
        const auto Window = window_ ? reinterpret_cast<HWND>(window_->internalWinId()) : nullptr;
        if (!Window) return;
        if (Window != hwnd_) {
            hwnd_ = Window;
            published_.reset();
            if (buttonCreated_) ChangeWindowMessageFilterEx(Window, buttonCreated_, MSGFLT_ALLOW, nullptr);
        }
        const auto Progress = std::pair{State, Value};
        if (published_ == Progress || (!taskbar_ && State == TBPF_NOPROGRESS)) return;
        if (!taskbar_) {
            if (FAILED(CoCreateInstance(__uuidof(TaskbarList), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(taskbar_.GetAddressOf())))) return;
            if (FAILED(taskbar_->HrInit())) { taskbar_.Reset(); return; }
        }
        if ((!published_ || published_->first != State) && FAILED(taskbar_->SetProgressState(Window, State))) {
            published_.reset();
            return;
        }
        if (State == TBPF_NORMAL && FAILED(taskbar_->SetProgressValue(Window, Value, 1000))) {
            published_.reset();
            return;
        }
        published_ = Progress;
    }

    QPointer<QWidget> window_;
    UINT buttonCreated_;
    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar_;
    std::optional<std::pair<TBPFLAG, int>> published_;
};

FileJobUi::FileJobUi(QWidget* Main, std::shared_ptr<hc::commands::EventHub> Events)
    : QObject(Main), service_([&] {
        const auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject();
        return FileJobService::Acquire(std::move(Events),
            Options["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()),
            Options["saveJobProgress"].toBool(hc::defaults::DefaultValue("options/saveJobProgress").toBool()),
            Options["jobConcurrency"].toInt(hc::defaults::DefaultValue("options/jobConcurrency").toInt()));
    }()), scheduler_(service_->Scheduler()), main_(Main)
{
    service_->Attach();
    hc::passwords::ArchiveLocation = [](const QString& Place) {
        namespace R = hc::remote::panel;
        const auto At = R::ParsePath(Place);
        return At ? R::Label(*At, hc::settings::AppSettings().CommittedObject()["connections"].toObject(), true) : Place;
    };
    previousPermissionController_=QCoreApplication::instance()->property("hc.permission.controller").value<QObject*>();
    QCoreApplication::instance()->setProperty("hc.permission.controller",QVariant::fromValue<QObject*>(this));
    Main->installEventFilter(this);
    const auto Defaults = hc::settings::AppSettings().CommittedObject()["options"].toObject();
    managerAutoSize_ = Defaults["jobManagerAutoSize"].toBool(hc::defaults::DefaultValue("options/jobManagerAutoSize").toBool());
    SetFileJobPersistence(service_->Journal(), Defaults["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()), Defaults["saveJobProgress"].toBool(hc::defaults::DefaultValue("options/saveJobProgress").toBool()));
    appliedConcurrency_ = Defaults["jobConcurrency"].toInt(hc::defaults::DefaultValue("options/jobConcurrency").toInt());
    auto* Progress = new FileProgressDialog(Main, Qt::Dialog | Qt::FramelessWindowHint);
    Progress->background_ = [Guard = QPointer<FileJobUi>(this)] { if (Guard) Guard->Background(); };
    dialog_ = Progress;
    dialog_->setObjectName("hc.fileJobs");
    dialog_->setWindowTitle(tr("파일 작업"));
    dialog_->resize(790, 480);
    dialog_->setMinimumWidth(520);
    dialog_->installEventFilter(this);
    auto* Layout = new QVBoxLayout(dialog_);
    // Metrics and interaction rows grow after the window first opens. Keep
    // their minimum height enforced so the graph cannot cover its controls.
    Layout->setVerticalSizeConstraint(QLayout::SetMinimumSize);
    Layout->setSpacing(18);
    Layout->setAlignment(Qt::AlignTop);
    jobs_ = new QComboBox(dialog_); jobs_->setObjectName("hc.jobs.selection");
    jobs_->hide();
    status_ = new QLabel(dialog_); status_->setObjectName("hc.jobs.status"); status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    const auto AddEndpoint = [&](const char* Prefix, QWidget*& Block, QLabel*& Path, QLabel*& Name) {
        auto* Row = new hc::ui::PathRow(QString::fromLatin1(Prefix), dialog_);
        Block = Row; Path = Row->PathLabel(); Name = Row->NameLabel(); Layout->addWidget(Block);
    };
    AddEndpoint("hc.jobs.source", sourceBlock_, sourcePath_, sourceName_);
    AddEndpoint("hc.jobs.destination", destinationBlock_, destinationPath_, destinationName_);
    currentBlock_ = new QWidget(dialog_); currentBlock_->setObjectName("hc.jobs.current");
    auto* CurrentLayout = new QVBoxLayout(currentBlock_); CurrentLayout->setContentsMargins(0, 0, 0, 0); CurrentLayout->setSpacing(7);
    auto* CurrentTop = new QHBoxLayout;
    currentTitle_ = new QLabel(tr("현재 파일"), currentBlock_); currentTitle_->setObjectName("hc.jobs.currentTitle"); currentPercent_ = new QLabel(currentBlock_);
    currentPercent_->setObjectName("hc.jobs.currentPercent"); CurrentTop->addWidget(currentTitle_, 1); CurrentTop->addWidget(currentPercent_);
    CurrentLayout->addLayout(CurrentTop);
    currentProgress_ = new fm::ui::ProgressBar(currentBlock_); currentProgress_->setObjectName("hc.jobs.currentProgress");
    auto CurrentBarPolicy = currentProgress_->sizePolicy(); CurrentBarPolicy.setRetainSizeWhenHidden(true); currentProgress_->setSizePolicy(CurrentBarPolicy);
    currentProgress_->setTextVisible(false); currentProgress_->setFixedHeight(9); currentProgress_->setAccessibleName(tr("현재 파일 진행률"));
    CurrentLayout->addWidget(currentProgress_);
    currentMetrics_ = new hc::qt::ElidedLabel(currentBlock_); currentMetrics_->setObjectName("hc.jobs.currentMetrics"); currentMetrics_->setTextFormat(Qt::PlainText); currentMetrics_->setWordWrap(true);
    CurrentLayout->addWidget(currentMetrics_); Layout->addWidget(currentBlock_);
    auto* Overall = new QWidget(dialog_); auto* OverallLayout = new QVBoxLayout(Overall); OverallLayout->setContentsMargins(0, 0, 0, 0); OverallLayout->setSpacing(7);
    auto* OverallTop = new QHBoxLayout;
    overallTitle_ = new QLabel(tr("전체 진행"), Overall); overallTitle_->setObjectName("hc.jobs.overallTitle");
    overallPercent_ = new QLabel(Overall); overallPercent_->setObjectName("hc.jobs.overallPercent");
    OverallTop->addWidget(overallTitle_); OverallTop->addStretch(); OverallTop->addWidget(overallPercent_); OverallLayout->addLayout(OverallTop);
    progress_ = new fm::ui::ProgressBar(Overall); progress_->setObjectName("hc.jobs.overallProgress"); progress_->setTextVisible(false);
    progress_->setFixedHeight(9); progress_->setAccessibleName(tr("전체 작업 진행률")); OverallLayout->addWidget(progress_);
    metricsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight); metricsLayout_->setSpacing(12);
    overallMetrics_ = new hc::qt::ElidedLabel(Overall); overallMetrics_->setObjectName("hc.jobs.overallMetrics"); overallMetrics_->setTextFormat(Qt::PlainText); overallMetrics_->setWordWrap(true);
    metrics_ = new hc::qt::ElidedLabel(Overall); metrics_->setTextFormat(Qt::PlainText); metrics_->setWordWrap(true); metrics_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    metrics_->setObjectName("hc.jobs.metrics"); metricsLayout_->addWidget(overallMetrics_, 1); metricsLayout_->addWidget(metrics_); OverallLayout->addLayout(metricsLayout_); Layout->addWidget(Overall);
    notice_ = new QLabel(dialog_); notice_->setObjectName("hc.jobs.notice"); notice_->setTextFormat(Qt::PlainText); notice_->setWordWrap(true); notice_->hide(); Layout->addWidget(notice_);
    graph_ = new fm::ui::TransferGraph(dialog_); graph_->setObjectName("hc.jobs.graph");
    graph_->setTitle(tr("처리 속도 · 실제 관측값")); graph_->setFixedHeight(160); Layout->addWidget(graph_);
    auto* Toggle = graphToggle_ = new fm::ui::Button(tr("그래프 표시(&D)"), dialog_); Toggle->setObjectName("hc.jobs.toggleDetails");
    graph_->hide();
    details_ = new QPlainTextEdit(dialog_); details_->setReadOnly(true); details_->setAccessibleName(tr("선택 작업 상세 결과"));
    details_->setObjectName("hc.jobs.details"); details_->setMinimumHeight(40); details_->setMaximumHeight(160); Layout->addWidget(details_);
    pagesBlock_ = new QWidget(dialog_); auto* Pages = new QHBoxLayout(pagesBlock_); Pages->setContentsMargins(0, 0, 0, 0);
    previousPage_ = new fm::ui::Button(tr("이전 결과"), dialog_); previousPage_->setObjectName("hc.jobs.previousResults");
    nextPage_ = new fm::ui::Button(tr("다음 결과"), dialog_); nextPage_->setObjectName("hc.jobs.nextResults");
    Pages->addWidget(previousPage_); Pages->addWidget(nextPage_); Pages->addStretch(); Layout->addWidget(pagesBlock_); pagesBlock_->hide();
    connect(previousPage_, &QPushButton::clicked, this, [this] { resultOffset_ = resultOffset_ >= 200 ? resultOffset_ - 200 : 0; updateSelection(); });
    connect(nextPage_, &QPushButton::clicked, this, [this] { resultOffset_ += 200; updateSelection(); });
    connect(Toggle, &QPushButton::clicked, this, [this] {
        detailed_ = !detailed_;
        updateSelection(); fitProgressDialog();
    });
    autoClose_ = new QCheckBox(tr("완료되면 창 닫기(&W)"), dialog_); autoClose_->setObjectName("hc.jobs.closeOnSuccess");
    autoClose_->setToolTip(tr("정상 완료 또는 사용자 취소의 정리가 끝나면 창을 닫습니다. 실패·정리 오류가 있으면 결과를 유지합니다."));
    pause_ = new fm::ui::Button(tr("일시 중지"), dialog_); pause_->setObjectName("hc.jobs.pause");
    const auto ForcePathText = tr("강제 진행");
    const auto ForcePathTip = tr("경로가 겹치는 작업이 끝나기 전에 실행합니다. 같은 파일이 변경되거나 사라지면 작업이 실패할 수 있습니다.");
    forcePathWait_ = new fm::ui::Button(ForcePathText, dialog_); forcePathWait_->setObjectName("hc.jobs.forcePathWait");
    forcePathWait_->setToolTip(ForcePathTip); forcePathWait_->hide();
    cancel_ = new fm::ui::Button(tr("취소(&C)"), dialog_); cancel_->setObjectName("hc.jobs.cancel");
    auto* Hide = new fm::ui::Button(tr("백그라운드로(%1)").arg(QKeySequence(hc::defaults::AuxiliaryShortcut("background")).toString(QKeySequence::NativeText)), dialog_); Hide->setShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("background"))); Hide->setObjectName("hc.jobs.background");
    {
        hc::ui::DialogFrameOptions Frame; Frame.header_ = false;
        auto* Footer = hc::ui::ApplyDialogFrame(dialog_, Frame);
        auto* Outer = qobject_cast<QVBoxLayout*>(dialog_->layout()); Outer->setVerticalSizeConstraint(QLayout::SetMinimumSize);
        hc::ui::PlaceHeaderBand(dialog_, status_);
        delete Footer->takeAt(0);
        auto* Controls = new QWidget(Footer->parentWidget()); Footer->addWidget(Controls);
        progressFooter_ = new QGridLayout(Controls); progressFooter_->setContentsMargins(0, 0, 0, 0); progressFooter_->setHorizontalSpacing(12); progressFooter_->setColumnStretch(0, 1);
        footerLeft_ = new QWidget(Controls); auto* Left = new QHBoxLayout(footerLeft_); Left->setContentsMargins(0, 0, 0, 0);
        for (auto* Item : {static_cast<QWidget*>(Hide), static_cast<QWidget*>(Toggle), static_cast<QWidget*>(autoClose_)}) { Item->setParent(footerLeft_); Left->addWidget(Item, 0, Qt::AlignVCenter); }
        footerRight_ = new QWidget(Controls); auto* Right = new QHBoxLayout(footerRight_); Right->setContentsMargins(0, 0, 0, 0); Right->setSpacing(8);
        forcePathWait_->setParent(footerRight_); pause_->setParent(footerRight_); cancel_->setParent(footerRight_);
        Right->addWidget(forcePathWait_); Right->addWidget(pause_); Right->addWidget(cancel_);
        progressFooter_->addWidget(footerLeft_, 0, 0, Qt::AlignVCenter); progressFooter_->addWidget(footerRight_, 0, 1, Qt::AlignRight | Qt::AlignVCenter);
        for (auto* Button : {static_cast<QPushButton*>(Hide), Toggle, forcePathWait_, pause_, cancel_}) Button->setAutoDefault(false);
        cancel_->setDefault(true);
        QWidget::setTabOrder(Hide, Toggle); QWidget::setTabOrder(Toggle, autoClose_);
        QWidget::setTabOrder(autoClose_, forcePathWait_); QWidget::setTabOrder(forcePathWait_, pause_); QWidget::setTabOrder(pause_, cancel_);
    }
    manager_ = new QDialog(Main);
    manager_->setObjectName("hc.jobManager");
    manager_->setWindowTitle(tr("파일 작업 관리자"));
    manager_->setMinimumSize(640, 360);
    const auto SavedLayout = hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["fileJobManagerLayout"].toObject();
    QSize ManagerSize(SavedLayout["width"].toInt(960), SavedLayout["height"].toInt(528));
    if (const auto* Screen = Main->screen()) {
        ManagerSize = ManagerSize.boundedTo(Screen->availableGeometry().size() - QSize(40, 80));
    }
    manager_->resize(ManagerSize.expandedTo(manager_->minimumSize()));
    auto* ManagerLayout = new QVBoxLayout(manager_);
    ManagerLayout->setSpacing(16);
    auto* Heading = new QWidget(manager_);
    auto* ManagerHeader = new fm::ui::DialogHeader(Heading);
    ManagerHeader->setTitle(tr("파일 작업 관리자"));
    ManagerHeader->setGlyph(fm::ui::glyph::List);
    auto* HeaderRow = new QHBoxLayout(Heading);
    HeaderRow->setContentsMargins(0, 0, 0, 0);
    HeaderRow->setSpacing(8);
    HeaderRow->addWidget(ManagerHeader, 1);
    backgroundUsage_ = fm::ui::labelTone(new QLabel(manager_), fm::style::Token::Fg2);
    backgroundUsage_->setObjectName("hc.jobs.backgroundUsage");
    HeaderRow->addWidget(backgroundUsage_);
    concurrency_ = new QSpinBox(manager_);
    concurrency_->setRange(hc::product::jobConcurrencyMin, hc::product::jobConcurrencyMax);
    concurrency_->setValue(static_cast<int>(scheduler_.ConcurrencyLimit()));
    concurrency_->setObjectName("hc.jobs.concurrency");
    concurrency_->setMinimumWidth(72);
    concurrency_->installEventFilter(this);
    concurrency_->setAccessibleName(tr("백그라운드 동시 실행 한도"));
    concurrency_->setToolTip(tr("백그라운드 동시 실행 한도"));
    HeaderRow->addWidget(concurrency_);
    connect(concurrency_, &QSpinBox::valueChanged, this, [this](int Value) { scheduler_.SetConcurrencyLimit(Value); });

    auto* FilterRow = new QHBoxLayout;
    FilterRow->setSpacing(16);
    filter_ = new QTabBar(manager_);
    filter_->setObjectName("hc.jobs.filter");
    filter_->setAccessibleName(tr("작업 상태 필터"));
    filter_->setExpanding(false);
    for (const auto& Text : {tr("미완료"), tr("시작 전"), tr("응답 필요"), tr("이력")}) filter_->addTab(Text);
    search_ = new QLineEdit(manager_);
    search_->setObjectName("hc.jobs.search");
    search_->setAccessibleName(tr("작업 검색"));
    search_->setPlaceholderText(tr("작업 이름 또는 경로 검색"));
    search_->setClearButtonEnabled(true);
    search_->addAction(fm::style::themedGlyphIcon(fm::style::Glyph::Search, search_), QLineEdit::LeadingPosition);
    FilterRow->addWidget(filter_);
    FilterRow->addWidget(search_, 1);
    ManagerLayout->addLayout(FilterRow);

    managerSplit_ = new QSplitter(Qt::Horizontal, manager_);
    managerSplit_->setChildrenCollapsible(false);
    managerSplit_->setHandleWidth(8);
    managerSplit_->setProperty("fmPlainHandle", true);
    managerLists_ = new QStackedWidget(managerSplit_);
    jobList_ = new QTreeWidget(managerLists_);
    jobList_->setObjectName("hc.jobs.list");
    jobList_->setAccessibleName(tr("파일 작업 목록"));
    jobList_->setItemDelegate(new fm::ui::JobDelegate(jobList_));
    jobList_->setHeaderLabels({tr("작업"), tr("상태"), tr("진행"), tr("속도"), tr("현재 항목")});
    jobList_->setColumnHidden(4, true);
    jobList_->setRootIsDecorated(false);
    jobList_->setUniformRowHeights(true);
    jobList_->header()->setStretchLastSection(false);
    // Column titles start where the row text starts.
    jobList_->header()->setProperty("fmDetailHeader", true);

    // 시안 Jobs · PeerJobs 의 열 폭. 나머지는 작업 이름이 쓴다.
    jobList_->setColumnWidth(1, 144);
    jobList_->setColumnWidth(2, 136);
    jobList_->setColumnWidth(3, 104);
    jobList_->headerItem()->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
    jobList_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    managerLists_->addWidget(jobList_);

    auto* QueuePanel = new QGroupBox(tr("실행 순서"), managerLists_);
    auto* QueueRows = new QVBoxLayout(QueuePanel);
    queueList_ = new fm::ui::ReorderListWidget(QueuePanel);
    queueList_->setObjectName("hc.jobs.queueList");
    queueList_->setAccessibleName(tr("시작 전 작업 실행 순서"));
    queueList_->SetMoveModifiers(Qt::ControlModifier);
    queueList_->setAlternatingRowColors(true);
    QueueRows->addWidget(queueList_, 1);
    queueHint_ = new fm::ui::Label({}, fm::ui::Label::Meta, QueuePanel);
    QueueRows->addWidget(queueHint_);
    managerLists_->addWidget(QueuePanel);
    managerSplit_->addWidget(managerLists_);

    managerDetails_ = new QScrollArea(managerSplit_);
    connect(managerDetails_, &QObject::destroyed, this, [this] { managerDetails_ = nullptr; });
    managerDetails_->setObjectName("hc.jobs.controls");
    managerDetails_->setWidgetResizable(true);
    managerDetails_->setFrameShape(QFrame::NoFrame);
    managerDetails_->setMinimumWidth(288);
    auto* Selected = new QGroupBox(tr("선택 작업"), managerDetails_);
    Selected->setObjectName("hc.jobs.selectedGroup");
    Selected->installEventFilter(this);
    auto* SelectedRows = new QVBoxLayout(Selected);
    SelectedRows->setContentsMargins(16, 16, 16, 16);
    SelectedRows->setSpacing(8);
    auto* SelectedText = new hc::qt::ElidedLabel(Selected);
    SelectedText->setObjectName("hc.jobs.selectedSummary");
    selectionSummary_ = SelectedText;

    auto* SelectedProgress = new fm::ui::ProgressBar(Selected);
    SelectedProgress->setObjectName("hc.jobs.managerFraction");
    SelectedProgress->setTextVisible(false);

    auto* Details = new QGridLayout;
    Details->setColumnStretch(1, 1);
    Details->setColumnMinimumWidth(0, 80);
    Details->setHorizontalSpacing(16);
    Details->setVerticalSpacing(4);
    int Row = 0;
    for (const auto& Text : {tr("보낸 크기"), tr("지난 시간"), tr("남은 시간"), tr("대상"), tr("동시 전송"), tr("끊기면")}) {
        auto* Key = fm::ui::labelTone(new QLabel(Text, Selected), fm::style::Token::Fg2);
        // 긴 대상 폴더는 줄을 바꿔 끝까지 보인다.
        auto* Value = Row == 3 ? new QLabel(Selected) : new hc::qt::ElidedLabel(Selected);
        if (Row == 3) {
            Value->setTextFormat(Qt::PlainText);
            Value->setWordWrap(true);
            Value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        }
        Key->setObjectName(QStringLiteral("hc.jobs.key%1").arg(Row));
        Value->setObjectName(QStringLiteral("hc.jobs.value%1").arg(Row));
        Key->hide(); Value->hide();
        Details->addWidget(Key, Row, 0, Qt::AlignTop);
        Details->addWidget(Value, Row++, 1);
    }
    SelectedRows->addLayout(Details);
    auto* Hint = fm::ui::labelTone(new QLabel(Selected), fm::style::Token::Fg3, true);
    Hint->setObjectName("hc.jobs.selectedHint");
    Hint->setTextFormat(Qt::PlainText); Hint->setWordWrap(true); Hint->hide();
    Hint->setContentsMargins(0, 8, 0, 0);
    SelectedRows->addWidget(Hint);
    SelectedRows->addWidget(selectionSummary_);
    SelectedRows->addWidget(SelectedProgress);
    const auto Button = [&](const QString& Text, const char* Name) {
        auto* Item = new fm::ui::Button(Text, manager_);
        Item->setObjectName(Name);
        Item->setAutoDefault(false);
        return Item;
    };
    managerBlocker_ = Button(tr("막고 있는 작업 보기"), "hc.jobs.managerBlocker");
    SelectedRows->addWidget(managerBlocker_, 0, Qt::AlignLeft);
    auto* ManagerButtons = new fm::ui::WrapLayout;
    ManagerButtons->setContentsMargins(0, 0, 0, 0);
    managerForcePathWait_ = Button(ForcePathText, "hc.jobs.managerForcePathWait");
    managerForcePathWait_->setToolTip(ForcePathTip); managerForcePathWait_->hide();
    managerRespond_ = Button(tr("응답하기(&V)"), "hc.jobs.managerRespond");
    // Alt+V는 카드가 접혀 있을 때도 메뉴 동작이 처리한다.
    managerRespond_->setShortcut({});
    managerPause_ = Button(tr("일시 중지(&P)"), "hc.jobs.managerPause");
    managerStart_ = Button(tr("선택 작업 시작(&G)"), "hc.jobs.managerStart");
    managerRetry_ = Button(tr("실패 항목 재시도(&T)"), "hc.jobs.managerRetry");
    for (auto* Item : {managerForcePathWait_, managerStart_, managerRespond_, managerRetry_}) ManagerButtons->addWidget(Item);
    SelectedRows->addLayout(ManagerButtons);
    SelectedRows->addStretch();
    managerDetails_->setWidget(Selected);
    managerSplit_->addWidget(managerDetails_);
    managerSplit_->setStretchFactor(0, 1);
    managerSplit_->setStretchFactor(1, 0);
    auto* Lists = new QVBoxLayout;
    Lists->setSpacing(8);
    ManagerLayout->addLayout(Lists, 1);
    Lists->addWidget(managerSplit_, 1);
    auto* PeerNote = new fm::ui::Label({}, fm::ui::Label::Meta, manager_);
    PeerNote->setObjectName("hc.jobs.peerNote");
    PeerNote->setTextFormat(Qt::PlainText);
    PeerNote->setWordWrap(true);
    PeerNote->hide();
    Lists->addWidget(PeerNote);

    auto* Alert = new fm::ui::Card(manager_);
    Alert->setObjectName("hc.jobs.silentTransfer");
    auto* AlertRow = new QHBoxLayout(Alert);
    auto* Dot = new QLabel(Alert);
    Dot->setObjectName("hc.jobs.silentDot");
    AlertRow->addWidget(Dot);
    auto* Notice = new QVBoxLayout;
    Notice->setSpacing(0);
    auto* Message = new hc::qt::ElidedLabel(Alert);
    Message->setObjectName("hc.jobs.silentMessage");
    auto Bold = Message->font();
    Bold.setBold(true);
    Message->setFont(Bold);
    Notice->addWidget(Message);
    Notice->addWidget(fm::ui::labelTone(new QLabel(tr("전송은 계속하고 있습니다. 기다리거나 중단할 수 있습니다."), Alert), fm::style::Token::Fg2, true));
    AlertRow->addLayout(Notice, 1);
    auto* StopTransfer = Button(tr("이 전송 중단(&X)"), "hc.jobs.stopTransfer");
    AlertRow->addWidget(StopTransfer);
    connect(StopTransfer, &QPushButton::clicked, this, [this, StopTransfer] {
        // The list selection need not be the transfer named in the notice.
        const auto Id = StopTransfer->property("jobId").toString().toStdString();
        const auto Current = scheduler_.Snapshot(Id);
        if (!Current.HasValue() || !Current.Value().progress_.noTransferProgress_
            || !acceptsControl(Current.Value(), JobControl::Cancel)) return;
        auto Result = scheduler_.Cancel(Id);
        if (!Result.HasValue()) hc::ui::MessageDialog::warning(manager_, tr("작업 제어 실패"), hc::ui::ErrorText(Result.Failure()));
        updateManager();
    });
    Alert->hide();
    Lists->addWidget(Alert);

    auto* ManagerFooter = new QHBoxLayout;
    managerOpen_ = Button(tr("상세 보기(&D)"), "hc.jobs.managerOpen");
    managerOpen_->setCheckable(true);
    managerOpen_->setChecked(true);
    startQueue_ = Button(tr("대기열 시작(&S)"), "hc.jobs.startQueue");
    auto* More = Button(tr("추가 작업(&M)"), "hc.jobs.more");
    auto* Menu = new QMenu(More);
    const auto Action = [&](const QString& Text, const QString& Name, auto Callback) {
        auto* Item = Menu->addAction(Text, this, Callback);
        Item->setObjectName(Name);
        return Item;
    };
    managerProgress_ = Action(tr("진행 창 열기(&V)"), "hc.jobs.managerProgress", [this] { showProgress(false); });
    managerCancel_ = Action(tr("작업 취소(&C)"), "hc.jobs.managerCancel", [this] { controlSelected(false); });
    for (auto* Item : {managerProgress_, managerCancel_}) {
        Item->setShortcut(QKeySequence::mnemonic(Item->text()));
        manager_->addAction(Item);
    }
    Menu->addSeparator();
    queueUp_ = Action(tr("선택 작업 위로"), "hc.jobs.queueUp", [this] { reorderSelected(-1); });
    queueDown_ = Action(tr("선택 작업 아래로"), "hc.jobs.queueDown", [this] { reorderSelected(1); });
    managerForeground_ = Action(tr("선택 작업을 전경으로"), "hc.jobs.foreground", [this] { showProgress(); });
    Menu->addSeparator();
    for (const auto& [Control, Text] : std::initializer_list<std::pair<JobControl, QString>>{
        {JobControl::Pause, tr("모두 일시 중지")}, {JobControl::Resume, tr("일시 중지 모두 해제")}, {JobControl::Cancel, tr("모든 작업 취소")}})
        Action(Text, "hc.jobs.all." + QString::number(static_cast<int>(Control)), [this, Control] { controlAll(Control); });
    Menu->addSeparator();
    Action(tr("이름 변경 이력"), "hc.jobs.renameHistory", [this] { hc::ui::RenameHistoryDialog History(this, manager_); History.exec(); });
    clearHistory_ = Menu->addAction(tr("끝난 작업 이력 지우기"));
    clearHistory_->setObjectName("hc.jobs.clearHistory");
    clearHistory_->setToolTip(tr("완료·실패·취소 기록을 지웁니다. 실행 중인 작업이나 파일에는 영향을 주지 않습니다."));
    More->setMenu(Menu);

    summary_ = new hc::qt::ElidedLabel(manager_);
    summary_->setObjectName("hc.jobs.summary");
    fm::ui::labelTone(summary_, fm::style::Token::Fg2, true);
    summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    Lists->addWidget(summary_);

    auto* ManagerActions = new fm::ui::WrapLayout;
    for (auto* Item : {managerOpen_, startQueue_, managerPause_, static_cast<QPushButton*>(More)}) ManagerActions->addWidget(Item);
    auto* CloseManager = Button(tr("닫기(&O)"), "hc.jobs.close");
    fm::style::setButtonRole(CloseManager, fm::style::ButtonRole::Primary);
    ManagerFooter->addLayout(ManagerActions, 1);
    ManagerFooter->addWidget(CloseManager, 0, Qt::AlignBottom);
    hc::ui::DialogFrameOptions Frame;
    Frame.header_ = false;
    // 단추 줄은 바닥 띠에 둔다(Carbon 시안 결정 2). 머리 띠에는 제목 옆에 동시 실행 한도를 함께 둔다.
    auto* FooterRow = hc::ui::ApplyDialogFrame(manager_, Frame);
    hc::ui::PlaceHeaderBand(manager_, Heading, true, false);
    delete FooterRow->takeAt(0);
    FooterRow->addLayout(ManagerFooter, 1);

    connect(CloseManager, &QPushButton::clicked, manager_, &QDialog::hide);
    connect(managerOpen_, &QPushButton::toggled, managerDetails_, &QWidget::setVisible);
    connect(startQueue_, &QPushButton::clicked, this, [this] { controlAll(JobControl::Start); });
    connect(managerRespond_, &QPushButton::clicked, managerProgress_, &QAction::trigger);
    connect(managerStart_, &QPushButton::clicked, this, [this] {
        const auto Result = scheduler_.Control({selectedId()}, JobControl::Start);
        if (!Result.HasValue()) hc::ui::MessageDialog::warning(manager_, tr("대기열 시작 실패"), hc::ui::ErrorText(Result.Failure()));
        updateManager(); updateSelection();
    });
    connect(managerBlocker_, &QPushButton::clicked, this, [this] {
        const auto Snapshot = scheduler_.Snapshot(selectedId());
        if (Snapshot.HasValue() && !Snapshot.Value().wait_.jobId_.empty()) selectManagerJob(Snapshot.Value().wait_.jobId_);
    });
    const auto ForcePathWait = [this] {
        scheduler_.Control({selectedId()}, JobControl::ForcePathWait);
        updateManager(); updateSelection();
    };
    connect(managerForcePathWait_, &QPushButton::clicked, this, ForcePathWait);
    connect(forcePathWait_, &QPushButton::clicked, this, ForcePathWait);
    connect(managerRetry_, &QPushButton::clicked, this, [this] { retrySelected(); });
    connect(managerPause_, &QPushButton::clicked, this, [this] { controlSelected(true); });
    connect(jobList_, &QTreeWidget::itemDoubleClicked, this, [this] { showProgress(false); });
    connect(jobList_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* Item) {
        if (Item) jobs_->setCurrentIndex(jobs_->findData(Item->data(0, Qt::UserRole)));
        updateSelection();
    });
    connect(queueList_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* Item) {
        if (Item) jobs_->setCurrentIndex(jobs_->findData(Item->data(Qt::UserRole)));
        updateSelection();
    });
    connect(queueList_->model(), &QAbstractItemModel::rowsMoved, this, [this] { applyQueueOrder(); });
    connect(filter_, &QTabBar::currentChanged, this, [this] { updateManager(); updateSelection(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { updateManager(); updateSelection(); });
    const std::array<QWidget*, 13> FocusOrder{concurrency_, filter_, search_, jobList_, queueList_,
        managerBlocker_, managerForcePathWait_, managerStart_, managerRespond_, managerRetry_, managerOpen_, startQueue_, managerPause_};
    for (size_t Index = 1; Index < FocusOrder.size(); ++Index) QWidget::setTabOrder(FocusOrder[Index - 1], FocusOrder[Index]);
    QWidget::setTabOrder(managerPause_, More);
    QWidget::setTabOrder(More, CloseManager);
    manager_->installEventFilter(this);
    updateManagerLayout();
    managerOpen_->setChecked(SavedLayout["details"].toBool(managerOpen_->isChecked()));
    AttachWindow(Main);
    connect(clearHistory_, &QAction::triggered, this, [this] {
        if (clearingHistory_) return;
        clearingHistory_ = true;
        std::vector<std::string> Ids;
        for (const auto& [Id, Result] : results_) Ids.push_back(Id);
        clearHistory_->setEnabled(false);
        using EraseResult = std::pair<std::vector<std::string>, std::optional<Error>>;
        auto* Watcher = new QFutureWatcher<EraseResult>(this);
        connect(Watcher, &QFutureWatcher<EraseResult>::finished, this, [this, Watcher] {
            const auto Result = Watcher->result(); Watcher->deleteLater(); clearingHistory_ = false;
            for (const auto& Id : Result.first)
            {
                service_->Forget(Id); places_.erase(Id); results_.erase(Id); samples_.erase(Id); sampleKinds_.erase(Id); samplePhases_.erase(Id); endpoints_.erase(Id); companionCounts_.erase(Id); sizeFormats_.erase(Id); retryRequests_.erase(Id); preparedRetries_.erase(Id); retryContexts_.erase(Id);
                const auto Row = jobs_->findData(QString::fromStdString(Id)); if (Row >= 0) jobs_->removeItem(Row);
            }
            updateSelection(); updateManager();
            if (Result.second) hc::ui::MessageDialog::warning(dialog_, tr("이력 삭제 실패"), hc::ui::ErrorText(*Result.second));
        });
        Watcher->setFuture(QtConcurrent::run([Journal = service_->Journal(), Ids = std::move(Ids)]() -> EraseResult {
            EraseResult Result;
            for (const auto& Id : Ids)
            {
                auto Removed = Journal->Forget(Id); if (!Removed.HasValue()) { Result.second = Removed.Failure(); break; }
                Result.first.push_back(Id);
            }
            return Result;
        }));
    });
    connect(Hide, &QPushButton::clicked, this, [this] { Background(); });
    connect(pause_, &QPushButton::clicked, this, [this] { controlSelected(true); });
    connect(cancel_, &QPushButton::clicked, this, [this] { controlSelected(false); });
    connect(jobs_, &QComboBox::currentIndexChanged, this, [this] { resultOffset_ = 0; updateSelection(); });
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, [this] { updateJobs(); });
    hc::remote::panel::Sessions::Shared().Observe(this, [this](const QString& Key) { resumeRemoteJobs(Key); });
    timer_->start(250);
    auto* Recovery = new QFutureWatcher<Result<std::vector<JobResult>>>(this);
    connect(Recovery, &QFutureWatcher<Result<std::vector<JobResult>>>::finished, this, [this, Recovery] {
        auto Recovered = Recovery->result(); Recovery->deleteLater();
        if (!Recovered.HasValue())
        {
            JobResult Failure; Failure.snapshot_.id_ = "hc-job-journal-recovery"; Failure.snapshot_.state_ = JobState::Failed;
            Failure.snapshot_.error_ = Recovered.Failure(); Recovered = std::vector<JobResult>{Failure};
        }
        for (auto& Item : Recovered.Value())
        {
            const auto Id = Item.snapshot_.id_; if (service_->Forgotten(Id) || pending_.contains(Id) || results_.contains(Id)) continue;
            const auto Label = Item.snapshot_.metadata_.label_;
            endpoints_[Id] = DisplayPath(Item.snapshot_.metadata_.source_) + QStringLiteral(" → ") + DisplayPath(Item.snapshot_.metadata_.destination_);
            results_.emplace(Id, std::move(Item)); jobs_->addItem(tr("이전 작업 · %1").arg(Label.empty() ? QString::fromStdString(Id) : QString::fromStdString(Label)), QString::fromStdString(Id));
        }
        updateSelection();
    });
    Recovery->setFuture(service_->Recovered());
    // 지난번에 끝나지 않은 다른 PC의 작업도 아래에서 함께 나타난다.
    peers_ = hc::remote::panel::PeerJobs::Acquire(service_);
    for (const auto& Handle : scheduler_.Handles()) {
        const auto Snapshot = scheduler_.Snapshot(Handle.id_);
        if (!Snapshot.HasValue()) continue;
        const auto& Item = Snapshot.Value();
        if (IsTerminal(Item.state_)) results_.emplace(Handle.id_, Handle.completion_.get());
        else pending_.emplace(Handle.id_, Handle);
        endpoints_[Handle.id_] = DisplayPath(Item.metadata_.source_) + QStringLiteral(" → ") + DisplayPath(Item.metadata_.destination_);
        const auto Label = QString::fromStdString(Item.metadata_.label_);
        jobs_->addItem(Item.external_ ? PeerJobName(Item.metadata_.kind_, Label) : Label, QString::fromStdString(Handle.id_));
    }
    ApplyDefaults();
    updateSelection();
}

static void MoveJobDialog(QWidget* Dialog, QWidget* Parent)
{
    if (!Dialog || !Parent || Dialog->parentWidget() == Parent) return;
    const bool Visible = Dialog->isVisible();
    const auto Geometry = Dialog->saveGeometry();
    Dialog->setParent(Parent, Dialog->windowFlags());
    Dialog->restoreGeometry(Geometry);
    if (Visible) Dialog->show();
}

void FileJobUi::AttachWindow(QWidget* Main)
{
    auto* Window = qobject_cast<QMainWindow*>(Main);
    if (!Window || windows_.contains(Window)) return;
    auto& Ui = windows_[Main];
    Ui.taskbar_ = std::make_unique<TaskbarProgress>(Window);
    auto* Button = new fm::ui::Button(tr("파일 작업"), Window);
    Button->setObjectName("hc.jobs.indicator");
    Ui.indicator_ = Button;
    Window->statusBar()->addPermanentWidget(Button);
    connect(Button, &QPushButton::clicked, this, [this, Main] { Show(Main); });
}

void FileJobUi::DetachWindow(QWidget* Window, QWidget* Next)
{
    windows_.erase(Window);
    Window->removeEventFilter(this);
    if (main_ == Window) main_ = Next;
    if (!Next) {
        // 마지막 창의 자식들은 생성 순서로 사라진다. 뒤에 없애는 대화상자의 이벤트에서 앞의 것을 참조하지 않는다.
        if (managerDetails_ && managerDetails_->widget()) managerDetails_->widget()->removeEventFilter(this);
        concurrency_->removeEventFilter(this);
        manager_->removeEventFilter(this);
        dialog_->removeEventFilter(this);
        return;
    }
    for (auto* Dialog : Window->findChildren<QDialog*>(QString(), Qt::FindDirectChildrenOnly))
        if (Dialog == dialog_ || Dialog == manager_ || Dialog == interaction_.data()
            || Dialog->objectName() == "hc.jobs.failure" || dynamic_cast<GitCopyReport*>(Dialog))
            MoveJobDialog(Dialog, Next);
}

bool FileJobUi::Drain(QWidget* Window)
{
    main_ = Window;
    QCloseEvent Event;
    return !eventFilter(Window, &Event);
}

FileJobUi::~FileJobUi() { if (interaction_) interaction_->Dismiss(); timer_->stop(); service_->Detach(); if(hc::permissions::Controller()==this)QCoreApplication::instance()->setProperty("hc.permission.controller",QVariant::fromValue<QObject*>(previousPermissionController_.data())); }

std::shared_ptr<IFileElevationService> FileJobUi::ElevationService() const {
    if(!hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["allowElevation"].toBool(hc::defaults::DefaultValue("options/allowElevation").toBool()))return {};
    return hc::permissions::MakeFileElevationService();
}
QString FileJobUi::SubmitSecurityJob(const QString& Path,bool Grant,const QJsonObject& Restore) {
    auto Service=ElevationService();if(!Service)return tr("설정에서 관리자 실행을 허용해야 합니다.");
    auto Reader=MakeNativeReadProvider(LocatorKind::Local);auto Writer=MakeNativeWritableStorage(LocatorKind::Local,Reader);
    auto Source=Writer->Inspect({LocatorKind::Local,Path.toStdString()},{});if(!Source.HasValue()||!Source.Value())return tr("항목의 파일 ID를 확인하지 못했습니다.");
    FileElevationRequest Request;Request.source_=*Source.Value();Request.destination_=Source.Value()->locator_;Request.grantAccess_=Grant;
    Request.action_=Restore.isEmpty()?FileElevationAction::SecurityChange:FileElevationAction::SecurityRestore;
    Request.backupPath_=Restore["backupPath"].toString().toStdString();Request.backupIdentity_=Restore["backupIdentity"].toString().toStdString();Request.securityDigest_=Restore["appliedDigest"].toString().toStdString();
    PreparedJob Job;Job.request_.maxRetries_=0;Job.request_.resourceLanes_={FileOperationLane(Request.destination_)};
    Job.request_.metadata_.source_=Path.toStdString();Job.request_.metadata_.destination_=Path.toStdString();Job.request_.metadata_.options_=Restore.isEmpty()?"security-backup-before-change":"security-identity-and-digest-restore";
    Job.request_.metadata_.kind_ = Restore.isEmpty() ? JobKind::SecurityChange : JobKind::SecurityRestore;
    Job.task_=std::make_unique<FileElevationJob>(std::move(Request),std::move(Service));auto Started=Submit(std::move(Job),Restore.isEmpty()?tr("소유권·권한 변경"):tr("원래 권한 복원"));
    return Started.HasValue()?QString():hc::ui::ErrorText(Started.Failure());
}

void FileJobUi::transferSettings(FileOperationRequest& Request, OperationContext& Context)
{
    Request.fileLockInteractions_ = true;
    Request.calculateSizeBefore_ = hc::settings::AppSettings().CommittedObject()["options"].toObject()["folderSizeBeforeOperations"].toBool(hc::defaults::DefaultValue("options/folderSizeBeforeOperations").toBool());
    Request.deleteWhileListing_ = !Request.calculateSizeBefore_ || hc::settings::AppSettings().CommittedObject()["options"].toObject()["deleteWhileListing"].toBool(hc::defaults::DefaultValue("options/deleteWhileListing").toBool());
    Context.providerInteractions_ = true;
    // 드라이브 문자로 연결한 공유도 UNC 경로와 같은 작업자 수를 쓴다.
    const bool RemoteCopy = hc::storage::native::ServerLocation(Request.destination_) || hc::storage::native::ServerLocation(Request.selectionRoot_)
        || std::ranges::any_of(Request.sources_, [](const auto& Source) { return hc::storage::native::ServerLocation(Source.entry_.locator_); });
    const bool Copying = Request.operation_ == hc::operations::FileOperation::Copy;
    if ((Copying || Request.operation_ == hc::operations::FileOperation::Move)
        && (RemoteCopy || (Copying && Request.selection_ && Request.selectionRoot_.kind_ == LocatorKind::Local && Request.destination_.kind_ == LocatorKind::Local))
        && !hc::settings::AppSettings().CommittedObject()["options"].toObject()["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()))
        Context.fileCopyWorkers_ = 0;
    // 로컬 폴더 복사·이동은 폴더 단위 병렬 엔진이 처리한다. 작업 복구를 켜면
    // 파일마다 커밋 기록이 필요하므로 항목별 경로를 유지한다.
    if ((Request.operation_ == hc::operations::FileOperation::Copy || Request.operation_ == hc::operations::FileOperation::Move)
        && !hc::settings::AppSettings().CommittedObject()["options"].toObject()["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()))
        Context.fileTransferWorkers_ = 0;
    ApplyWriteSettings(Context);
}

FileJobUi::MutationSubmitted FileJobUi::reserveMutation(const FileOperationRequest& Request)
{
    using hc::operations::FileOperation;
    if (!beforeMutation_) return {};
    QStringList Paths;
    if (Request.operation_ == FileOperation::Move || Request.operation_ == FileOperation::Delete || Request.operation_ == FileOperation::Rename) {
        for (const auto& Source : Request.sources_) Paths.append(QString::fromStdString(Source.entry_.locator_.root_));
        // Large selections refer to the parent instead of enumerating every selected item.
        if (Request.selection_) Paths.append(QString::fromStdString(Request.selectionRoot_.root_));
    }
    // Adding a member rewrites its container, even on a copy. The copied source stays readable.
    if (Request.destination_.kind_ == LocatorKind::Archive && (Request.operation_ == FileOperation::Copy || Request.operation_ == FileOperation::Move))
        Paths.append(QString::fromStdString(Request.destination_.root_));
    if (Paths.isEmpty()) return {};
    Paths.removeDuplicates();
    return beforeMutation_(Paths);
}

Result<JobHandle> FileJobUi::Submit(FileOperationRequest Request, OperationContext Context, bool Deferred, bool Background, bool ShowForeground, bool Companions, const std::string& Retry)
{
    if (Request.operation_ != hc::operations::FileOperation::Delete && Request.operation_ != hc::operations::FileOperation::Rename
        && Request.destination_.kind_ == LocatorKind::Local && Request.destination_.nesting_.empty()
        && hc::recycle::Locate(QDir::toNativeSeparators(QString::fromStdString(Request.destination_.root_))).kind_ != hc::recycle::Place::Kind::None)
        return Error{ErrorCategory::Unsupported, "recycle-destination"};
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    auto Bind = reserveMutation(Request);
    const auto Rollback = qScopeGuard([&] { if (Bind) Bind({}); });
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    if (Request.operation_ == hc::operations::FileOperation::Delete) Context.fileDeleteWorkers_ = 0;
    transferSettings(Request, Context);
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    // 같은 PC 안의 작업은 그 PC가 실행한다. 파일 내용이 이 PC를 거치지 않는다.
    if (auto Work = hc::remote::panel::PeerWork::Of(Request)) {
        Work->deferred_ = Deferred;
        Work->foreground_ = !Deferred && !Background;
        return submitPeer(std::move(*Work), ShowForeground, std::exchange(Bind, {}), Retry);
    }
    auto Label = Request.sources_.empty() ? Request.destination_.root_ : Request.sources_.front().entry_.name_;
    const auto Operation = Request.operation_;
    const auto Destination = Operation == hc::operations::FileOperation::Delete ? QString{} : StoredPath(Serialize(Request.destination_));
    const auto Source = Request.sources_.empty() ? StoredPath(Serialize(Request.selectionRoot_)) : StoredPath(Serialize(Request.sources_.front().entry_.locator_));
    if (hc::remote::panel::IsPeer(Source) || hc::remote::panel::IsPeer(Destination)) {
        std::optional<EntrySnapshot> First;
        if (!Request.sources_.empty()) First = Request.sources_.front().entry_;
        else if (Request.selection_)
            if (const auto Page = Request.selection_->Read(0, 1, {}); Page.HasValue() && !Page.Value().entries_.empty()) First = Page.Value().entries_.front();
        if (First) Label = CountedLabel(First->name_, First->locator_, Request.selection_ ? Request.selection_->Count() : Request.sources_.size());
    }
    if(!Request.elevation_)Request.elevation_=ElevationService();
    int CompanionCount = 0;
    // 휴지통 항목의 디스크 이름( $R… )은 딸린 파일을 찾는 단서가 되지 못한다.
    auto Prepared = Source.startsWith("git://") && Operation == hc::operations::FileOperation::Copy ?
        PrepareGitCopy(Request, Context) : Companions && !Request.finished_ ? hc::meta::prepareWithCompanions(main_,Request,Context,CompanionCount) : PrepareFileOperation(Request,Context);
    if (!Prepared.HasValue()) return Prepared.Failure();
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    Prepared.Value().request_.deferred_ = Deferred;
    Prepared.Value().request_.foreground_ = !Deferred && !Background;
    QString Options = tr("부모 폴더: %1").arg(Request.createParents_ ? tr("만듦") : tr("만들지 않음"));
    if (Operation == hc::operations::FileOperation::Copy || Operation == hc::operations::FileOperation::Move)
        Options += tr(" · 충돌: %1 · 대상 이름: %2")
            .arg(Request.conflict_ == ConflictPolicy::Ask ? tr("확인") : Request.conflict_ == ConflictPolicy::Replace ? tr("교체") : Request.conflict_ == ConflictPolicy::KeepBoth ? tr("둘 다 남기기") : tr("건너뜀"))
            .arg(Request.destinationName_.empty() ? tr("원래 이름") : QString::fromStdString(Request.destinationName_));
    if (Operation == hc::operations::FileOperation::Copy || Operation == hc::operations::FileOperation::Move) {
        Options += tr(" · 필터: %1 · 속도: %2 · 파일 메타데이터: %3 · SHA-256: %4 · DACL: %5 · ADS: %6")
            .arg(QString::fromStdString(Request.includePattern_)).arg(Request.bytesPerSecondLimit_ ? tr("%1 B/s").arg(Request.bytesPerSecondLimit_) : tr("제한 없음"))
            .arg(Request.copyOptions_.metadata_ ? tr("유지") : tr("기본값")).arg(Request.copyOptions_.verify_ ? tr("검증") : tr("사용 안 함"))
            .arg(Request.copyOptions_.acl_ ? tr("복사") : tr("사용 안 함")).arg(Request.copyOptions_.streams_ ? tr("복사") : tr("사용 안 함"));
    }
    if (Operation == hc::operations::FileOperation::Delete)
        Options = tr("삭제: %1 · 읽기 전용: %2")
            .arg(Request.deleteMode_ == DeleteMode::Recycle ? tr("휴지통") : tr("영구 삭제"))
            .arg(Request.readOnly_ == ReadOnlyPolicy::Ask ? tr("확인") : Request.readOnly_ == ReadOnlyPolicy::Allow ? tr("허용") : tr("건너뜀"));
    if (CompanionCount) Options += tr(" · 딸린 파일 %1개").arg(CompanionCount);
    // Keep the rename journal record ID and kind for grouped undo and recovery.
    if (!CompanionCount || Operation != hc::operations::FileOperation::Rename) {
        Prepared.Value().request_.metadata_ = {Label, Source.toStdString(), Destination.toStdString(), Options.toStdString(), {}};
        Prepared.Value().request_.metadata_.kind_ = Operation == hc::operations::FileOperation::Copy ? JobKind::Copy
            : Operation == hc::operations::FileOperation::Move ? JobKind::Move
            : Operation == hc::operations::FileOperation::Delete ? (Request.deleteMode_ == DeleteMode::Recycle ? JobKind::Recycle : JobKind::Delete)
            : Operation == hc::operations::FileOperation::Rename ? JobKind::Rename : JobKind::MakeDirectory;
        if (Request.presentation_) Prepared.Value().request_.metadata_.kind_ = *Request.presentation_;
    }
    auto Submitted = track(service_->Submit(std::move(Prepared.Value())), Operation, Label, ShowForeground, &Bind, Retry);
    if (Submitted.HasValue()) {
        if (CompanionCount) companionCounts_[Submitted.Value().id_] = CompanionCount;
        if (!CompanionCount && !Request.selection_ && !Request.sources_.empty() && (Operation == hc::operations::FileOperation::Copy || Operation == hc::operations::FileOperation::Move)
            && std::ranges::all_of(Request.sources_, [](const auto& Source) { return !Source.entry_.directory_ && Source.entry_.locator_.kind_ == LocatorKind::Local; })) {
            retryRequests_[Submitted.Value().id_] = Request; retryContexts_[Submitted.Value().id_] = Context;
        }
        using hc::remote::panel::Readable;
        endpoints_[Submitted.Value().id_] = Readable(Source) + (Destination.isEmpty() ? QString{} : QStringLiteral(" → ") + Readable(Destination)); updateSelection(); }
    return Submitted;
}

Result<JobHandle> FileJobUi::Submit(hc::remote::panel::PeerWork Work, FileOperationRequest Request, OperationContext Context, bool ShowForeground)
{
    Request.operation_ = hc::operations::FileOperation::Copy;
    // 받는 폴더는 그 PC가 정한다. 같은 PC의 위치로 두어 네트워크 복사의 설정을 고르게 한다.
    Request.destination_ = hc::remote::panel::Outside(Request.destination_);
    transferSettings(Request, Context);
    if (!Request.elevation_) Request.elevation_ = ElevationService();
    Work.send_ = [Request = std::move(Request), Context](const Locator& Folder, std::shared_ptr<IWritableStorage> Writer) mutable {
        Request.destination_ = Folder;
        Request.destinationWriter_ = std::move(Writer);
        const auto& From = Request.sources_.empty() ? Request.selectionRoot_ : Request.sources_.front().entry_.locator_;
        return hc::git::IsGit(From) ? PrepareGitCopy(std::move(Request), Context) : PrepareFileOperation(std::move(Request), Context);
    };
    return Submit(std::move(Work), ShowForeground);
}

Result<JobHandle> FileJobUi::Submit(hc::remote::panel::PeerWork Work, bool ShowForeground)
{
    return submitPeer(std::move(Work), ShowForeground, {});
}

Result<JobHandle> FileJobUi::submitPeer(hc::remote::panel::PeerWork Work, bool ShowForeground, MutationSubmitted Bind, const std::string& Retry)
{
    const auto Rollback = qScopeGuard([&] { if (Bind) Bind({}); });
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    const bool Adding = Work.op_ == "addArchive" && Work.destination_;
    if (!Bind && beforeMutation_ && (Work.remove_ || Adding)) {
        QStringList Paths;
        if (Work.Moves()) {
            for (const auto& Source : Work.sources_) Paths.append(QString::fromStdString(Source.locator_.root_));
            if (Work.selection_ && Work.remove_) Paths.append(QString::fromStdString(Work.remove_->selectionRoot_.root_));
        }
        if (Adding) Paths.append(QString::fromStdString(Work.destination_->root_));
        Paths.removeDuplicates();
        Bind = beforeMutation_(Paths);
        if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    }
    using hc::operations::FileOperation;
    static const QHash<QString, std::pair<JobKind, FileOperation>> Kinds{
        {"copy", {JobKind::Copy, FileOperation::Copy}}, {"move", {JobKind::Move, FileOperation::Move}},
        {"delete", {JobKind::Delete, FileOperation::Delete}}, {"recycle", {JobKind::Recycle, FileOperation::Delete}},
        {"rename", {JobKind::Rename, FileOperation::Rename}}, {"mkdir", {JobKind::MakeDirectory, FileOperation::MakeDirectory}},
        {"extract", {JobKind::Extract, FileOperation::Copy}}, {"createArchive", {JobKind::ArchiveCreate, FileOperation::Copy}},
        {"addArchive", {JobKind::ArchiveAdd, FileOperation::Copy}}, {"removeArchive", {JobKind::ArchiveDelete, FileOperation::Delete}}};
    // 압축 파일로 옮기는 작업은 이 PC의 압축 파일에서와 같이 이동으로 부른다.
    const auto [Kind, Operation] = Work.op_ == "addArchive" && Work.Moves() ? std::pair(JobKind::Move, FileOperation::Move)
        : Kinds.value(Work.op_, {JobKind::Unknown, FileOperation::Copy});
    if (QStringList{"copy", "move", "extract"}.contains(Work.op_)) {
        OperationContext Context;
        ApplyWriteSettings(Context);
        if (Context.flushFileContents_) Work.options_.insert(16, true);
    }
    std::optional<EntrySnapshot> First;
    if (!Work.sources_.empty()) First = Work.sources_.front();
    else if (Work.selection_)
        if (const auto Page = Work.selection_->Read(0, 1, {}); Page.HasValue() && !Page.Value().entries_.empty()) First = Page.Value().entries_.front();
    const auto Source = First ? StoredPath(Serialize(First->locator_)) : QString{};
    const auto Destination = Work.destination_ ? StoredPath(Serialize(*Work.destination_)) : QString{};
    auto Label = First ? CountedLabel(First->name_, First->locator_, Work.selection_ ? Work.selection_->Count() : Work.sources_.size()) : std::string{};
    // 압축 안의 항목은 그 압축 파일의 이름으로, 새 폴더는 만들 이름으로 부른다.
    if (Kind == JobKind::Extract && First && !First->locator_.nesting_.empty()) {
        auto Outer = First->locator_;
        Outer.nesting_.pop_back();
        if (Outer.nesting_.empty()) Outer.kind_ = LocatorKind::Plugin;
        Label = hc::remote::panel::LastSegment(Outer, {}).toStdString();
    } else if (Kind == JobKind::MakeDirectory && Work.destination_)
        Label = hc::remote::panel::LastSegment(*Work.destination_, {}).toStdString();
    Work.metadata_ = {Label, Source.toStdString(), Destination.toStdString(), {}, {}};
    Work.metadata_.kind_ = Kind;
    Work.metadata_.requestedBy_ = ("hc://" + Work.pc_).toStdString();
    auto Submitted = track(peers_->Submit(std::move(Work)), Operation, Label, ShowForeground, &Bind, Retry);
    if (Submitted.HasValue()) {
        const auto Id = Submitted.Value().id_;
        jobs_->setItemText(jobs_->findData(QString::fromStdString(Id)), PeerJobName(Kind, QString::fromStdString(Label)));
        using hc::remote::panel::Readable;
        endpoints_[Id] = Readable(Source) + (Destination.isEmpty() ? QString{} : QStringLiteral(" → ") + Readable(Destination));
        updateSelection();
    }
    return Submitted;
}

Result<JobHandle> FileJobUi::Submit(ArchiveOperationRequest Request, OperationContext Context, bool Deferred, bool Background, bool ShowForeground)
{
    Context.providerInteractions_ = true;
    ApplyWriteSettings(Context);
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    const auto Label = !Request.renameNames_.empty()
        ? tr("압축 내부 다중 이름 변경 · %1개").arg(Request.renameNames_.size()).toStdString()
        : Request.sources_.empty() ? Request.destination_.nesting_.empty() ? Request.destination_.root_ : Request.destination_.nesting_.back().entry_ : Request.sources_.front().entry_.name_;
    const auto Operation = Request.operation_;
    const auto Destination = StoredPath(Serialize(Request.destination_));
    const auto Source = Request.sources_.empty() ? StoredPath(Serialize(Request.selectionRoot_)) : StoredPath(Serialize(Request.sources_.front().entry_.locator_));
    auto Prepared = Source.startsWith("git://") && Operation == hc::operations::FileOperation::Copy ?
        PrepareGitCopy(Request, Context) : PrepareArchiveOperation(Request, Context);
    if (!Prepared.HasValue()) return Prepared.Failure();
    Prepared.Value().request_.deferred_ = Deferred;
    Prepared.Value().request_.foreground_ = !Deferred && !Background;
    Prepared.Value().request_.metadata_ = {Label, Source.toStdString(), Destination.toStdString(), "conflict=" + std::to_string(static_cast<int>(Request.conflict_)), {}};
    Prepared.Value().request_.metadata_.kind_ = Operation == hc::operations::FileOperation::Copy ? JobKind::ArchiveAdd
        : Operation == hc::operations::FileOperation::Move ? JobKind::ArchiveMove
        : Operation == hc::operations::FileOperation::Delete ? JobKind::ArchiveDelete
        : Operation == hc::operations::FileOperation::Rename ? JobKind::ArchiveRename : JobKind::ArchiveMakeDirectory;
    MutationSubmitted Bind;
    const auto Rollback = qScopeGuard([&] { if (Bind) Bind({}); });
    if (beforeMutation_) {
        Bind = beforeMutation_({QString::fromStdString(Request.archive_.root_)});
        if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    }
    auto Submitted = track(service_->Submit(std::move(Prepared.Value())), Operation, Label, ShowForeground, &Bind);
    if (Submitted.HasValue()) { endpoints_[Submitted.Value().id_] = Source + (Destination.isEmpty() ? QString{} : QStringLiteral(" → ") + Destination); updateSelection(); }
    return Submitted;
}

Result<JobHandle> FileJobUi::Submit(MoveOperationRequest Request, OperationContext Context, bool Deferred, bool Background)
{
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    MutationSubmitted Bind;
    const auto Rollback = qScopeGuard([&] { if (Bind) Bind({}); });
    if (beforeMutation_) {
        QStringList Paths;
        for (const auto& Source : Request.sources_) Paths.append(QString::fromStdString(Source.locator_.root_));
        if (Request.sources_.empty()) Paths.append(QString::fromStdString(Request.selectionRoot_.root_));
        if (Request.destinationArchive_) Paths.append(QString::fromStdString(Request.destinationArchive_->root_.root_));
        Paths.removeDuplicates();
        Bind = beforeMutation_(Paths);
        if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    }
    Context.providerInteractions_ = true;
    ApplyWriteSettings(Context);
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    const auto Label = Request.sources_.empty() ? Request.destination_.root_ : Request.sources_.front().name_;
    const auto Destination = StoredPath(Serialize(Request.destination_));
    const auto Source = Request.sources_.empty() ? StoredPath(Serialize(Request.selectionRoot_)) : StoredPath(Serialize(Request.sources_.front().locator_));
    auto Prepared = PrepareMoveOperation(Request, Context); if (!Prepared.HasValue()) return Prepared.Failure();
    Prepared.Value().request_.deferred_ = Deferred;
    Prepared.Value().request_.foreground_ = !Deferred && !Background;
    Prepared.Value().request_.metadata_ = {Label, Source.toStdString(), Destination.toStdString(), "conflict=" + std::to_string(static_cast<int>(Request.conflict_)), {}};
    Prepared.Value().request_.metadata_.kind_ = JobKind::Move;
    auto Submitted = track(service_->Submit(std::move(Prepared.Value())), hc::operations::FileOperation::Move, Label, true, &Bind);
    if (Submitted.HasValue()) { endpoints_[Submitted.Value().id_] = Source + (Destination.isEmpty() ? QString{} : QStringLiteral(" → ") + Destination); updateSelection(); }
    return Submitted;
}

Result<JobHandle> FileJobUi::Submit(PreparedJob Job, const QString& Label, PreparedRetry Retry, std::function<void(const std::string&)> Resubmitted, bool Background, bool ShowForeground)
{
    Job.request_.operation_.providerInteractions_ = true;
    ApplyWriteSettings(Job.request_.operation_);
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing"};
    // 압축 · 변환 · 새 파일의 결과를 휴지통 안에 만들지 않는다. 짝이 되는 기록이 없어 찾거나 되돌릴 수 없다.
    if (const auto Making = Job.request_.metadata_.kind_; (Making == JobKind::Extract || Making == JobKind::ArchiveCreate || Making == JobKind::ArchiveSeparate
            || Making == JobKind::IsoCreate || Making == JobKind::MakeFile || Making == JobKind::MakeLink || Making == JobKind::MediaConvert)
        && hc::recycle::Locate(QDir::toNativeSeparators(QString::fromStdString(Job.request_.metadata_.destination_))).kind_ != hc::recycle::Place::Kind::None)
        return Error{ErrorCategory::Unsupported, "recycle-destination"};
    Job.request_.metadata_.label_ = Label.toStdString();
    const auto Presentation = Job.request_.metadata_.kind_;
    const bool Renaming = Presentation == JobKind::Rename || Presentation == JobKind::BatchRename || Presentation == JobKind::RenameUndo
        || Presentation == JobKind::RenameRedo || Presentation == JobKind::RenameResume || Presentation == JobKind::RenameRestore;
    const auto Kind = Renaming ? hc::operations::FileOperation::Rename : hc::operations::FileOperation::Copy;
    Job.request_.foreground_ = !Job.request_.deferred_ && !Background;
    const auto Context = Job.request_.operation_;
    auto Submitted = track(service_->Submit(std::move(Job)), Kind, Label.toStdString(), ShowForeground);
    if (Submitted.HasValue()) jobs_->setItemText(jobs_->findData(QString::fromStdString(Submitted.Value().id_)), Label);
    if (Submitted.HasValue() && Retry) { preparedRetries_[Submitted.Value().id_] = {std::move(Retry), std::move(Resubmitted)}; retryContexts_[Submitted.Value().id_] = Context; }
    return Submitted;
}

Result<JobHandle> FileJobUi::track(Result<JobHandle> Submitted, hc::operations::FileOperation Operation,
    const std::string& Label, bool ShowForeground, MutationSubmitted* Bind, const std::string& Retry)
{
    const auto OperationLabel = Operation == hc::operations::FileOperation::Copy ? tr("복사")
        : Operation == hc::operations::FileOperation::Move ? tr("이동") : Operation == hc::operations::FileOperation::Delete ? tr("삭제")
        : Operation == hc::operations::FileOperation::Rename ? tr("이름 변경") : tr("새 폴더");
    if (!Submitted.HasValue()) return Submitted.Failure();
    const auto& Handle = Submitted.Value();
    pending_.emplace(Handle.id_, Handle);
    QPointer<QWidget> Owner = main_;
    if (onTracked_) {
        const auto Snapshot = scheduler_.Snapshot(Handle.id_);
        const auto* Previous = JobPlace(!Retry.empty() || !Snapshot.HasValue() ? Retry : Snapshot.Value().metadata_.retryOf_);
        const auto& Place = places_[Handle.id_] = onTracked_(Handle.id_, Previous);
        Owner = Place.window_;
    }
    // Register before any UI signal or queue warning can pump job completions.
    if (Bind && *Bind) std::exchange(*Bind, {})(Handle.id_);
    hc::columns::FormatOptions SizeFormat; SizeFormat.size_=hc::columns::SizeFormat::Adaptive; SizeFormat.precision_=1;
    if (const auto* Set=CPanelSet::Of(Owner)) if (auto* Panel=Set->Active())
        if (auto* Grid=qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())))
            for (const auto& Column:Grid->ColumnProfile().columns_) if (Column.fieldId_=="file.size" && Column.template_.isEmpty()) { SizeFormat=Column.format_; break; }
    sizeFormats_[Handle.id_]=QJsonObject{{"size",int(SizeFormat.size_)},{"precision",SizeFormat.precision_},{"grouping",SizeFormat.grouping_}};
    jobs_->addItem(OperationLabel + " · " + QString::fromStdString(Label), QString::fromStdString(Handle.id_));
    jobs_->setItemData(jobs_->count() - 1, static_cast<int>(Operation), Qt::UserRole + 1);
    const auto Defaults = hc::settings::AppSettings().CommittedObject()["options"].toObject();
    notifications_[Handle.id_] = Defaults["jobNotification"].toString(hc::defaults::DefaultValue("options/jobNotification").toString());
    const auto Snapshot = scheduler_.Snapshot(Handle.id_);
    if (!dialog_->isVisible() || !Snapshot.HasValue() || (ShowForeground && Snapshot.Value().foreground_) || Snapshot.Value().deferred_)
        jobs_->setCurrentIndex(jobs_->count() - 1);
    if (Defaults["queueInsertion"] == "first" && Snapshot.HasValue() && Snapshot.Value().deferred_) {
        auto Queue = scheduler_.Snapshots();
        std::erase_if(Queue, [](const auto& Value) { return !Value.deferred_; });
        std::sort(Queue.begin(), Queue.end(), [&](const auto& A, const auto& B) {
            if (A.id_ == Handle.id_ || B.id_ == Handle.id_) return A.id_ == Handle.id_ && B.id_ != Handle.id_;
            return A.queueOrder_ < B.queueOrder_;
        });
        std::vector<std::string> Ids; for (const auto& Value : Queue) Ids.push_back(Value.id_);
        if (!Ids.empty()) {
            const auto Reordered = scheduler_.ReorderQueued(Ids);
            if (!Reordered.HasValue()) hc::ui::MessageDialog::warning(manager_, tr("대기열 순서 변경 실패"), tr("작업은 접수되었습니다. 대기열이 변경되어 기본 순서를 적용하지 못했습니다. 현재 순서를 확인하세요."));
        }
    }
    autoClose_->setChecked(Defaults["jobCloseOnSuccess"].toBool(hc::defaults::DefaultValue("options/jobCloseOnSuccess").toBool()));
    if (detailed_ != Defaults["jobDetailed"].toBool(hc::defaults::DefaultValue("options/jobDetailed").toBool())) dialog_->findChild<QPushButton*>("hc.jobs.toggleDetails")->click();
    if (Snapshot.HasValue() && Snapshot.Value().deferred_) { filter_->setCurrentIndex(DeferredTab); Show(Owner); }
    else if (ShowForeground && (!Snapshot.HasValue() || Snapshot.Value().foreground_)) showProgress();
    return Handle;
}

void FileJobUi::PresentConversion(hc::media::MediaDialog *Host, const std::string &Id)
{
    auto *Body = Host->findChild<QWidget *>("hc.dialog.body");
    auto *Footer = Host->findChild<QWidget *>("hc.dialog.footer");
    for (auto *Item : Body->findChildren<QWidget *>(QString{}, Qt::FindDirectChildrenOnly))
        Item->hide();
    for (auto *Item : Footer->findChildren<QWidget *>(QString{}, Qt::FindDirectChildrenOnly))
        Item->hide();
    auto *Page = new QWidget(Body);
    Body->layout()->addWidget(Page);
    auto *Rows = new QVBoxLayout(Page);
    auto Label = [Rows] {
        auto *Text = new QLabel;
        Text->setTextFormat(Qt::PlainText);
        Text->setWordWrap(true);
        Rows->addWidget(Text);
        return Text;
    };
    auto *State = Label();
    auto *Path = Label();
    auto *Current = new QProgressBar;
    Rows->addWidget(Current);
    auto *Detail = Label();
    auto *Overall = Label();
    auto *Total = new QProgressBar;
    Rows->addWidget(Total);
    auto *Status = Label();
    Rows->addStretch();
    auto Button = [Footer](const QString &Text) {
        auto *B = new QPushButton(Text, Footer);
        B->setAutoDefault(false);
        Footer->layout()->addWidget(B);
        return B;
    };
    auto *Background = Button(tr("백그라운드 (F2)"));
    Background->setShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("background")));
    auto *Pause = Button(tr("일시 중지"));
    auto *Cancel = Button(tr("취소"));
    auto Prompt = std::make_shared<QPointer<hc::ui::FileJobInteraction>>();
    auto *Timer = new QTimer(Host);
    Timer->setInterval(160);
    auto Refresh = [=, this] {
        auto Read = scheduler_.Snapshot(Id);
        if (!Read.HasValue())
        {
            Timer->stop();
            Host->accept();
            return;
        }
        const auto &S = Read.Value();
        const auto &P = S.progress_;
        bool End = IsTerminal(S.state_);
        State->setText(tr("포맷 변환 · %1").arg(JobStatusText(S)));
        Path->setText(tr("원본  %1\n대상  %2").arg(DisplayPath(P.source_), DisplayPath(P.destination_)));
        const auto Set = [](QProgressBar *Bar, std::optional<double> Fraction) {
            Bar->setRange(0, Fraction ? 1000 : 0);
            if (Fraction)
                Bar->setValue(int(1000 * std::clamp(*Fraction, 0.0, 1.0)));
        };
        Set(Current, End && S.state_ == JobState::Completed ? std::optional<double>(1)
                     : P.phaseItemsTotal_.value_or(0) > 0
                         ? std::optional<double>(double(P.phaseItemsDone_.value_or(0)) / double(*P.phaseItemsTotal_))
                         : std::nullopt);
        Set(Total, JobFraction(S));
        Detail->setText(P.phaseItemsTotal_ ? tr("현재  %1 / %2")
                                                 .arg(DurationText(P.phaseItemsDone_.value_or(0) / 1000000),
                                                      DurationText(*P.phaseItemsTotal_ / 1000000))
                                           : PhaseText(P.phase_, S.metadata_.kind_));
        Overall->setText(tr("전체 출력 %1 / %2개 · %3")
                             .arg(ProcessedItems(S))
                             .arg(P.plannedItems_.value_or(0))
                             .arg(QString::fromStdString(P.mediaEncoding_)));
        if (S.error_)
            Status->setText(hc::ui::ErrorText(*S.error_));
        else if (!Status->property("backgroundLimit").toBool() && P.mediaSpeed_ > 0)
            Status->setText(tr("변환 속도 %1배").arg(P.mediaSpeed_, 0, 'f', 1));
        if (*Prompt && (!S.interaction_ || !(*Prompt)->Matches(S)))
        {
            (*Prompt)->Dismiss();
            Prompt->clear();
        }
        if (S.state_ == JobState::WaitingForUser && S.interaction_ && !*Prompt)
        {
            const auto Key = S.interaction_->id_;
            *Prompt = new hc::ui::FileJobInteraction(
                S, tr("포맷 변환"),
                [=, this](InteractionChoice Choice, const QString &Value) {
                    auto Result = Choice == InteractionChoice::Cancel
                                      ? scheduler_.Cancel(Id)
                                      : service_->Reply(Id, {Key, Choice, Value.toStdString()});
                    if (!Result.HasValue() && *Prompt)
                        (*Prompt)->SetError(hc::ui::ErrorText(Result.Failure()));
                },
                {}, {}, Host);
            auto* BackgroundKey = new QShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("background")), Prompt->data());
            connect(BackgroundKey, &QShortcut::activated, Host, [Host] { Host->reject(); });
            (*Prompt)->show();
        }
        Pause->setEnabled(!End && S.state_ != JobState::WaitingForUser);
        Pause->setText(S.state_ == JobState::Paused ? tr("계속") : tr("일시 중지"));
        Background->setEnabled(!End);
        Cancel->setText(End ? tr("닫기") : tr("취소"));
        if (End)
        {
            Timer->stop();
            if (autoClose_->isChecked() && S.state_ == JobState::Completed)
                Host->accept();
        }
    };
    auto Dismiss = [=, this] {
        auto Read = scheduler_.Snapshot(Id);
        if (Read.HasValue() && !IsTerminal(Read.Value().state_))
        {
            auto Changed = scheduler_.SetForeground(Id, false);
            if (!Changed.HasValue())
            {
                Status->setProperty("backgroundLimit", true);
                Status->setText(tr("백그라운드 작업 수가 가득 찼습니다. 이 창에서 계속합니다."));
                return;
            }
            Show();
            selectManagerJob(Id);
        }
        if (*Prompt) { (*Prompt)->Dismiss(); Prompt->clear(); }
        Host->accept();
    };
    Host->onDismiss_ = Dismiss;
    connect(Background, &QPushButton::clicked, Host, Dismiss);
    connect(Pause, &QPushButton::clicked, Host, [=, this] {
        const auto S = scheduler_.Snapshot(Id);
        if (S.HasValue())
            scheduler_.Pause(Id, S.Value().state_ != JobState::Paused);
    });
    connect(Cancel, &QPushButton::clicked, Host, [=, this] {
        const auto S = scheduler_.Snapshot(Id);
        if (S.HasValue() && !IsTerminal(S.Value().state_))
            scheduler_.Cancel(Id);
        else
            Host->accept();
    });
    connect(Timer, &QTimer::timeout, Host, Refresh);
    Page->show();
    Timer->start();
    Refresh();
}
void FileJobUi::ApplyDefaults()
{
    const auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject();
    graph_->setAxis(Options["jobGraphAxis"] == "time" ? fm::ui::TransferGraph::Time : fm::ui::TransferGraph::Progress);
    const bool AutoSize = Options["jobManagerAutoSize"].toBool(hc::defaults::DefaultValue("options/jobManagerAutoSize").toBool());
    if (AutoSize != managerAutoSize_) {
        managerAutoSize_ = AutoSize;
        if (manager_->isVisible()) updateManager();
    }
    SetFileJobPersistence(service_->Journal(), Options["enableJobRecovery"].toBool(hc::defaults::DefaultValue("options/enableJobRecovery").toBool()), Options["saveJobProgress"].toBool(hc::defaults::DefaultValue("options/saveJobProgress").toBool()));
    const bool ShowRecords = Options["showJobDetails"].toBool(hc::defaults::DefaultValue("options/showJobDetails").toBool());
    if (ShowRecords != appliedShowRecords_) {
        appliedShowRecords_ = ShowRecords;
        updateSelection(); dialog_->resize(dialog_->width(),std::min(dialog_->sizeHint().height(),dialog_->screen()->availableGeometry().height()-80));
    }
    const auto Limit = Options["jobConcurrency"].toInt(hc::defaults::DefaultValue("options/jobConcurrency").toInt());
    if (Limit == appliedConcurrency_) return; // Preserve a session override until the stored default changes.
    if (scheduler_.SetConcurrencyLimit(Limit).HasValue()) {
        appliedConcurrency_ = Limit;
        const QSignalBlocker Block(concurrency_); concurrency_->setValue(Limit);
    }
}

void FileJobUi::Background(bool Quiet, QWidget* Window)
{
    if (Window && dialog_->parentWidget() != Window) return;
    if (dialog_->isVisible()) backgroundJob(selectedId(), Quiet);
}

bool FileJobUi::backgroundJob(const std::string& Id, bool Quiet)
{
    const auto Snapshot = scheduler_.Snapshot(Id);
    if (Snapshot.HasValue() && !IsTerminal(Snapshot.Value().state_)) {
        const auto Changed = scheduler_.SetForeground(Id, false);
        if (!Changed.HasValue()) {
            const auto Current = scheduler_.Snapshot(Id);
            if (Current.HasValue() && !IsTerminal(Current.Value().state_)) {
                if (Quiet) return false;
                if (auto* Existing = dialog_->findChild<QMessageBox*>("hc.jobs.backgroundLimit")) { Existing->raise(); return false; }
                auto* Message = new hc::ui::MessageDialog(QMessageBox::Information, tr("백그라운드 실행 한도"),
                    tr("백그라운드 작업이 최대 %1개 실행 중입니다. 전경 작업을 유지합니다. 다른 작업이 끝난 뒤 다시 전환하세요.").arg(scheduler_.ConcurrencyLimit()), QMessageBox::Ok, dialog_);
                Message->setObjectName("hc.jobs.backgroundLimit"); Message->setAttribute(Qt::WA_DeleteOnClose); Message->open(); return false;
            }
        }
    }
    if (Id == selectedId()) dialog_->hide();
    return true;
}
void FileJobUi::Show(QWidget* Window)
{
    MoveJobDialog(manager_, Window ? Window : main_.data());
    updateManager();
    // 처음 초점이 동시 실행 한도에 가면 휠이나 화살표로 값이 바뀐다. 작업 목록에서 시작한다.
    if (!manager_->isVisible())
        (managerLists_->currentWidget() == jobList_ ? static_cast<QWidget*>(jobList_) : queueList_)->setFocus(Qt::OtherFocusReason);
    manager_->show(); manager_->raise(); manager_->activateWindow();
    // 넓은 창의 여분은 작업 목록이 쓴다. 사용자가 옮긴 경계는 그대로 둔다.
    if (managerSplit_->orientation() == Qt::Horizontal && !std::exchange(managerSplitReady_, true))
        managerSplit_->setSizes({managerSplit_->width() - managerSplit_->handleWidth() - managerDetails_->minimumWidth(), managerDetails_->minimumWidth()});
    updateSelection();
}
void FileJobUi::showProgress(bool Foreground) {
    const auto Snapshot = scheduler_.Snapshot(selectedId());
    if (Snapshot.HasValue() && !IsTerminal(Snapshot.Value().state_)) {
        if (Foreground) scheduler_.SetForeground(Snapshot.Value().id_, true);
        else if (Snapshot.Value().state_ == JobState::WaitingForUser) {
            showInteraction(Snapshot.Value());
            return;
        }
    }
    MoveJobDialog(dialog_, ParentFor(selectedId()));
    const bool Opening = !dialog_->isVisible();
    updateSelection(); fitProgressDialog(); dialog_->show(); dialog_->raise(); dialog_->activateWindow(); updateSelection();
    if (Opening) cancel_->setFocus(Qt::OtherFocusReason);
}
void FileJobUi::controlSelected(bool Pause)
{
    if (!Pause) {
        const auto Snapshot = scheduler_.Snapshot(selectedId());
        if (Snapshot.HasValue() && IsTerminal(Snapshot.Value().state_)) { dialog_->hide(); return; }
    }
    const auto Id = selectedId();
    const auto Current = scheduler_.Snapshot(Id);
    if (!Current.HasValue()) return;
    const auto Result = Pause ? scheduler_.Pause(Id, !Current.Value().pauseRequested_) : scheduler_.Cancel(Id);
    if (!Result.HasValue()) hc::ui::MessageDialog::warning(dialog_->isVisible() ? dialog_ : manager_, tr("작업 제어 실패"), hc::ui::ErrorText(Result.Failure()));
    updateSelection(); updateManager();
}
std::string FileJobUi::selectedId() const { return jobs_->currentData().toString().toStdString(); }

void FileJobUi::controlAll(JobControl Control)
{
    std::vector<std::string> Ids;
    for (const auto& Snapshot : scheduler_.Snapshots())
        if (acceptsControl(Snapshot, Control)) Ids.push_back(Snapshot.id_);
    if (Ids.empty()) return;
    auto Result = scheduler_.Control(Ids, Control);
    if (!Result.HasValue()) hc::ui::MessageDialog::warning(manager_, tr("일괄 제어 실패"), tr("작업 상태가 변경되었습니다. 목록을 확인하고 다시 실행하세요: %1").arg(hc::ui::ErrorText(Result.Failure())));
    updateManager(); updateSelection();
}
void FileJobUi::reorderSelected(int Direction)
{
    if (managerLists_->currentWidget() == jobList_) return;
    const auto Row = queueList_->currentRow();
    queueList_->MoveRow(Row, Row + Direction);
}
void FileJobUi::applyQueueOrder()
{
    std::vector<std::string> Ids;
    for (int Row = 0; Row < queueList_->count(); ++Row)
        Ids.push_back(queueList_->item(Row)->data(Qt::UserRole).toString().toStdString());
    const auto Result = scheduler_.ReorderQueued(Ids);
    // Let the shared widget finish restoring its persistent selection before refreshing.
    QTimer::singleShot(0, this, [this, Result] {
        updateManager();
        if (!Result.HasValue()) hc::ui::MessageDialog::warning(manager_, tr("순서 변경 실패"), hc::ui::ErrorText(Result.Failure()));
    });
}
void FileJobUi::updateManagerLayout()
{
    const auto Orientation = manager_->width() >= managerWideWidth ? Qt::Horizontal : Qt::Vertical;
    if (managerSplit_->orientation() == Orientation) return;
    managerSplit_->setOrientation(Orientation);
    managerOpen_->setChecked(Orientation == Qt::Horizontal);
}
void FileJobUi::selectManagerJob(const std::string& Id)
{
    const auto Row = jobs_->findData(QString::fromStdString(Id));
    if (Row < 0) return;
    filter_->setCurrentIndex(results_.contains(Id) ? HistoryTab : IncompleteTab);
    search_->clear();
    jobs_->setCurrentIndex(Row);
    updateManager();
    if (auto* Item = jobList_->currentItem()) jobList_->scrollToItem(Item);
    jobList_->setFocus();
}
bool FileJobUi::canRetry(const std::string& Id) const
{
    if (!preparingRetry_.empty()) return false;
    const auto Snapshot=scheduler_.Snapshot(Id);if(Snapshot.HasValue()&&Snapshot.Value().error_&&Snapshot.Value().error_->code_.starts_with("elevation-outcome-unknown"))return false;
    const auto Found = results_.find(Id);
    if (Found != results_.end() && hc::remote::panel::resumable(Found->second)) return true;
    if (Found == results_.end() || (!retryRequests_.contains(Id) && !preparedRetries_.contains(Id)) || !Found->second.cleanupErrors_.empty()) return false;
    const auto Current = scheduler_.Snapshot(Id);
    if (!Current.HasValue() || Current.Value().state_ != JobState::Failed || !Current.Value().retriedAs_.empty()) return false;
    return preparedRetries_.contains(Id) || Current.Value().failedItems_ > 0;
}
void FileJobUi::retrySelected()
{
    retryJob(selectedId());
}
void FileJobUi::retryJob(const std::string& Id)
{
    if (!canRetry(Id)) return;
    namespace R = hc::remote::panel;
    if (R::resumable(results_.at(Id))) {
        const auto Original = results_.at(Id);
        const auto At = ParseLocator(Original.snapshot_.progress_.destination_).Value();
        const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
        const auto Profile = R::Profile(Profiles, R::Id(At));
        if (Profile.isEmpty()) {
            hc::ui::MessageDialog::warning(manager_, tr("이어서 다시 시도"), tr("저장된 연결이 없습니다."));
            return;
        }
        const auto Source = DisplayPath(Original.snapshot_.progress_.source_);
        if (hc::ui::MessageDialog::question(manager_, tr("이어서 다시 시도"),
                tr("다음 파일을 이어서 복사할까요?\n%1\n→ %2\n\n복사가 끝나면 내용을 검증하고 원본은 그대로 둡니다.")
                    .arg(Source, R::Label(At, Profiles)), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        preparingRetry_ = Id;
        updateManagerSelection(&Original.snapshot_);
        auto Failed = [this] {
            preparingRetry_.clear();
            updateSelection();
            hc::ui::MessageDialog::warning(manager_, tr("이어서 다시 시도"),
                tr("연결 또는 전송 기록을 확인할 수 없습니다. 원본과 남은 임시본을 확인하세요."));
        };
        R::Sessions::Shared().Open(manager_, this, hc::settings::Paths().directory_, Profiles, At,
            [this, At, Profiles, Original, Id, Failed](const hc::remote::Frame& Reply) {
                auto Route = R::Sessions::Shared().Route(At, Profiles);
                if (Reply.kind_ != hc::remote::Kind::Response || !Route.HasValue()) { Failed(); return; }
                auto* Check = new QFutureWatcher<Result<R::Upload>>(this);
                connect(Check, &QFutureWatcher<Result<R::Upload>>::finished, this, [this, Id, Check, Failed] {
                    auto Candidate = Check->result();
                    Check->deleteLater();
                    if (!Candidate.HasValue() || !results_.contains(Id)) { Failed(); return; }
                    auto& Job = Candidate.Value();
                    auto Started = Submit(std::move(Job.request_), Job.context_, false, true, false, false, Id);
                    if (!Started.HasValue()) { Failed(); return; }
                    results_.at(Id).snapshot_.retriedAs_ = Started.Value().id_;
                    preparingRetry_.clear();
                    updateSelection();
                });
                Check->setFuture(QtConcurrent::run([Original, Route] { return R::resumeUpload(Original, Route.Value()); }));
            });
        return;
    }
    if (preparedRetries_.contains(Id)) {
        auto Record = preparedRetries_.at(Id); auto Context = retryContexts_.at(Id); const auto Original = results_.at(Id);
        Context.stopToken_ = {}; Context.deadline_ = std::chrono::steady_clock::time_point::max();
        auto Prepared = Record.build_(Original, Context);
        if (!Prepared.HasValue()) { hc::ui::MessageDialog::warning(manager_, tr("재시도 접수 실패"), hc::ui::ErrorText(Prepared.Failure())); return; }
        Prepared.Value().request_.metadata_ = Original.snapshot_.metadata_; Prepared.Value().request_.metadata_.retryOf_ = Id;
        const auto Label = QString::fromStdString(Original.snapshot_.metadata_.label_);
        auto Submitted = Submit(std::move(Prepared.Value()), Label, Record.build_, Record.submitted_);
        if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(manager_, tr("재시도 접수 실패"), hc::ui::ErrorText(Submitted.Failure())); return; }
        if (Record.submitted_) Record.submitted_(Submitted.Value().id_);
        preparedRetries_.erase(Id); retryContexts_.erase(Id); updateManager(); updateSelection(); return;
    }
    auto Request = retryRequests_.at(Id); auto Context = retryContexts_.at(Id); const auto Original = results_.at(Id);
    // A new user action gets a fresh cancellation/deadline, with the original
    // immutable source identity. Destination conflicts are asked again.
    Context.stopToken_ = {}; Context.deadline_ = std::chrono::steady_clock::time_point::max();
    ApplyWriteSettings(Context);
    Request.conflict_ = ConflictPolicy::Ask; Request.correlationId_.clear();
    managerRetry_->setEnabled(false);
    preparingRetry_ = Id; updateManagerSelection(&Original.snapshot_);
    using RetryResult = Result<FileOperationRequest>;
    auto* Watcher = new QFutureWatcher<RetryResult>(this);
    connect(Watcher, &QFutureWatcher<RetryResult>::finished, this, [this, Watcher, Id, Context] {
        auto Candidate = Watcher->result(); Watcher->deleteLater();
        preparingRetry_.clear();
        if (!Candidate.HasValue()) { hc::ui::MessageDialog::warning(manager_, tr("재시도 검증 실패"), hc::ui::ErrorText(Candidate.Failure())); updateSelection(); return; }
        if (closing_) return;
        const auto Parent = scheduler_.Snapshot(Id); if (!Parent.HasValue() || !canRetry(Id)) { updateSelection(); return; }
        const auto Request = Candidate.Value();
        auto Bind = reserveMutation(Request);
        const auto Rollback = qScopeGuard([&] { if (Bind) Bind({}); });
        if (closing_ || !canRetry(Id)) return;
        auto Prepared = PrepareFileOperation(Request, Context);
        if (!Prepared.HasValue()) { hc::ui::MessageDialog::warning(manager_, tr("재시도 접수 실패"), hc::ui::ErrorText(Prepared.Failure())); updateSelection(); return; }
        Prepared.Value().request_.metadata_ = Parent.Value().metadata_;
        Prepared.Value().request_.metadata_.retryOf_ = Id; Prepared.Value().request_.metadata_.options_ = tr("충돌: 다시 확인 · 재시도: 저장 전 실패한 항목만").toStdString();
        Prepared.Value().request_.foreground_ = true;
        auto Submitted = track(service_->Submit(std::move(Prepared.Value())), Request.operation_, Request.sources_.front().entry_.name_, true, &Bind);
        if (!Submitted.HasValue()) { hc::ui::MessageDialog::warning(manager_, tr("재시도 접수 실패"), hc::ui::ErrorText(Submitted.Failure())); updateSelection(); return; }
        const auto NewId = Submitted.Value().id_; retryRequests_[NewId] = Request; retryContexts_[NewId] = Context; endpoints_[NewId] = endpoints_[Id];
        if (onResubmitted_) onResubmitted_(NewId, Request);
        updateManager(); updateSelection();
    });
    Watcher->setFuture(QtConcurrent::run([Request = std::move(Request), Context, Original]() mutable -> RetryResult {
        std::vector<ItemOutcome> Failed;
        if (Original.outcomes_) {
            for (uint64_t Offset = 0; Offset < Original.outcomes_->Count(); Offset += 200) {
                auto Page = Original.outcomes_->Read(Offset, 200); if (!Page.HasValue()) return Page.Failure();
                for (const auto& Item : Page.Value().items_) if (Item.status_ == ItemOutcome::Status::Failed) Failed.push_back(Item);
            }
        } else for (const auto& Item : Original.items_) if (Item.status_ == ItemOutcome::Status::Failed) Failed.push_back(Item);
        std::vector<OperationSource> Sources;
        for (const auto& Item : Failed) {
            if (!Item.source_ || Item.destinationCommitted_ || Item.sourceRemoved_ || Item.source_->directory_)
                return Error{ErrorCategory::Unsupported, "retry-partially-committed-item-needs-review"};
            const auto Found = std::find_if(Request.sources_.begin(), Request.sources_.end(), [&](const auto& Source) { return Serialize(Source.entry_.id_) == Serialize(Item.source_->id_); });
            if (Found == Request.sources_.end()) return Error{ErrorCategory::StaleRevision, "retry-source-not-in-original-selection"};
            auto Current = Found->reader_->Resolve(Found->entry_.locator_, Context).get(); if (!Current.HasValue()) return Current.Failure();
            if (Serialize(Current.Value().id_) != Serialize(Found->entry_.id_) || Current.Value().size_ != Found->entry_.size_
                || Current.Value().modifiedUtcMs_ != Found->entry_.modifiedUtcMs_)
                return Error{ErrorCategory::StaleRevision, "retry-source-changed"};
            Sources.push_back(*Found);
        }
        if (Sources.empty()) return Error{ErrorCategory::InvalidRequest, "retry-no-failed-items"};
        Request.sources_ = std::move(Sources); return Request;
    }));
}
double FileJobUi::measuredRate(const JobSnapshot& Snapshot) const
{
    if (Snapshot.external_ && ProgressRate(Snapshot) == RateMode::Bytes)
        return Snapshot.state_ == JobState::Running && !Unseen(Snapshot) ? Snapshot.bytesPerSecond_ : 0;
    if (ProgressRate(Snapshot) == RateMode::None) return 0;
    if ((Snapshot.state_ != JobState::Running && Snapshot.state_ != JobState::Committing
            && !(Snapshot.state_ == JobState::Preparing && deletionJob(Snapshot))) || Snapshot.pauseRequested_ || Snapshot.cancelRequested_) return 0;
    const auto Found = samples_.find(Snapshot.id_); if (Found == samples_.end() || Found->second.size() < 2) return 0;
    const auto& History = Found->second; const auto& Latest = History.back();
    const auto Begin = std::find_if(History.begin(), History.end(), [&](const auto& Sample) { return Sample.elapsed_ >= Latest.elapsed_ - 2000; });
    auto First = Begin;
    for (auto It = Begin; It != History.end(); ++It) if (It->paused_) First = std::next(It);
    if (First == History.end() || Latest.elapsed_ <= First->elapsed_ || Latest.bytes_ < First->bytes_) return 0;
    return 1000.0 * (Latest.bytes_ - First->bytes_) / (Latest.elapsed_ - First->elapsed_);
}
bool FileJobUi::deletionJob(const JobSnapshot& Snapshot) const
{
    if (BaseKind(Snapshot.metadata_.kind_) == JobKind::Delete || Snapshot.metadata_.kind_ == JobKind::Recycle || Snapshot.metadata_.kind_ == JobKind::ArchiveDelete) return true;
    if (Snapshot.progress_.deletedFiles_) return true;
    const int At = jobs_->findData(QString::fromStdString(Snapshot.id_));
    return At >= 0 && jobs_->itemData(At, Qt::UserRole + 1).toInt() == int(hc::operations::FileOperation::Delete);
}
bool FileJobUi::acceptsControl(const JobSnapshot& Snapshot, JobControl Control) const
{
    if (IsTerminal(Snapshot.state_) || Snapshot.cancelRequested_) return false;
    switch (Control) {
    case JobControl::Start: return Snapshot.deferred_;
    case JobControl::Pause: return !Snapshot.pauseRequested_ && Snapshot.state_ != JobState::Paused;
    case JobControl::Resume: return Snapshot.pauseRequested_ || Snapshot.state_ == JobState::Paused;
    case JobControl::Cancel: return true;
    case JobControl::ForcePathWait: return !Snapshot.external_ && CanForcePathWait(Snapshot);
    }
    return false;
}
void FileJobUi::updateManagerSelection(const JobSnapshot* Snapshot)
{
    const bool QueueView = managerLists_->currentWidget() != jobList_;
    const auto Selected = QueueView
        ? (queueList_->currentItem() ? queueList_->currentItem()->data(Qt::UserRole).toString() : QString{})
        : (jobList_->currentItem() && !jobList_->currentItem()->isHidden()
            ? jobList_->currentItem()->data(0, Qt::UserRole).toString() : QString{});
    const bool Visible = Snapshot && !Selected.isEmpty() && Selected.toStdString() == Snapshot->id_;
    managerStart_->setEnabled(Visible && acceptsControl(*Snapshot, JobControl::Start));
    managerStart_->setVisible(managerStart_->isEnabled());
    managerProgress_->setEnabled(Visible && !Snapshot->deferred_);
    managerRespond_->setVisible(Visible && Snapshot->state_ == JobState::WaitingForUser && !Snapshot->cancelRequested_);
    managerForeground_->setEnabled(Visible && !Snapshot->deferred_ && !Snapshot->foreground_ && !IsTerminal(Snapshot->state_));
    managerPause_->setEnabled(Visible && (acceptsControl(*Snapshot, JobControl::Pause) || acceptsControl(*Snapshot, JobControl::Resume)));
    managerPause_->setVisible(managerPause_->isEnabled());
    managerPause_->setText(pause_->text());
    managerCancel_->setEnabled(Visible && acceptsControl(*Snapshot, JobControl::Cancel));
    managerRetry_->setEnabled(Visible && canRetry(Snapshot->id_));
    managerRetry_->setVisible(managerRetry_->isEnabled() || (Visible && preparingRetry_ == Snapshot->id_));
    const bool Resume = Visible && results_.contains(Snapshot->id_) && hc::remote::panel::resumable(results_.at(Snapshot->id_));
    managerRetry_->setText(Visible && preparingRetry_ == Snapshot->id_ ? tr("재시도 확인 중…")
        : Resume ? tr("이어서 다시 시도(&T)") : tr("실패 항목 재시도(&T)"));
    const auto At = queueList_->currentRow();
    queueUp_->setEnabled(Visible && QueueView && At > 0);
    queueDown_->setEnabled(Visible && QueueView && At >= 0 && At + 1 < queueList_->count());
    managerBlocker_->setVisible(Visible && !Snapshot->wait_.jobId_.empty());
    managerForcePathWait_->setVisible(Visible && acceptsControl(*Snapshot, JobControl::ForcePathWait));
    const auto Fraction = Visible ? JobFraction(*Snapshot) : std::nullopt;
    auto* Bar = managerDetails_->findChild<QProgressBar*>("hc.jobs.managerFraction");
    Bar->setVisible(Fraction.has_value());
    auto* SelectedCard = managerDetails_->findChild<QGroupBox*>("hc.jobs.selectedGroup");
    SelectedCard->setTitle(tr("선택 작업"));
    const bool OnPeer = Visible && Snapshot->external_;
    auto* FirstKey = managerDetails_->findChild<QLabel*>("hc.jobs.key0");
    FirstKey->setMinimumWidth(OnPeer ? 88 : 80);
    FirstKey->setText(OnPeer ? tr("실행 위치") : tr("보낸 크기"));
    managerDetails_->findChild<QLabel*>("hc.jobs.key1")->setText(OnPeer ? tr("처리한 크기") : tr("지난 시간"));
    managerDetails_->findChild<QLabel*>("hc.jobs.key5")->setText(tr("끊기면"));
    selectionSummary_->show();
    auto* Hint = managerDetails_->findChild<QLabel*>("hc.jobs.selectedHint");
    Hint->hide();
    if (Fraction) Bar->setValue(static_cast<int>(std::clamp(*Fraction * 100, 0.0, 100.0)));
    auto* Summary = static_cast<hc::qt::ElidedLabel*>(selectionSummary_);
    const auto Field = [&](int Row, const QString& Text = {}) {
        auto* Key = managerDetails_->findChild<QLabel*>(QStringLiteral("hc.jobs.key%1").arg(Row));
        auto* Value = managerDetails_->findChild<QLabel*>(QStringLiteral("hc.jobs.value%1").arg(Row));
        Key->setVisible(!Text.isEmpty());
        Value->setVisible(!Text.isEmpty());
        // 보이지 않는 줄 바꿈 자리를 경로 구분자 앞에 넣는다.
        auto Shown = Text;
        if (Value->wordWrap()) Shown.replace('\\', QStringLiteral("\u200B\\")).replace('/', QStringLiteral("\u200B/"));
        Value->setText(Shown);
        Value->setToolTip(Text);
    };
    for (int Row = 0; Row < 6; ++Row) Field(Row);
    if (!Visible) {
        Summary->SetLineCount(1);
        Summary->SetText(tr("선택한 작업 없음"));
        return;
    }

    QStringList Lines{QString::fromStdString(Snapshot->metadata_.label_), JobStatusText(*Snapshot)};
    const JobEndpoints Paths(Snapshot->metadata_);
    const bool Transfer = Snapshot->metadata_.kind_ == JobKind::Copy || Snapshot->metadata_.kind_ == JobKind::Move
        || (Paths.peer_ && !OnPeer && (Snapshot->metadata_.kind_ == JobKind::Extract || Snapshot->metadata_.kind_ == JobKind::ArchiveCreate
            || Snapshot->metadata_.kind_ == JobKind::ArchiveSeparate || Snapshot->metadata_.kind_ == JobKind::IsoCreate || Snapshot->metadata_.kind_ == JobKind::ArchiveAdd));
    const bool Network = OnPeer || (Transfer && (Paths.wfx_ || Paths.peer_ || !Paths.connection_.isEmpty()));
    QStringList Hints;
    QString File;
    if (OnPeer) {
        SelectedCard->setTitle(QString::fromStdString(Snapshot->metadata_.label_).replace('&', "&&"));
        Bar->hide();
        const auto& Progress = Snapshot->progress_;
        Field(0, peers_->Here(Snapshot->id_) ? tr("내 PC") : Paths.runs_);
        if (Progress.bytesTotal_ || Progress.bytesDone_) {
            hc::columns::FormatOptions Format;
            Format.size_ = hc::columns::SizeFormat::Adaptive;
            const auto Size = [&](quint64 Value) { return hc::columns::Format(hc::columns::CellValue::Ready(Value), Format); };
            auto Done = Size(Progress.bytesDone_);
            const auto Total = Progress.bytesTotal_ ? Size(*Progress.bytesTotal_) : tr("미상");
            if (const auto Unit = Done.section(' ', -1); Done.contains(' ') && Total.endsWith(' ' + Unit)) Done.chop(Unit.size() + 1);
            Field(1, tr("%1 / %2").arg(Done, Total));
        }
        if (const auto Remaining = RemainingTime(*Snapshot, measuredRate(*Snapshot)); !Remaining.isEmpty()) Field(2, Remaining);
        Field(3, Paths.folder_);
        if (!IsTerminal(Snapshot->state_)) {
            Field(5, peers_->Here(Snapshot->id_) ? tr("이어서 전송") : tr("%1에서 계속").arg(Paths.runs_));
            if (Unseen(*Snapshot)) Hints.append(UnseenText(*Snapshot));
            Hints.append(peers_->Continues(Snapshot->id_) ? tr("파일 내용은 내 PC로 오지 않습니다. 내 PC의 HC를 닫아도 작업은 계속됩니다.")
                : peers_->Needed(Snapshot->id_) ? tr("파일을 보낸 뒤 %1에서 압축 파일에 추가합니다. 끝날 때까지 내 PC의 HC를 닫지 마세요.").arg(Paths.runs_)
                : tr("아직 %1에 보내지 않았습니다. 연결되면 시작합니다.").arg(Paths.runs_));
        }
    } else if (Network) {
        File = QString::fromStdString(Snapshot->progress_.currentItem_);
        if (File.isEmpty()) File = Paths.source_;
        File = QDir::fromNativeSeparators(File).section('/', -1);
        if (!File.isEmpty()) SelectedCard->setTitle(QString(File).replace('&', "&&"));
        Bar->hide();
        if (!Paths.upload_) FirstKey->setText(tr("받은 크기"));
        if (Paths.wfx_) managerDetails_->findChild<QLabel*>("hc.jobs.key5")->setText(tr("취소하면"));
    }
    if (!Paths.source_.isEmpty()) Lines.append(tr("원본  %1").arg(Paths.source_));
    if (OnPeer) {
    } else if (Transfer) {
        const auto& Progress = Snapshot->progress_;
        hc::columns::FormatOptions Format;
        Format.size_ = hc::columns::SizeFormat::Adaptive;
        const auto Size = [&](quint64 Value) { return hc::columns::Format(hc::columns::CellValue::Ready(Value), Format); };
        auto Done = Size(Progress.bytesDone_);
        const auto Total = Progress.bytesTotal_ ? Size(*Progress.bytesTotal_) : tr("미상");
        // Say a shared unit once: 91.9 / 148.2 MB.
        if (const auto Unit = Done.section(' ', -1); Done.contains(' ') && Total.endsWith(' ' + Unit)) Done.chop(Unit.size() + 1);
        Field(0, tr("%1 / %2").arg(Done, Total));
        Field(3, Paths.folder_.isEmpty() ? Paths.destination_ : Paths.folder_);
        if (Paths.wfx_ && !Paths.upload_) {
            Field(5, tr("받은 만큼 남김"));
            Hints.append(tr("받는 동안 다른 폴더로 이동해도 됩니다."));
        }
        if (Paths.peer_) Field(5, tr("이어서 전송"));
        if (!Paths.connection_.isEmpty()) {
            const auto Count = Paths.connection_["advanced"].toObject()["parallel"].toInt();
            if (Count > 0) Field(4, tr("%1개").arg(Count));
            Field(5, tr("이어서 전송"));
            if (Paths.upload_ && Snapshot->state_ == JobState::Running)
                Hints.append(tr("다 보낼 때까지 서버에는 .%1.hc-part로 보입니다.").arg(File));
            else if (!Paths.upload_ && Snapshot->state_ == JobState::Running)
                Hints.append(tr("받는 동안 다른 폴더로 이동해도 됩니다."));
        }
    } else if (!Paths.destination_.isEmpty()) Lines.append(tr("대상  %1").arg(Paths.destination_));
    if (!Snapshot->progress_.currentItem_.empty())
        Lines.append(tr("현재  %1").arg(QString::fromStdString(Snapshot->progress_.currentItem_)));
    if(Snapshot->metadata_.kind_==JobKind::MediaConvert){
        const auto& P=Snapshot->progress_;
        Lines.append(tr("출력 %1 / %2개").arg(ProcessedItems(*Snapshot)).arg(P.plannedItems_.value_or(0)));
        if(P.phaseItemsTotal_)Lines.append(tr("현재 재생 시간 %1 / %2").arg(DurationText(P.phaseItemsDone_.value_or(0)/1000000),DurationText(*P.phaseItemsTotal_/1000000)));
        if(!P.mediaEncoding_.empty())Lines.append(QString::fromStdString(P.mediaEncoding_));
        if(P.mediaSpeed_>0)Lines.append(tr("변환 속도 %1배").arg(P.mediaSpeed_,0,'f',1));
    }
    if (const auto Phase = PhaseText(Snapshot->progress_.phase_, Snapshot->metadata_.kind_); !Phase.isEmpty() && !IsTerminal(Snapshot->state_))
        Lines.append(Phase);
    if (Fraction)
        Lines.append(tr("진행 %1%").arg(*Fraction == 1.0 ? 100L : std::min(99L, std::lround(100 * *Fraction))));
    if (!Snapshot->deferred_ && Snapshot->submitted_ != std::chrono::steady_clock::time_point{}) {
        const auto End = IsTerminal(Snapshot->state_) ? Snapshot->updated_ : std::chrono::steady_clock::now();
        const auto Seconds = std::chrono::duration_cast<std::chrono::seconds>(End - Snapshot->submitted_).count();
        auto Time = tr("경과 %1").arg(DurationText(Seconds));
        if (const auto Remaining = RemainingTime(*Snapshot, measuredRate(*Snapshot)); !Remaining.isEmpty()) {
            const auto Kind = Snapshot->metadata_.kind_;
            const bool Archive = Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveSeparate || Kind == JobKind::IsoCreate;
            Time += (Archive ? tr(" · 현재 단계 남은 시간 %1") : tr(" · 남은 시간 %1")).arg(Remaining);
        }
        if (OnPeer) {
        } else if (Transfer) {
            const auto Remaining = RemainingTime(*Snapshot, measuredRate(*Snapshot));
            if (!Network || Remaining.isEmpty()) Field(1, DurationText(Seconds));
            Field(2, Remaining);
        } else Lines.append(Time);
    }
    if (!Snapshot->deferred_ && Snapshot->state_ != JobState::Queued)
        Lines.append(tr("완료 %1 / 건너뜀 %2 / 실패 %3").arg(Snapshot->completedItems_).arg(Snapshot->skippedItems_).arg(Snapshot->failedItems_));

    if (Network) {
        const auto Counts = Lines.isEmpty() ? QString() : Lines.back();
        Lines.clear();
        // 건너뛰거나 실패한 항목이 있을 때만 결과를 함께 보인다.
        if (OnPeer && Snapshot->skippedItems_ + Snapshot->failedItems_ > 0) Lines.append(Counts);
        Hint->setText(Hints.join('\n'));
        Hint->setVisible(!Hints.isEmpty());
    }
    if (!preparingRetry_.empty() && preparingRetry_ == Snapshot->id_) Lines.append(tr("실패 항목과 원본을 확인하고 있습니다."));
    else if (Snapshot->cancelRequested_ && !IsTerminal(Snapshot->state_)) Lines.append(tr("현재 변경 확정과 정리를 마친 뒤 취소됩니다."));
    else if (Snapshot->error_ && Snapshot->error_->code_ == "job-interrupted") {
        if (StoredPath(Snapshot->metadata_.source_).startsWith("git://"))
            Lines.append(tr("커밋 폴더에서 꺼내던 작업이 중단되었습니다. 대상을 확인한 뒤 커밋 폴더를 다시 열고 복사하십시오."));
        else Lines.append(Transfer ? tr("이전 전송이 중단되었습니다.") : tr("이전 실행이 중단되었습니다. 이름 변경은 이력에서 이어 실행하거나 복구할 수 있습니다."));
        if (const auto Found = results_.find(Snapshot->id_); Found != results_.end()) {
            for (const auto& Artifact : Found->second.cleanupErrors_) {
                if (Artifact.code_ != "recovery-artifact-preserved") continue;
                Lines.append(tr("남은 임시본  %1").arg(DisplayPath(Artifact.userAction_)));
                break;
            }
        }
    }
    else if (Unseen(*Snapshot)) {}
    else if (Snapshot->state_ == JobState::Paused) Lines.append(tr("재개하면 남은 작업을 이어 실행합니다."));
    else if (Snapshot->pauseRequested_) Lines.append(tr("안전한 시점에 일시 중지합니다."));
    else if (Snapshot->deferred_) Lines.append(tr("선택 작업 시작 또는 대기열 시작으로 실행하세요."));
    else if (Snapshot->state_ == JobState::WaitingForUser) Lines.append(tr("응답하기를 눌러 처리 방법을 선택하세요."));
    else if (Snapshot->wait_.reason_ == JobWaitReason::BackgroundLimit)
        Lines.append(tr("백그라운드 실행 슬롯이 비면 자동으로 시작합니다."));
    else if (Snapshot->wait_.reason_ == JobWaitReason::Resource) {
        const auto Owner = scheduler_.Snapshot(Snapshot->wait_.jobId_);
        const auto Label = Owner.HasValue() ? QString::fromStdString(Owner.Value().metadata_.label_) : QString{};
        const auto& Resource = Snapshot->wait_.resource_;
        const auto Separator = Resource.find(':');
        Lines.append(tr("대기 대상  %1").arg(QString::fromStdString(Resource.substr(Separator == std::string::npos ? 0 : Separator + 1))));
        if (!Label.isEmpty()) Lines.append(tr("‘%1’의 사용이 끝나면 자동으로 시작합니다.").arg(Label));
    } else if (!Snapshot->retriedAs_.empty()) Lines.append(tr("재시도가 새 작업으로 접수되었습니다."));
    else if (Snapshot->state_ == JobState::Failed) Lines.append(tr("진행 창에서 실패 내용을 확인하세요."));
    Summary->setVisible(!Lines.isEmpty());
    Summary->SetLineCount(qMax(1, int(Lines.size())));
    Summary->SetText(Lines.join('\n'));
}

void FileJobUi::updateJobs()
{
    if (!hc::settings::AppSettings().Editing()) ApplyDefaults();
    for (auto It = pending_.begin(); It != pending_.end();)
    {
        if (It->second.completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) { ++It; continue; }
        const auto Stored = results_.insert_or_assign(It->first, It->second.completion_.get()).first;
        if (auto Scope = passwordScopes_.find(It->first); Scope != passwordScopes_.end()) { Scope->second.request_stop(); passwordScopes_.erase(Scope); }
        It = pending_.erase(It);
        if (Stored->second.snapshot_.state_ != JobState::Failed || (Stored->second.snapshot_.failedItems_ == 0 && !preparedRetries_.contains(Stored->first)) || !Stored->second.cleanupErrors_.empty()) {
            retryRequests_.erase(Stored->first); retryContexts_.erase(Stored->first);
            preparedRetries_.erase(Stored->first);
        }
        QPointer<QWidget> Owner = ParentFor(Stored->first);
        if (!closing_ && !reported_.erase(Stored->first) && !HostOf(Stored->first) && !CloseFinishedJob(Stored->second) && (Stored->second.snapshot_.state_ == JobState::Failed
            || Stored->second.snapshot_.failedItems_ || Stored->second.snapshot_.error_ || !Stored->second.cleanupErrors_.empty())) {
            const auto& Snapshot = Stored->second.snapshot_;
            const auto JobId = Snapshot.id_;
            auto* Message = new hc::ui::MessageDialog(QMessageBox::Warning, tr("파일 작업 실패"),
                tr("파일 작업을 완료하지 못했습니다. 완료 %1 / 건너뜀 %2 / 실패 %3")
                    .arg(Snapshot.completedItems_).arg(Snapshot.skippedItems_).arg(Snapshot.failedItems_),
                QMessageBox::Ok, dialog_->isVisible() && dialog_->parentWidget() == Owner ? dialog_ : Owner.data());
            Message->setOption(QMessageBox::Option::DontUseNativeDialog);
            Message->setObjectName("hc.jobs.failure");
            Message->setProperty("hc.jobs.id", QString::fromStdString(Snapshot.id_));
            Message->setAttribute(Qt::WA_DeleteOnClose);
            Message->setTextFormat(Qt::PlainText);
            Message->setMinimumWidth(480);
            QString Information;
            const auto PartialCopies = std::count_if(Stored->second.items_.begin(), Stored->second.items_.end(), [](const auto& Item) {
                return Item.status_ != ItemOutcome::Status::Completed && Item.destinationCommitted_ && !Item.sourceRemoved_;
            });
            if (Snapshot.error_) {
                const auto& Error = *Snapshot.error_;
                Information = hc::ui::ErrorText(Error);
                if (!Error.nativePath_.empty()) Information += "\n" + DisplayPath(Error.nativePath_);
            }
            if (PartialCopies) {
                Information += tr("\n복사 완료, 후처리 실패: 확인된 %1개 항목은 대상에 저장되었습니다.").arg(PartialCopies);
                if (BaseKind(Snapshot.metadata_.kind_) == JobKind::Move) Information += tr("\n이동 원본은 유지되었습니다. 원본과 대상을 확인하세요.");
            }
            if (!Snapshot.metadata_.source_.empty()) Information += tr("\n원본: %1").arg(DisplayPath(Snapshot.metadata_.source_));
            if (!Snapshot.metadata_.destination_.empty()) Information += tr("\n대상: %1").arg(DisplayPath(Snapshot.metadata_.destination_));
            for (const auto& Error : Stored->second.cleanupErrors_) {
                Information += "\n" + hc::ui::ErrorText(Error);
                if (!Error.nativePath_.empty()) Information += "\n" + DisplayPath(Error.nativePath_);
            }
            Message->setInformativeText(Information.trimmed());
            // 본문은 오류 화면(Carbon 시안 er-06): 무엇이(머리) · 왜 · 영향 · 원본/대상 · 접힌 세부 정보(코드 · OS 원문 · 경로).
            // 글(text · informativeText)은 API · 자동화에 그대로 남는다.
            {
                using hc::operations::JobKind; const auto Kind = Snapshot.metadata_.kind_;
                const auto Verb = Kind == JobKind::RecycleRestore ? tr("복원") : Kind == JobKind::RecycleEmpty ? tr("삭제") : Kind == JobKind::Copy ? tr("복사") : Kind == JobKind::Move ? tr("이동") : Kind == JobKind::Delete ? tr("삭제")
                    : Kind == JobKind::Recycle ? tr("휴지통으로 이동") : Kind == JobKind::Extract ? tr("압축 해제")
                    : (Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveAdd) ? tr("압축")
                    : (Kind == JobKind::Rename || Kind == JobKind::BatchRename) ? tr("이름 변경") : Kind == JobKind::MediaConvert ? tr("변환") : tr("처리");
                const auto Source = DisplayPath(Snapshot.metadata_.source_), Target = DisplayPath(Snapshot.metadata_.destination_);
                QString Name;
                for (const auto& Item : Stored->second.items_)
                    if (Item.status_ == ItemOutcome::Status::Failed && Item.source_ && !Item.source_->name_.empty()) { Name = QString::fromStdString(Item.source_->name_); break; }
                if (Name.isEmpty() && Snapshot.failedItems_ <= 1 && !Source.isEmpty() && !Source.contains(" > ")) Name = QFileInfo(QDir::fromNativeSeparators(Source)).fileName();
                const auto Presented = Snapshot.error_ ? hc::ui::DescribeError(*Snapshot.error_)
                    : hc::ui::DescribeError(QString(), hc::storage::ErrorCategory::Internal);
                const bool Copying = Kind == JobKind::Copy || Kind == JobKind::Extract || Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveAdd;
                auto Screen = hc::ui::DescribeFileJobScreen(Presented, Verb, Name, int(Snapshot.failedItems_), Target, int(Snapshot.completedItems_),
                    Copying, BaseKind(Kind) == JobKind::Move || BaseKind(Kind) == JobKind::Delete || Kind == JobKind::Recycle);
                if (PartialCopies) Screen.impact_ = tr("확인된 %1개 항목은 대상에 저장되었지만 후처리하지 못했습니다.").arg(PartialCopies)
                    + (BaseKind(Kind) == JobKind::Move ? tr(" 이동 원본은 유지되었습니다.") : QString());
                if (!Snapshot.error_) { Screen.description_ = tr("일부 항목을 %1하지 못했습니다.").arg(Verb); Screen.hint_ = tr("작업 관리자에서 실패한 항목을 확인하세요."); }
                QStringList Cleanup;
                for (const auto& Error : Stored->second.cleanupErrors_) Cleanup << hc::ui::ErrorText(Error) + (Error.nativePath_.empty() ? QString() : "\n" + DisplayPath(Error.nativePath_));
                if (!Cleanup.isEmpty()) Screen.details_ += (Screen.details_.isEmpty() ? QString() : QStringLiteral("\n")) + tr("정리 오류:\n%1").arg(Cleanup.join('\n'));
                auto* Body = Message->SetErrorScreen(Screen, tr("파일 작업 실패 · %1 · 완료 %2 · 건너뜀 %3 · 실패 %4").arg(Verb)
                    .arg(Snapshot.completedItems_).arg(Snapshot.skippedItems_).arg(Snapshot.failedItems_));
                if (!Source.isEmpty()) Body->addField(tr("원본"), Source);
                if (!Target.isEmpty()) Body->addField(tr("대상"), Target);
            }
            if (auto* Ok = Message->button(QMessageBox::Ok)) Ok->setText(tr("확인(&O)"));
            // 다음 행동: 실패 항목 재시도(작업 관리자와 같은 동작)가 가능하면 '다시 시도'.
            if (canRetry(JobId)) {
                auto* Retry = Message->addButton(tr("다시 시도(&T)"), QMessageBox::ActionRole);
                Retry->setObjectName("hc.jobs.failureRetry");
                QObject::connect(Retry, &QPushButton::clicked, this, [this, JobId] { retryJob(JobId); });
            }
            // Consume each completion once; other jobs and controls stay usable.
            Message->setWindowModality(Qt::NonModal);
            Message->show();
        }
        if (!closing_ && Stored->second.snapshot_.state_ == JobState::Completed && Stored->second.snapshot_.skippedItems_ &&
            !HostOf(Stored->first) && (StoredPath(Stored->second.snapshot_.metadata_.source_).startsWith("git://") ||
                std::ranges::any_of(Stored->second.items_, [](const auto& Item) {
                    return Item.status_ == ItemOutcome::Status::Skipped && Item.error_ && Item.item_.starts_with("git://");
                }))) {
            auto* Report = new GitCopyReport(Owner.data(), Stored->second);
            Report->show();
        }
        if (onFinished_) onFinished_(Stored->second);
        const auto Notification = notifications_[Stored->first]; notifications_.erase(Stored->first);
        if (auto* Window = qobject_cast<QMainWindow*>(Owner.data()); Window && !dialog_->isVisible() && Notification != "none") {
            if (Notification == "attention" || Notification == "sound") QApplication::alert(Window, 3000);
            if (Notification == "sound") QApplication::beep();
            const auto Message = tr("파일 작업 %1 · 완료 %2 / 실패 %3").arg(StateText(Stored->second.snapshot_.state_)).arg(Stored->second.snapshot_.completedItems_).arg(Stored->second.snapshot_.failedItems_);
            Window->statusBar()->showMessage(Message, 10000);
            Window->setProperty("hc.jobs.lastNotification", Message);
        }
        if (Stored->first == selectedId() && autoClose_->isChecked() && CloseFinishedJob(Stored->second)) dialog_->hide();
    }
    const auto Snapshots = scheduler_.Snapshots();
    for (auto& [Window, Ui] : windows_) if (Ui.taskbar_) Ui.taskbar_->Update(Snapshots);
    recordSamples(Snapshots);
    updateManager();
    // Snapshot polling recovers even when a bounded event subscriber drops progress.
    if (dialog_->isVisible() || manager_->isVisible()) updateSelection();
    updateRemoteJobs(Snapshots);
    updateInteractions(Snapshots);
    if (closing_ && !blocksClosing() && main_ && !passwordDialogOpen_) {
        timer_->stop();
        const QPointer<FileJobUi> Alive = this;
        main_->setProperty("hc.jobs.closePending", false);
        const auto Retry = std::exchange(retryClose_, {});
        const bool Closed = Retry ? Retry() : main_->close();
        // 다른 까닭으로 창이 남았으면 새 작업을 다시 받는다. 뷰어를 기다리는 닫기는 아직 이어진다.
        if (Alive && !Closed && main_ && !main_->property("hc.viewer.closePending").toBool()) {
            closing_ = false; timer_->start();
            if (stayed_) stayed_();
        }
    }
}

void FileJobUi::updateSelection()
{
    previousPage_->setEnabled(false); nextPage_->setEnabled(false);
    auto Current = scheduler_.Snapshot(selectedId());
    if (!Current.HasValue()) if (const auto Found = results_.find(selectedId()); Found != results_.end()) Current = Found->second.snapshot_;
    const bool Valid = Current.HasValue();
    const auto Snapshot = Valid ? Current.Value() : JobSnapshot{};
    const bool Active = Valid && !IsTerminal(Snapshot.state_);
    forcePathWait_->setVisible(Valid && acceptsControl(Snapshot, JobControl::ForcePathWait));
    pause_->setEnabled(Active && !Snapshot.cancelRequested_ && Snapshot.state_ != JobState::WaitingForUser);
    pause_->setText(Snapshot.state_ == JobState::Paused ? tr("재개(&P)") : Snapshot.pauseRequested_ ? tr("일시 중지 요청 해제(&P)") : tr("일시 중지(&P)"));
    if (managerPause_) updateManagerSelection(Valid ? &Snapshot : nullptr);
    cancel_->setEnabled(Valid && (!Active || !Snapshot.cancelRequested_));
    cancel_->setText(Active ? tr("취소(&C)") : tr("닫기(&C)"));
    const bool Password = Active && Snapshot.interaction_ && Snapshot.interaction_->kind_ == InteractionKind::Password;
    const bool FileInUse = Active && Snapshot.interaction_ && Snapshot.interaction_->kind_ == InteractionKind::RetryFailure
        && Snapshot.interaction_->reason_.starts_with("file-in-use:");
    const bool ShowRecords = hc::settings::AppSettings().CommittedObject()["options"].toObject()["showJobDetails"].toBool(hc::defaults::DefaultValue("options/showJobDetails").toBool());
    details_->setVisible(ShowRecords);
    pagesBlock_->setVisible(ShowRecords);
    previousPage_->setVisible(ShowRecords); nextPage_->setVisible(ShowRecords);
    QString Notice;
    if (Snapshot.error_) Notice = hc::ui::ErrorText(*Snapshot.error_);
    else if (Snapshot.progress_.noTransferProgress_)
        Notice = tr("%1의 진행 알림이 10분 넘게 없습니다. 전송은 계속하고 있습니다. 기다리거나 중단할 수 있습니다.").arg(QString::fromStdString(Snapshot.progress_.currentItem_));
    if (Snapshot.interaction_) Notice = Password ? tr("응답 대기 · 비밀번호 입력 창에서 응답하세요.") : tr("응답 대기 · 안내 창에서 처리 방법을 선택하세요.");
    notice_->setText(Notice); notice_->setVisible(Valid && !Notice.isEmpty());
    if (!Valid) {
        metrics_->clear(); graph_->hide(); graphToggle_->hide();
        sourceBlock_->hide(); destinationBlock_->hide(); currentBlock_->hide();
        status_->setText(tr("파일 작업이 없습니다.")); details_->clear(); overallMetrics_->clear(); overallPercent_->clear();
        progress_->setRange(0, 1); progress_->setValue(0); progress_->setFormat({}); return;
    }
    updateProgressView(Snapshot);
    QString Details;
    if (!Snapshot.metadata_.options_.empty() && !Snapshot.metadata_.options_.starts_with("extract;")) Details += tr("옵션: %1\n").arg(QString::fromStdString(Snapshot.metadata_.options_));
    if (!Snapshot.metadata_.retryOf_.empty()) Details += tr("재시도 원본 작업: %1\n").arg(QString::fromStdString(Snapshot.metadata_.retryOf_));
    if (Snapshot.error_ && Snapshot.error_->code_ == "job-interrupted") Details += tr("이전 실행이 중단되었습니다. 자동 실행하지 않습니다. 원본·목적지·보존 파일을 확인하세요.\n");
    if (Snapshot.interaction_)
        Details += Password ? tr("압축 파일의 비밀번호를 입력하세요. 다른 파일 작업은 계속 진행할 수 있습니다.") : Snapshot.interaction_->kind_ == InteractionKind::DeleteConfirmation
            ? Snapshot.interaction_->reason_ == "confirm-recycle-delete" ? tr("선택한 항목을 Windows 휴지통으로 이동합니다.") : tr("선택한 항목과 하위 항목을 영구 삭제합니다. 휴지통에서 복원할 수 없습니다.")
            : Snapshot.interaction_->kind_ == InteractionKind::ReadOnlyRemoval ? tr("읽기 전용 항목의 삭제를 허용할지 선택하세요. 모두 허용은 이 작업 안에서만 적용됩니다.")
            : Snapshot.interaction_->kind_==InteractionKind::Elevation ? tr("작업을 완료하지 못했습니다. 관리자 권한 재시도 등 처리 방법을 선택하세요.")
            : Snapshot.interaction_->kind_==InteractionKind::RetryFailure ? tr("작업 실패 후 재시도 또는 취소 응답을 기다립니다.") : tr("목적지에 같은 이름의 항목이 있습니다. 처리 방법을 선택하세요.");
    if (Snapshot.error_) Details += "\n" + hc::ui::ErrorText(*Snapshot.error_);
    if (const auto It = results_.find(Snapshot.id_); It != results_.end())
    {
        loadResultPage(Snapshot.id_);
        std::size_t Shown = 0;
        const auto& Items = It->second.outcomes_ ? resultPage_ : It->second.items_;
        for (const auto& Item : Items)
        {
            if (++Shown > 200) { Details += tr("\n표시 한도: 처음 200개 항목. 전체 결과는 작업 이력에 보관됩니다."); break; }
            const bool Companion = Item.source_ && Item.source_->hints_.contains("companionOf");
            Details += "\n" + DisplayPath(Item.item_) + " — " + (Companion ? tr("딸린 파일 ") : QString{}) + (Item.status_ == ItemOutcome::Status::Completed ? tr("완료")
                : Item.status_ == ItemOutcome::Status::Skipped ? tr("건너뜀") : tr("실패"));
            if(Item.source_&&Item.source_->hints_.contains("securityBackup")) {
                const auto Backup=QJsonDocument::fromJson(QByteArray::fromStdString(Item.source_->hints_.at("securityBackup"))).object();
                if(!Backup["backupPath"].toString().isEmpty())Details+=tr("\n원래 권한 백업: %1").arg(Backup["backupPath"].toString());
                if(Backup["rollbackCode"].toInt())Details+=tr("\n원래 권한 복구 실패: Windows 오류 %1").arg(Backup["rollbackCode"].toInt());
            }
            if (Item.error_) {
                const auto& Code = Item.error_->code_;
                if (Code == "git.submodule") Details += tr(" · 서브모듈은 다른 저장소를 가리킵니다.");
                else if (Code == "windows-name-invalid") Details += tr(" · Windows에서 사용할 수 없는 이름입니다.");
                else if (Code == "windows-name-collision") Details += tr(" · Windows에서 같은 이름으로 처리되는 항목이 있습니다.");
                else Details += ": " + hc::ui::ErrorText(*Item.error_);
            }
            if (Item.destinationCommitted_ && !Item.sourceRemoved_) Details += tr(" (목적지 저장됨, 원본 유지)");
        }
        for (const auto& Error : It->second.cleanupErrors_) Details += tr("\n완료 후 확인: %1 %2 %3").arg(hc::ui::ErrorText(Error), QString::fromStdString(Error.userAction_), DisplayPath(Error.nativePath_));
    }
    Details = Details.trimmed();
    if (details_->toPlainText() != Details) details_->setPlainText(Details);
    const auto LineHeight=QFontMetrics(details_->font()).lineSpacing();
    const auto ContentHeight=QFontMetrics(details_->font()).boundingRect(QRect(0,0,std::max(100,details_->viewport()->width()-24),INT_MAX),Qt::TextWordWrap,Details).height()+16;
    details_->setMaximumHeight(std::clamp(ContentHeight,std::max(40,LineHeight+16),std::max(LineHeight+16,std::min(180,LineHeight*8+16))));
    details_->setVisible(ShowRecords && !Details.isEmpty());
    previousPage_->setVisible(ShowRecords && results_.contains(Snapshot.id_));
    nextPage_->setVisible(ShowRecords && results_.contains(Snapshot.id_));
    dialog_->layout()->activate();

}

void FileJobUi::layoutProgressFooter()
{
    if (!progressFooter_ || !footerLeft_ || !footerRight_) return;
    const auto Available = dialog_->width() - 40;
    int LeftWidth = 0;
    for (int Index = 0; Index < footerLeft_->layout()->count(); ++Index) {
        const auto* Item = footerLeft_->layout()->itemAt(Index);
        if (!Item->isEmpty()) LeftWidth += Item->sizeHint().width() + (LeftWidth ? 8 : 0);
    }
    const bool Wrap = LeftWidth + footerRight_->sizeHint().width() + 12 > Available;
    int Row = 0, Column = 0, Rows = 0, Columns = 0;
    progressFooter_->getItemPosition(progressFooter_->indexOf(footerRight_), &Row, &Column, &Rows, &Columns);
    if (Row != (Wrap ? 1 : 0)) {
        progressFooter_->removeWidget(footerRight_);
        progressFooter_->addWidget(footerRight_, Wrap ? 1 : 0, Wrap ? 0 : 1, 1, Wrap ? 2 : 1, Qt::AlignRight);
    }
}

void FileJobUi::fitProgressDialog()
{
    if (auto* Body = dialog_->findChild<QWidget*>("hc.dialog.body")) {
        Body->layout()->invalidate(); Body->layout()->activate();
    }
    auto* Layout = dialog_->layout(); Layout->invalidate(); Layout->activate();
    const auto Height = Layout->hasHeightForWidth() ? Layout->totalHeightForWidth(dialog_->width()) : Layout->totalSizeHint().height();
    dialog_->setMinimumHeight(Layout->totalMinimumSize().height());
    dialog_->resize(dialog_->width(), std::min(Height, dialog_->screen()->availableGeometry().height() - 80));
}

void FileJobUi::updateProgressView(const JobSnapshot& Snapshot)
{
    const auto Kind = Snapshot.metadata_.kind_;
    const auto& Progress = Snapshot.progress_;
    const bool Active = !IsTerminal(Snapshot.state_);
    const bool Delete = deletionJob(Snapshot) || Kind == JobKind::ArchiveDelete;
    const bool Rename = Kind == JobKind::Rename || Kind == JobKind::ArchiveRename || Kind == JobKind::BatchRename
        || Kind == JobKind::RenameUndo || Kind == JobKind::RenameRedo || Kind == JobKind::RenameResume || Kind == JobKind::RenameRestore;
    const bool Create = Kind == JobKind::MakeLink || Kind == JobKind::MakeFile || Kind == JobKind::MakeDirectory || Kind == JobKind::ArchiveMakeDirectory;
    const bool Security = Kind == JobKind::SecurityChange || Kind == JobKind::SecurityRestore;
    const bool ArchiveCreation = Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveSeparate || Kind == JobKind::IsoCreate;
    const auto ActivePhase=ArchiveCreation&&Progress.phase_==JobPhase::PreparingInputs&&Progress.phaseItemsTotal_?tr("입력 파일 준비"):PhaseText(Progress.phase_, Kind);
    auto Operation = OperationText(Kind);
    if (Operation.isEmpty()) Operation = jobs_->currentText().section(QStringLiteral(" · "), 0, 0);
    if (Operation.isEmpty()) Operation = tr("파일 작업");
    const auto Planned = Progress.plannedItems_ ? Progress.plannedItems_ : !Active
        ? std::optional<uint64_t>{Snapshot.completedItems_ + Snapshot.skippedItems_ + Snapshot.failedItems_} : std::optional<uint64_t>{};
    const auto Counts = tr("예정 %1 / 완료 %2 / 건너뜀 %3 / 실패 %4")
        .arg(Planned ? tr("%1개").arg(*Planned) : tr("집계 중"))
        .arg(Snapshot.completedItems_).arg(Snapshot.skippedItems_).arg(Snapshot.failedItems_);
    const bool Git = Active && Kind == JobKind::Copy && StoredPath(Snapshot.metadata_.source_).startsWith("git://");
    if (Git) Operation = tr("커밋 폴더에서 복사하는 중");
    auto Title = Operation + QStringLiteral(" - ") + JobStatusText(Snapshot) + QStringLiteral(" · ") + Counts;
    if (const auto Result = results_.find(Snapshot.id_); Result != results_.end()
        && std::any_of(Result->second.items_.begin(), Result->second.items_.end(), [](const auto& Item) {
            return Item.status_ != ItemOutcome::Status::Completed && Item.destinationCommitted_ && !Item.sourceRemoved_;
        })) Title += tr(" · 복사 완료, 후처리 실패");
    status_->setTextFormat(Git ? Qt::RichText : Qt::PlainText);
    if (Git) {
        QString From = DisplayPath(Snapshot.metadata_.source_);
        if (const auto At = hc::git::ParseLocation(StoredPath(Snapshot.metadata_.source_))) {
            const auto Recent = hc::git::RepositoryRegistry::Shared().Opened(At->repository_, At->commit_);
            From = hc::ui::GitRevision(Recent ? Recent->label_ : QString{}, At->commit_);
            From += At->path_.isEmpty() ? tr(" 전체") : " · " + hc::git::DisplayPath(At->path_);
        }
        const auto Detail = From + " → " + DisplayPath(Snapshot.metadata_.destination_);
        status_->setText("<b>" + Operation.toHtmlEscaped() + "</b><br/><span style='font-size:12px'>" +
            status_->fontMetrics().elidedText(Detail, Qt::ElideMiddle, qMax(460, dialog_->width() - 80)).toHtmlEscaped() + "</span>");
        status_->setToolTip(Detail);
        dialog_->setWindowTitle(Operation);
    } else {
        status_->setToolTip({});
        status_->setText(Title);
        dialog_->setWindowTitle(Title);
    }
    const auto Endpoint = [&](QLabel* PathLabel, const QString& Label,
        const std::string& CurrentPath, const std::string& Root, bool FolderFallback) {
        auto Path = DisplayPath(CurrentPath.empty() ? Root : CurrentPath);
        auto Name = QString::fromStdString(Progress.currentItem_);
        const auto LastSeparator = std::max(Path.lastIndexOf('/'), Path.lastIndexOf('\\'));
        const bool RootIsItem = !Name.isEmpty() && Path.mid(LastSeparator + 1).compare(Name, Qt::CaseInsensitive) == 0;
        if (!CurrentPath.empty() || !FolderFallback || Name.isEmpty() || RootIsItem) {
            const auto Parsed = ParseLocator(CurrentPath.empty() ? Root : CurrentPath);
            if (Parsed.HasValue() && !Parsed.Value().nesting_.empty()) {
                auto Parent = Parsed.Value(); const auto Entry = QString::fromStdString(Parent.nesting_.back().entry_);
                const auto Separator = std::max(Entry.lastIndexOf('/'), Entry.lastIndexOf('\\'));
                Name = Entry.mid(Separator + 1); auto ParentEntry = Separator >= 0 ? Entry.left(Separator) : QString{};
                Parent.nesting_.back().entry_ = ParentEntry.isEmpty() ? "/" : ParentEntry.toStdString();
                Path = DisplayPath(Serialize(Parent));
            } else {
                const auto Separator = std::max(Path.lastIndexOf('/'), Path.lastIndexOf('\\'));
                Name = Path.mid(Separator + 1); Path = Separator >= 0 ? Path.left(Separator + (Separator == 2 ? 1 : 0)) : QString{};
            }
        } else if (Name.contains('/') || Name.contains('\\')) Name = Name.mid(std::max(Name.lastIndexOf('/'), Name.lastIndexOf('\\')) + 1);
        if (Name.isEmpty()) Name = QString::fromStdString(Snapshot.metadata_.label_);
        static_cast<hc::ui::PathRow*>(PathLabel->parentWidget())->SetParts(Path, Name, Label);
    };
    const bool HasSource = !Create && (!Progress.source_.empty() || !Snapshot.metadata_.source_.empty() || !Progress.currentItem_.empty());
    const bool HasDestination = !Delete && !Security && (!Progress.destination_.empty() || !Snapshot.metadata_.destination_.empty());
    sourceBlock_->setVisible(HasSource); destinationBlock_->setVisible(HasDestination);
    const bool RestoreNames = Kind == JobKind::RenameUndo || Kind == JobKind::RenameRestore;
    const bool ResumeNames = Kind == JobKind::RenameResume;
    if (HasSource) Endpoint(sourcePath_, Security ? (Kind == JobKind::SecurityRestore ? tr("복원 경로") : tr("적용 경로"))
        : RestoreNames || ResumeNames ? tr("현재 이름") : Rename ? tr("변경 전") : Delete ? tr("삭제")
        : Kind == JobKind::ArchiveCreate || Kind == JobKind::ArchiveSeparate ? tr("압축") : Git ? tr("원본") : Operation, Progress.source_, Snapshot.metadata_.source_, !Rename && !Security);
    if (HasDestination) Endpoint(destinationPath_, RestoreNames ? tr("복원 이름") : ResumeNames ? tr("최종 이름") : Rename ? tr("변경 후") : Create ? tr("생성 위치") : ArchiveCreation ? tr("생성") : tr("대상"),
        Progress.destination_, Snapshot.metadata_.destination_, !Rename && !Create && Kind != JobKind::ArchiveCreate && Kind != JobKind::ArchiveSeparate && Kind != JobKind::IsoCreate);
    hc::columns::FormatOptions SizeFormat; SizeFormat.size_ = hc::columns::SizeFormat::Adaptive; SizeFormat.precision_ = 2;
    if (const auto It = sizeFormats_.find(Snapshot.id_); It != sizeFormats_.end()) {
        SizeFormat.size_ = hc::columns::SizeFormat(It->second["size"].toInt()); SizeFormat.precision_ = It->second["precision"].toInt(hc::defaults::DefaultValue("columnPresentation/precision").toInt()); SizeFormat.grouping_ = It->second["grouping"].toBool();
    }
    const auto SizeText = [&](uint64_t Bytes) { return hc::columns::Format(hc::columns::CellValue::Ready(quint64(Bytes)), SizeFormat); };
    const auto Mode = ProgressRate(Snapshot);
    const bool Bytes = Mode == RateMode::Bytes;
    const bool CurrentBytes = Bytes && Progress.currentTotal_.has_value();
    const bool Media = Kind == JobKind::MediaConvert;
    const bool Current = Media || ArchiveCreation || (CurrentBytes && Kind != JobKind::ArchiveCreate && Kind != JobKind::IsoCreate);
    auto CurrentPolicy = currentBlock_->sizePolicy(); CurrentPolicy.setRetainSizeWhenHidden(!Create && !Delete && !Security && !Rename); currentBlock_->setSizePolicy(CurrentPolicy);
    currentBlock_->setVisible(Current);
    const auto State = Snapshot.state_ == JobState::Paused || Snapshot.state_ == JobState::WaitingForUser || Snapshot.deferred_
        ? fm::ui::ProgressBar::Paused : Snapshot.state_ == JobState::Failed ? fm::ui::ProgressBar::Error : fm::ui::ProgressBar::Normal;
    const auto SetBar = [&](QProgressBar* Bar, QLabel* Percent, uint64_t Done, std::optional<uint64_t> Total) {
        static_cast<fm::ui::ProgressBar*>(Bar)->setState(State);
        Bar->setFixedHeight(9);
        if (!Total && Active) {
            const bool Suspended = State == fm::ui::ProgressBar::Paused || Snapshot.cancelRequested_;
            Bar->setRange(0, Suspended ? 1000 : 0); Bar->setValue(0); Percent->setText(QStringLiteral("—"));
        } else {
            Bar->setRange(0, 1000);
            const auto Value = Snapshot.state_ == JobState::Completed ? 1000 : Total && *Total ? int(std::min(1000.0, 1000.0 * Done / *Total)) : 0;
            Bar->setValue(Value); Percent->setText(Total || Snapshot.state_ == JobState::Completed ? QString::number(Value / 10) + '%' : QStringLiteral("—"));
        }
        Bar->setFormat({});
    };
    if (Current) {
        const auto CurrentPath=DisplayPath(Progress.currentItem_);
        auto CurrentName=CurrentPath.mid(std::max(CurrentPath.lastIndexOf('/'),CurrentPath.lastIndexOf('\\'))+1);
        if(CurrentName.isEmpty())CurrentName=Progress.phase_==JobPhase::PreparingInputs?tr("목록 확인 중"):tr("확인할 수 없음");
        const auto CurrentTitle=ArchiveCreation?tr("현재 파일 (%1)").arg(CurrentName):tr("현재 파일");
        currentTitle_->setText(currentTitle_->fontMetrics().elidedText(CurrentTitle,Qt::ElideMiddle,std::max(120,dialog_->width()-100)));
        currentTitle_->setToolTip(CurrentPath);currentTitle_->setWordWrap(false);
        currentProgress_->setVisible(CurrentBytes);currentPercent_->setVisible(CurrentBytes);
        if(CurrentBytes)SetBar(currentProgress_, currentPercent_, Progress.currentBytes_, Progress.currentTotal_);
        auto Text=ArchiveCreation?CurrentPath:QString{};
        if(CurrentBytes)Text+=(Text.isEmpty()?QString{}:QStringLiteral("\n"))+tr("%1 / %2").arg(SizeText(Progress.currentBytes_),SizeText(*Progress.currentTotal_));
        if(Progress.activeFiles_>1)Text+=tr(" · 병렬 처리 %1개").arg(Progress.activeFiles_);
        static_cast<hc::qt::ElidedLabel*>(currentMetrics_)->SetLineCount(ArchiveCreation ? 2 : 1);
        static_cast<hc::qt::ElidedLabel*>(currentMetrics_)->SetText(Text);
    }
    const auto Total = Bytes ? Progress.bytesTotal_ : Mode == RateMode::None ? std::optional<uint64_t>{} : Progress.plannedItems_;
    const auto DiscoveredTotal = DiscoveredTransferTotal(Snapshot, Mode);
    const auto Done = Bytes ? Progress.bytesDone_ : ProcessedItems(Snapshot);
    if (Media) {
        const auto Fraction=JobFraction(Snapshot);
        if (Fraction) SetBar(progress_,overallPercent_,uint64_t(*Fraction*10000),10000);
        else SetBar(progress_,overallPercent_,0,{});
        SetBar(currentProgress_,currentPercent_,Progress.phaseItemsDone_.value_or(0),Progress.phaseItemsTotal_);
        currentProgress_->show(); currentPercent_->show();
        currentTitle_->setText(tr("현재 출력 · %1").arg(DisplayPath(Progress.destination_).section(QRegularExpression("[/\\\\\\\\]"),-1)));
        static_cast<hc::qt::ElidedLabel*>(currentMetrics_)->SetText(Progress.phaseItemsTotal_ ?
            tr("%1 / %2").arg(DurationText(Progress.phaseItemsDone_.value_or(0)/1000000),DurationText(*Progress.phaseItemsTotal_/1000000)) : ActivePhase);
    } else if (ArchiveCreation && Progress.phaseItemsTotal_ && (!Bytes || (Total && !*Total)))
        SetBar(progress_, overallPercent_, Progress.phaseItemsDone_.value_or(0), Progress.phaseItemsTotal_);
    else if (const auto Fraction = Active && (Progress.workTotal_ || Progress.phase_ == JobPhase::RestoringNames || IsArchiveChange(Kind))
        ? JobFraction(Snapshot) : std::optional<double>{}) SetBar(progress_, overallPercent_, uint64_t(*Fraction * 10000), 10000);
    else SetBar(progress_, overallPercent_, Done, Total ? Total : DiscoveredTotal);
    const bool PhaseTotal = ArchiveCreation || (!Media && Mode == RateMode::None && !Total && !(IsArchiveChange(Kind) && !Active));
    overallTitle_->setText(PhaseTotal ? tr("현재 단계 · %1").arg(ActivePhase.isEmpty() ? JobStatusText(Snapshot) : ActivePhase)
        : DiscoveredTotal ? tr("전체 진행 (확인한 항목 기준)") : tr("전체 진행"));
    if (Git) overallTitle_->setText(JobStatusText(Snapshot) + " · " + Counts);
    QString Overall;
    if (Bytes && Progress.workTotal_ && Active)
        // The bar covers all stages; the text names the one which is running.
        Overall = Total.value_or(0) ? ActivePhase + ' ' + AmountText(Done, *Total) : ActivePhase + tr(" 중입니다.");
    else if (Bytes) Overall = Total ? tr("처리량 %1 / %2").arg(SizeText(Done), SizeText(*Total))
        : (Kind == JobKind::Move || Kind == JobKind::Copy) ? tr("처리량 %1").arg(SizeText(Done))
        : tr("처리량 %1 · 전체 크기 집계 중").arg(SizeText(Done));
    else if (Total) Overall = tr("처리 항목 %1 / %2개").arg(Done).arg(*Total);
    else Overall = PhaseText(Progress.phase_, Kind).isEmpty() ? tr("전체 집계 중") : PhaseText(Progress.phase_, Kind) + tr(" 중입니다.");
    if (ArchiveCreation && Progress.phase_ == JobPhase::RemovingSource) {
        Overall = tr("생성 완료 %1개 · 원본 삭제 %2 / %3개").arg(Progress.outputCount_.value_or(0))
            .arg(Progress.phaseItemsDone_.value_or(0)).arg(Progress.phaseItemsTotal_.value_or(0));
    } else if (ArchiveCreation) {
        Overall = tr("생성 완료 %1 / %2개").arg(Snapshot.completedItems_).arg(Progress.outputCount_.value_or(0));
        if (Progress.outputIndex_ && Progress.outputCount_ && *Progress.outputCount_ > 1 && *Progress.outputIndex_ < *Progress.outputCount_)
            Overall += tr(" · 압축 파일 %1 / %2개").arg(*Progress.outputIndex_ + 1).arg(*Progress.outputCount_);
        if (Progress.phaseItemsTotal_) Overall += tr(" · 입력 항목 %1 / %2개").arg(Progress.phaseItemsDone_.value_or(0)).arg(*Progress.phaseItemsTotal_);
        if (Bytes && Progress.bytesTotal_) Overall += tr(" · %1 / %2").arg(SizeText(Progress.bytesDone_), SizeText(*Progress.bytesTotal_));
        if (Snapshot.skippedItems_) Overall += tr(" · 건너뜀 %1개").arg(Snapshot.skippedItems_);
    }
    if (Media) Overall=tr("출력 %1 / %2개").arg(ProcessedItems(Snapshot)).arg(Progress.plannedItems_.value_or(0));
    if(Media && !Progress.mediaEncoding_.empty())Overall+=" · "+QString::fromStdString(Progress.mediaEncoding_);
    if(Media && Progress.mediaSpeed_>0)Overall+=tr(" · %1배").arg(Progress.mediaSpeed_,0,'f',1);
    if (const auto It = companionCounts_.find(Snapshot.id_); It != companionCounts_.end())
        Overall += tr(" · 딸린 파일 %1개 포함").arg(It->second);
    if (Delete && Progress.deletedFiles_) Overall += tr(" · 삭제한 파일 %1개").arg(*Progress.deletedFiles_);
    if ((Kind == JobKind::Copy || Kind == JobKind::Move) && Progress.discoveredItems_ && Progress.discoveredBytes_ && !Total)
        Overall += tr(" · 지금까지 확인한 항목 %1개 (%2)").arg(*Progress.discoveredItems_).arg(SizeText(*Progress.discoveredBytes_));
    if (Delete && Progress.discoveredItems_ && !Progress.plannedItems_)
        Overall += Progress.discoveredBytes_ ? tr(" · 확인한 항목 %1개 (%2) · 전체 집계 중").arg(*Progress.discoveredItems_).arg(SizeText(*Progress.discoveredBytes_))
            : tr(" · 확인한 항목 %1개 · 전체 집계 중").arg(*Progress.discoveredItems_);
    static_cast<hc::qt::ElidedLabel*>(overallMetrics_)->SetText(Overall);
    const auto Rate = measuredRate(Snapshot);
    auto Remaining = RemainingTime(Snapshot, Rate);
    if (Remaining.isEmpty()) Remaining = QStringLiteral("—");
    const auto Now = IsTerminal(Snapshot.state_) ? Snapshot.updated_ : std::chrono::steady_clock::now();
    const auto Elapsed = Snapshot.submitted_ == std::chrono::steady_clock::time_point{} ? 0LL : std::chrono::duration_cast<std::chrono::seconds>(Now - Snapshot.submitted_).count();
    const auto RateText = ArchiveCreation&&Snapshot.state_==JobState::Paused?tr("일시 중지"):Bytes ? fm::ui::TransferGraph::formatRate(Rate) : QLocale().toString(Rate, 'f', 1) + (Mode == RateMode::Files ? tr(" 파일/초") : tr(" 항목/초"));
    metrics_->setText((Mode == RateMode::None ? QString{} : tr("속도 %1   ").arg(RateText))
        + (ArchiveCreation ? tr("현재 단계 남은 시간 %1   경과 %2") : tr("남은 시간 %1   경과 %2")).arg(Remaining, DurationText(Elapsed)));
    // Counter digits and rate units change continuously; only available width
    // and the operation determine the row layout.
    const bool WrapMetrics = Kind == JobKind::Copy || BaseKind(Kind) == JobKind::Move || dialog_->width() < qMax(760, metrics_->fontMetrics().height() * 44);
    metrics_->setToolTip(metrics_->text());
    metricsLayout_->setDirection(WrapMetrics ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    metricsLayout_->setStretch(1, WrapMetrics ? 0 : 1);
    metrics_->setAlignment((WrapMetrics ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
    const bool HasGraph = ArchiveCreation || BaseKind(Kind) == JobKind::Move || Mode != RateMode::None;
    graphToggle_->setVisible(HasGraph);
    graphToggle_->setText(detailed_ ? tr("그래프 숨김(&D)") : tr("그래프 표시(&D)"));
    graph_->setVisible(detailed_ && HasGraph);
    if (HasGraph) updateGraph(Snapshot);
    layoutProgressFooter();
    const auto Shape = QString::number(HasSource) + QString::number(HasDestination) + QString::number(Current)
        + QString::number(detailed_ && HasGraph);
    if (dialog_->property("hc.jobs.presentationShape").toString() != Shape) {
        dialog_->setProperty("hc.jobs.presentationShape", Shape);
        if (dialog_->isVisible() && BaseKind(Kind) != JobKind::Move) QTimer::singleShot(0, this, [this] { fitProgressDialog(); });
    }
}

void FileJobUi::recordSamples(const std::vector<JobSnapshot>& Snapshots)
{
    for (const auto& Snapshot : Snapshots) {
        if (Snapshot.submitted_ == std::chrono::steady_clock::time_point{}) continue;
        auto& History = samples_[Snapshot.id_];
        const auto Now = IsTerminal(Snapshot.state_) ? Snapshot.updated_ : std::chrono::steady_clock::now();
        const auto Elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Now - Snapshot.submitted_).count();
        const auto Mode = int(ProgressRate(Snapshot));
        const auto Value = RateValue(Snapshot);
        const bool Creation = Snapshot.metadata_.kind_ == JobKind::ArchiveCreate || Snapshot.metadata_.kind_ == JobKind::ArchiveSeparate || Snapshot.metadata_.kind_ == JobKind::IsoCreate;
        const auto Phase = Creation ? Snapshot.progress_.phase_ : JobPhase::None;
        if (sampleKinds_[Snapshot.id_] != Mode || samplePhases_[Snapshot.id_] != Phase
            || (!History.empty() && Value < uint64_t(History.back().bytes_))) {
            History.clear(); sampleKinds_[Snapshot.id_] = Mode; samplePhases_[Snapshot.id_] = Phase;
            if (graphId_ == Snapshot.id_) graphId_.clear();
        }
        if (!History.empty() && (Elapsed <= History.back().elapsed_ || (!IsTerminal(Snapshot.state_) && Elapsed - History.back().elapsed_ < 500))) continue;
        History.push_back({Elapsed, static_cast<qint64>(std::min<uint64_t>(Value, INT64_MAX)),
            Snapshot.state_ == JobState::Paused || Snapshot.state_ == JobState::WaitingForUser || Snapshot.deferred_});
        // A bounded recent history avoids UI memory growing with long-running jobs.
        if (History.size() > 600) History.erase(History.begin());
    }
}
void FileJobUi::updateGraph(const JobSnapshot& Snapshot)
{
    const auto Mode = ProgressRate(Snapshot);
    graph_->setUnit(Mode == RateMode::Bytes || Mode == RateMode::None ? fm::ui::TransferGraph::Bytes : fm::ui::TransferGraph::Count);
    graph_->setCountSuffix(Mode == RateMode::Files ? tr(" 파일/초") : tr(" 항목/초"));
    graph_->setTitle(Mode == RateMode::None ? tr("처리 속도 · 측정 대기") : Mode == RateMode::Bytes ? tr("처리 속도 · 실제 관측값") : Mode == RateMode::Files ? tr("처리 속도 · 파일 수") : tr("처리 속도 · 항목 수"));
    const auto Count = Mode == RateMode::Files ? (Snapshot.progress_.plannedItems_ ? Snapshot.progress_.discoveredFiles_.value_or(0) : 0)
        : Mode == RateMode::Items ? Snapshot.progress_.plannedItems_.value_or(0)
        : Snapshot.progress_.workTotal_ ? *Snapshot.progress_.workTotal_ : Snapshot.progress_.bytesTotal_.value_or(0);
    const auto Total = static_cast<qint64>(std::min<uint64_t>(Count, INT64_MAX));
    if (graphId_ != Snapshot.id_ || graphTotal_ != Total) {
        graphId_ = Snapshot.id_; graphTotal_ = Total; graphElapsed_ = -1; graph_->start(Total);
    }
    if (const auto It = samples_.find(Snapshot.id_); It != samples_.end())
        for (const auto& Sample : It->second) if (Sample.elapsed_ > graphElapsed_) {
            graph_->setPaused(Sample.paused_); graph_->addSample(Sample.bytes_, Sample.elapsed_); graphElapsed_ = Sample.elapsed_;
        }
    graph_->setPaused(Snapshot.state_ == JobState::Paused || Snapshot.state_ == JobState::WaitingForUser || Snapshot.deferred_);
}
void FileJobUi::updateManager()
{
    QSignalBlocker Block(jobList_);
    std::map<std::string, JobSnapshot> Snapshots;
    for (const auto& [Id, Result] : results_) Snapshots[Id] = Result.snapshot_;
    for (const auto& Snapshot : scheduler_.Snapshots()) Snapshots[Snapshot.id_] = Snapshot;
    std::vector<JobSnapshot> Queue;
    for (const auto& [Id, Snapshot] : Snapshots) if (acceptsControl(Snapshot, JobControl::Start)) Queue.push_back(Snapshot);
    std::sort(Queue.begin(), Queue.end(), [](const auto& A, const auto& B) { return A.queueOrder_ < B.queueOrder_; });
    const auto Needle = search_->text().trimmed();
    const auto Filter = filter_->currentIndex();
    managerLists_->setCurrentIndex(Filter == DeferredTab && Needle.isEmpty() ? 1 : 0);
    search_->setToolTip(Filter == DeferredTab ? tr("검색어를 지우면 전체 대기열의 순서를 바꿀 수 있습니다.") : QString{});
    queueHint_->setText(tr("손잡이를 끌거나 Ctrl+↑ / Ctrl+↓로 이동"));
    {
        const QSignalBlocker QueueBlock(queueList_);
        bool Changed = size_t(queueList_->count()) != Queue.size();
        for (int Row = 0; !Changed && Row < queueList_->count(); ++Row)
            Changed = queueList_->item(Row)->data(Qt::UserRole).toString().toStdString() != Queue[Row].id_;
        if (Changed) {
            queueList_->clear();
            for (const auto& Job : Queue)
                (new QListWidgetItem(queueList_))->setData(Qt::UserRole, QString::fromStdString(Job.id_));
        }
        int Selected = -1;
        for (int Row = 0; Row < queueList_->count(); ++Row) {
            const auto& Job = Queue[Row];
            auto* Item = queueList_->item(Row);
            Item->setText(tr("%1.   %2").arg(Row + 1).arg(QString::fromStdString(Job.metadata_.label_)));
            Item->setToolTip(DisplayPath(Job.metadata_.source_) + QStringLiteral(" → ") + DisplayPath(Job.metadata_.destination_));
            if (Job.id_ == selectedId()) Selected = Row;
        }
        if (queueList_->currentRow() != Selected) queueList_->setCurrentRow(Selected);
    }
    std::map<std::string, size_t> Positions;
    for (size_t Index = 0; Index < Queue.size(); ++Index) Positions[Queue[Index].id_] = Index + 1;
    const JobSnapshot* SilentTransfer = nullptr;
    QStringList Unknown;
    int Active = 0, Waiting = 0, History = 0, Delayed = 0; double TotalRate = 0, DeleteRate = 0, DeleteItemRate = 0;
    for (int Row = jobList_->topLevelItemCount() - 1; Row >= 0; --Row)
        if (jobs_->findData(jobList_->topLevelItem(Row)->data(0, Qt::UserRole)) < 0) delete jobList_->takeTopLevelItem(Row);
    std::map<QString, QTreeWidgetItem*> Rows;
    for (int I = 0; I < jobList_->topLevelItemCount(); ++I) Rows[jobList_->topLevelItem(I)->data(0, Qt::UserRole).toString()] = jobList_->topLevelItem(I);
    const QLocale Locale;
    hc::columns::FormatOptions SizeFormat;
    SizeFormat.size_ = hc::columns::SizeFormat::Adaptive;
    const auto SizeText = [&](uint64_t Bytes) {
        if (!managerAutoSize_ || Bytes < 1024) return tr("%1 B").arg(Locale.toString(qulonglong(Bytes)));
        return hc::columns::Format(hc::columns::CellValue::Ready(quint64(Bytes)), SizeFormat);
    };
    for (int Row = 0; Row < jobs_->count(); ++Row) {
        const auto Id = jobs_->itemData(Row).toString();
        const auto Found = Snapshots.find(Id.toStdString()); if (Found == Snapshots.end()) continue;
        const auto& Snapshot = Found->second;
        const bool Terminal = IsTerminal(Snapshot.state_);
        const auto Mode = ProgressRate(Snapshot);
        if (Mode == RateMode::Files) DeleteRate += measuredRate(Snapshot);
        else if (Mode == RateMode::Items) DeleteItemRate += measuredRate(Snapshot);
        else if (Mode == RateMode::Bytes) TotalRate += measuredRate(Snapshot);
        Active += !Terminal; Waiting += !Terminal && !Snapshot.cancelRequested_ && Snapshot.state_ == JobState::WaitingForUser;
        History += Terminal;
        QTreeWidgetItem* Item = Rows.contains(Id) ? Rows.at(Id) : nullptr;
        if (!Item) { Item = new QTreeWidgetItem(jobList_); Item->setData(0, Qt::UserRole, Id); }
        Item->setText(0, (Positions.contains(Snapshot.id_) ? tr("대기 #%1 · ").arg(Positions.at(Snapshot.id_)) : QString{}) + jobs_->itemText(Row));
        Item->setData(0, Qt::UserRole + 2, QVariant::fromValue<qulonglong>(Snapshot.queueOrder_));
        const auto Status = JobStatusText(Snapshot);
        Item->setText(1, Status);
        const auto& Theme = fm::style::themeColorsFor(jobList_);
        using Token = fm::style::Token;
        Item->setForeground(1, Snapshot.wait_.reason_ != JobWaitReason::None || Snapshot.state_ == JobState::WaitingForUser
            ? QBrush(Theme[Token::Warn]) : Snapshot.state_ == JobState::Running ? QBrush(Theme[Token::AccentFg]) : QBrush{});
        Item->setToolTip(1, Terminal ? Status : Status + (Snapshot.foreground_ ? tr(" · 전경") : tr(" · 백그라운드")));
        bool Stalled = false;
        if (Snapshot.state_ == JobState::Running && !Snapshot.pauseRequested_ && samples_.contains(Snapshot.id_)) {
            const auto& History = samples_.at(Snapshot.id_);
            if (!History.empty()) {
                auto Unchanged = History.end() - 1;
                while (Unchanged != History.begin() && (Unchanged - 1)->bytes_ == History.back().bytes_ && !(Unchanged - 1)->paused_) --Unchanged;
                Stalled = History.back().elapsed_ - Unchanged->elapsed_ >= 10000;
            }
        }
        if (Snapshot.progress_.noTransferProgress_) {
            Stalled = false;
            if (!Terminal && !Snapshot.cancelRequested_ && (!SilentTransfer || Snapshot.id_ == selectedId()))
                SilentTransfer = &Snapshot;
        }
        Delayed += Stalled; if (Stalled) Item->setText(1, Item->text(1) + tr(" · 지연"));
        const bool Delete = deletionJob(Snapshot);
        const auto& Progress = Snapshot.progress_;
        QString Amount;
        if (Delete)
            Amount = (Progress.deletedFiles_ ? tr("삭제한 파일 %1개") : tr("삭제한 항목 %1개")).arg(Progress.deletedFiles_.value_or(Snapshot.completedItems_));
        else if (Mode == RateMode::Bytes || Progress.bytesDone_ > 0 || Progress.bytesTotal_)
            Amount = tr("%1 / %2").arg(SizeText(Progress.bytesDone_), Progress.bytesTotal_ ? SizeText(*Progress.bytesTotal_) : tr("미상"));
        else if (Progress.plannedItems_)
            Amount = tr("%1 / %2개").arg(ProcessedItems(Snapshot)).arg(*Progress.plannedItems_);
        else
            Amount = tr("%1개 / 미상").arg(ProcessedItems(Snapshot));
        const auto Fraction = JobFraction(Snapshot);
        const auto Percent = Fraction ? tr("%1%").arg(*Fraction == 1.0 ? 100L : std::min(99L, std::lround(100 * *Fraction))) : QStringLiteral("—");
        const auto ProgressText = Progress.noTransferProgress_ ? tr("%1분째 전송").arg(std::max<qint64>(10,
            std::chrono::duration_cast<std::chrono::minutes>(std::chrono::steady_clock::now() - Snapshot.submitted_).count()))
            : tr("%1 · %2").arg(Amount, Percent);
        Item->setText(2, ProgressText);
        using Delegate = fm::ui::JobDelegate;
        const auto Tone = Snapshot.state_ == JobState::Failed ? Token::Danger
            : Snapshot.state_ == JobState::WaitingForUser || Snapshot.wait_.reason_ != JobWaitReason::None || Stalled || Progress.noTransferProgress_ ? Token::Warn
            : Snapshot.state_ == JobState::Running || Snapshot.state_ == JobState::Completed ? Token::Ok : Token::Fg3;
        const JobEndpoints Paths(Snapshot.metadata_);
        const bool Lost = Unseen(Snapshot);
        if (Lost && !Unknown.contains(Paths.runs_)) Unknown.append(Paths.runs_);
        Item->setData(0, Delegate::Detail, Paths.note_);
        Item->setData(1, Delegate::Tone, int(Lost ? Token::Fg3 : Tone));
        Item->setData(1, Delegate::Hollow, Lost);
        if (Lost) Item->setToolTip(1, UnseenText(Snapshot));
        Item->setData(2, Delegate::Percentage, Fraction && !Progress.noTransferProgress_ ? QVariant(*Fraction) : QVariant{});
        Item->setData(2, Delegate::Caption, Percent);
        Item->setData(2, Delegate::Bar, int(Lost ? Token::Warn : Tone == Token::Ok ? Token::Accent : Tone));
        Item->setToolTip(2, ProgressText);
        const auto Rate = Progress.noTransferProgress_ ? tr("알 수 없음") :
            Mode == RateMode::Bytes ? fm::ui::TransferGraph::formatRate(measuredRate(Snapshot))
            : Mode == RateMode::None ? QStringLiteral("—") : QLocale().toString(measuredRate(Snapshot), 'f', 1) + (Mode == RateMode::Files ? tr(" 파일/초") : tr(" 항목/초"));
        Item->setText(3, (Snapshot.state_ == JobState::Running || Snapshot.state_ == JobState::Committing || (Delete && Snapshot.state_ == JobState::Preparing)) && !Snapshot.pauseRequested_ ? Rate : QStringLiteral("—"));
        if (Lost) Item->setText(3, tr("마지막 값"));
        else if (Snapshot.state_ == JobState::WaitingForUser) Item->setText(3, {});
        Item->setText(4, QString::fromStdString(Snapshot.progress_.currentItem_));
        const auto Endpoint = endpoints_.contains(Snapshot.id_) ? endpoints_.at(Snapshot.id_) : QString{};
        Item->setToolTip(0, jobs_->itemText(Row) + "\n" + Endpoint + "\n" + Id + "\n" + (Snapshot.submittedUtcMs_ ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(Snapshot.submittedUtcMs_), QLocale::ShortFormat) : tr("이전 버전: 접수 시각 미상")));
        const bool Match = (Filter == IncompleteTab && !Terminal) || (Filter == DeferredTab && acceptsControl(Snapshot, JobControl::Start))
            || (Filter == ResponseTab && !Snapshot.cancelRequested_ && Snapshot.state_ == JobState::WaitingForUser) || (Filter == HistoryTab && Terminal);
        Item->setHidden(!Match || !(Item->text(0) + Item->text(4) + Endpoint + DisplayPath(Snapshot.metadata_.source_)
            + DisplayPath(Snapshot.metadata_.destination_)).contains(Needle, Qt::CaseInsensitive));
        if (Id.toStdString() == selectedId()) jobList_->setCurrentItem(Item);
    }
    if (auto* Note = manager_->findChild<QLabel*>("hc.jobs.peerNote")) {
        Note->setText(tr("%1의 작업은 연결이 끊긴 뒤에도 실행 중일 수 있습니다. 다시 연결하면 상태를 가져옵니다.").arg(Unknown.join(", ")));
        Note->setVisible(!Unknown.isEmpty());
    }
    // 끊긴 PC의 안내가 속도 합계의 자리를 쓴다. 늦어지는 전송이 있으면 둘 다 보인다.
    summary_->setVisible(Unknown.isEmpty() || Delayed);
    auto* Alert = manager_->findChild<fm::ui::Card*>("hc.jobs.silentTransfer");
    if (SilentTransfer) {
        auto* Message = static_cast<hc::qt::ElidedLabel*>(Alert->findChild<QLabel*>("hc.jobs.silentMessage"));
        Alert->findChild<QLabel*>("hc.jobs.silentDot")->setPixmap(fm::ui::statusDot(Alert, fm::style::Token::Warn, false, 16));
        Message->SetText(tr("%1의 진행 알림이 10분 넘게 없습니다")
            .arg(QString::fromStdString(SilentTransfer->progress_.currentItem_)));
        auto* StopTransfer = Alert->findChild<QPushButton*>("hc.jobs.stopTransfer");
        StopTransfer->setProperty("jobId", QString::fromStdString(SilentTransfer->id_));
        StopTransfer->setEnabled(acceptsControl(*SilentTransfer, JobControl::Cancel));
    }
    Alert->setVisible(SilentTransfer != nullptr);
    summary_->setToolTip(tr("속도는 최근 2초의 실제 처리량입니다. 삭제는 파일 수, 복사·이동은 바이트로 집계합니다. 10초 이상 변화가 없으면 지연으로 표시하며, 실패를 뜻하지 않습니다. 그래프는 최근 600개 표본을 보관합니다."));
    auto Rates = fm::ui::TransferGraph::formatRate(TotalRate);
    if (DeleteRate > 0) Rates += tr(" · 삭제 %1 파일/초").arg(QLocale().toString(DeleteRate, 'f', 1));
    if (DeleteItemRate > 0) Rates += tr(" · 항목 %1개/초").arg(QLocale().toString(DeleteItemRate, 'f', 1));
    static_cast<hc::qt::ElidedLabel*>(summary_)->SetText(Delayed ? tr("%1 · 지연 %2").arg(Rates).arg(Delayed) : Rates);
    backgroundUsage_->setText(tr("백그라운드 실행 %1 /").arg(scheduler_.BackgroundJobsInUse()));
    filter_->setTabText(IncompleteTab, tr("미완료 %1").arg(Active));
    filter_->setTabText(DeferredTab, tr("시작 전 %1").arg(Queue.size()));
    filter_->setTabText(ResponseTab, tr("응답 필요 %1").arg(Waiting));
    filter_->setTabText(HistoryTab, tr("이력 %1").arg(History));
    std::map<QTreeWidgetItem*, bool> Hidden;
    for (int Index = 0; Index < jobList_->topLevelItemCount(); ++Index) Hidden[jobList_->topLevelItem(Index)] = jobList_->topLevelItem(Index)->isHidden();
    std::vector<QTreeWidgetItem*> Ordered;
    while (jobList_->topLevelItemCount()) Ordered.push_back(jobList_->takeTopLevelItem(0));
    std::stable_sort(Ordered.begin(), Ordered.end(), [](auto* A, auto* B) { return A->data(0, Qt::UserRole + 2).toULongLong() < B->data(0, Qt::UserRole + 2).toULongLong(); });
    for (auto* Item : Ordered) { jobList_->addTopLevelItem(Item); Item->setHidden(Hidden.at(Item)); }
    for (auto* Item : Ordered) if (Item->data(0, Qt::UserRole).toString().toStdString() == selectedId()) jobList_->setCurrentItem(Item);
    std::map<JobControl, int> Eligible;
    for (const auto& [Id, Snapshot] : Snapshots) {
        for (const auto Control : {JobControl::Start, JobControl::Pause, JobControl::Resume, JobControl::Cancel}) Eligible[Control] += acceptsControl(Snapshot, Control);
    }
    startQueue_->setEnabled(Eligible[JobControl::Start] > 0);
    startQueue_->setVisible(startQueue_->isEnabled());
    startQueue_->setToolTip(Queue.empty() ? tr("시작 전 작업이 없습니다.") : tr("시작 전 작업 %1개를 실행합니다.").arg(Queue.size()));
    for (const auto Control : {JobControl::Pause, JobControl::Resume, JobControl::Cancel})
        manager_->findChild<QAction*>("hc.jobs.all." + QString::number(static_cast<int>(Control)))->setEnabled(Eligible[Control] > 0);
    clearHistory_->setEnabled(!clearingHistory_ && preparingRetry_.empty() && !results_.empty());
    for (auto& [Window, Ui] : windows_) if (auto* indicator_ = Ui.indicator_.data()) {
        indicatorText_ = tr("파일 작업 %1 · 응답 필요 %2").arg(Active).arg(Waiting);
        indicatorShort_ = QStringLiteral("%1 · %2").arg(Active).arg(Waiting);
        indicator_->setText(Ui.compact_ ? indicatorShort_ : indicatorText_);
        indicator_->setToolTip(Ui.compact_ ? indicatorText_ : QString{});
        indicator_->setAccessibleName(indicatorText_);
    }
    const auto Current = Snapshots.find(selectedId());
    updateManagerSelection(Current == Snapshots.end() ? nullptr : &Current->second);
}

void FileJobUi::SetIndicatorCompact(bool On, QWidget* Window)
{
    const auto It = windows_.find(Window ? Window : main_.data());
    if (It == windows_.end()) return;
    auto& Ui = It->second;
    auto* indicator_ = Ui.indicator_.data();
    if (!indicator_ || std::exchange(Ui.compact_, On) == On) return;
    static_cast<fm::ui::Button*>(indicator_)->setGlyph(On ? fm::ui::glyph::Clock : fm::ui::glyph::None);
    // 그림 없음으로 바꾸어도 단추는 앞서 그린 그림을 지우지 않는다.
    if (!On) indicator_->setIcon({});
    indicator_->setText(On ? indicatorShort_ : indicatorText_);
    indicator_->setToolTip(On ? indicatorText_ : QString{});
}

int FileJobUi::IndicatorWidth(bool Compact, QWidget* Window) const
{
    const auto It = windows_.find(Window ? Window : main_.data());
    if (It == windows_.end()) return 0;
    auto* indicator_ = It->second.indicator_.data();
    if (!indicator_) return 0;
    QStyleOptionButton Option;
    Option.initFrom(indicator_);
    Option.text = Compact ? indicatorShort_ : indicatorText_.isEmpty() ? indicator_->text() : indicatorText_;
    Option.iconSize = indicator_->iconSize();
    // QPushButton::sizeHint 와 같은 셈이다. 그림과 글자 사이에 4를 둔다.
    auto Size = indicator_->fontMetrics().size(Qt::TextShowMnemonic, Option.text);
    if (Compact) {
        Option.icon = fm::style::glyphIcon(fm::style::Glyph::Clock, fm::style::themeColorsFor(indicator_)[fm::style::Token::Fg], Option.iconSize.width());
        Size = {Size.width() + Option.iconSize.width() + 4, qMax(Size.height(), Option.iconSize.height())};
    }
    return indicator_->style()->sizeFromContents(QStyle::CT_PushButton, &Option, Size, indicator_).width();
}

void FileJobUi::loadResultPage(const std::string& Id)
{
    const auto Found = results_.find(Id);
    if (Found == results_.end() || !Found->second.outcomes_) return;
    auto Store = Found->second.outcomes_;
    if (resultPageId_ == Id && loadedOffset_ == resultOffset_) {
        previousPage_->setEnabled(!pageLoading_ && resultOffset_ > 0);
        nextPage_->setEnabled(!pageLoading_ && resultOffset_ + resultPage_.size() < Store->Count()); return;
    }
    resultPageId_ = Id; loadedOffset_ = resultOffset_; resultPage_.clear(); pageLoading_ = true;
    const auto Generation = ++pageGeneration_; const auto Offset = resultOffset_;
    auto* Watcher = new QFutureWatcher<Result<ItemOutcomePage>>(this);
    connect(Watcher, &QFutureWatcher<Result<ItemOutcomePage>>::finished, this, [this, Watcher, Generation] {
        auto Page = Watcher->result(); Watcher->deleteLater(); if (Generation != pageGeneration_) return;
        pageLoading_ = false;
        if (Page.HasValue()) resultPage_ = std::move(Page.Value().items_);
        else resultPage_.push_back({"", ItemOutcome::Status::Failed, Page.Failure()});
        updateSelection();
    });
    Watcher->setFuture(QtConcurrent::run([Store, Offset] { return Store->Read(Offset, 200); }));
}

void FileJobUi::updateRemoteJobs(const std::vector<JobSnapshot>& Snapshots)
{
    auto& Links = hc::remote::panel::Sessions::Shared();
    QMap<QString, int> Counts;
    for (const auto& Snapshot : Snapshots) {
        if (IsTerminal(Snapshot.state_)) { linkRetries_.erase(Snapshot.id_); continue; }
        // 이미 그 PC에서 실행 중인 작업은 연결을 기다리지 않는다.
        if (Snapshot.external_ && peers_->Continues(Snapshot.id_)) continue;
        const auto Keys = RemoteKeys(Snapshot);
        for (const auto& Key : Keys) ++Counts[Key];
        if (Keys.isEmpty() || !Disconnected(Snapshot)) continue;
        // 같은 물음은 한 번만 확인한다. 그 사이 진행이 있었으면 다시 이어 갈 기회를 처음부터 센다.
        auto& Retry = linkRetries_[Snapshot.id_];
        if (Retry.request_ == Snapshot.interaction_->id_) continue;
        Retry.request_ = Snapshot.interaction_->id_;
        if (Snapshot.progress_.bytesDone_ > Retry.bytes_) Retry.count_ = 0;
        Retry.bytes_ = Snapshot.progress_.bytesDone_;
        for (const auto& Key : Keys) Links.Lost(Key);
    }
    Links.SetJobs(Counts);
}

bool FileJobUi::awaitsLink(const JobSnapshot& Snapshot) const
{
    // 중개자가 다시 연결하는 동안에는 묻지 않는다. 이어서 되지 않을 때만 사용자에게 묻는다.
    if (!Disconnected(Snapshot)) return false;
    const auto Retry = linkRetries_.find(Snapshot.id_);
    if (Retry != linkRetries_.end() && Retry->second.count_ >= 3) return false;
    using State = hc::remote::panel::State;
    const auto& Links = hc::remote::panel::Sessions::Shared();
    return std::ranges::any_of(RemoteKeys(Snapshot), [&](const QString& Key) {
        const auto Now = Links.Status(Key);
        return Now != State::Failed && Now != State::Offline;
    });
}

void FileJobUi::resumeRemoteJobs(const QString& Key)
{
    auto& Links = hc::remote::panel::Sessions::Shared();
    if (closing_ || Links.Status(Key) != hc::remote::panel::State::Ready) return;
    for (const auto& Snapshot : scheduler_.Snapshots()) {
        if (!pending_.contains(Snapshot.id_) || Snapshot.cancelRequested_ || Snapshot.state_ != JobState::WaitingForUser
            || !Disconnected(Snapshot)) continue;
        const auto Keys = RemoteKeys(Snapshot);
        auto& Retry = linkRetries_[Snapshot.id_];
        if (!Keys.contains(Key) || Retry.count_ >= 3 || !std::ranges::all_of(Keys, [&](const QString& Id) {
                return Links.Status(Id) == hc::remote::panel::State::Ready; })) continue;
        ++Retry.count_;
        service_->Reply(Snapshot.id_, {Snapshot.interaction_->id_, InteractionChoice::Retry, {}});
    }
}

const FileJobUi::Place* FileJobUi::JobPlace(const std::string& Id) const
{
    const auto It = places_.find(Id);
    return It == places_.end() ? nullptr : &It->second;
}

QWidget* FileJobUi::ParentFor(const std::string& Id) const
{
    if (notificationWindow_) if (auto* Window = notificationWindow_(Id)) return Window;
    return main_;
}

void FileJobUi::updateInteractions(const std::vector<JobSnapshot>& Snapshots)
{
    if (passwordDialogOpen_) return;
    if (interaction_) {
        if (!closing_ && std::ranges::any_of(Snapshots, [this](const auto& Snapshot) { return interaction_->Matches(Snapshot); })) return;
        interaction_->Dismiss(); interaction_.clear();
    }
    if (closing_) return;

    // Conversion has a separate prompt on its dedicated progress page.
    const JobSnapshot* Next = nullptr;
    for (const auto& Snapshot : Snapshots) {
        if (!pending_.contains(Snapshot.id_) || Snapshot.state_ != JobState::WaitingForUser || !Snapshot.interaction_
            || Snapshot.cancelRequested_ || Snapshot.metadata_.kind_ == JobKind::MediaConvert || awaitsLink(Snapshot)) continue;
        auto* Window = ParentFor(Snapshot.id_);
        if (!Window || !Window->isVisible() || Window->isMinimized()) continue;
        if (auto* Active = QApplication::activeWindow(); Active && Active != Window && Active != HostOf(Snapshot.id_)
            && Active != dialog_ && Active != manager_ && QGuiApplication::applicationState() == Qt::ApplicationActive) continue;
        if (!Next || (Snapshot.foreground_ != Next->foreground_ ? Snapshot.foreground_ : Snapshot.queueOrder_ < Next->queueOrder_))
            Next = &Snapshot;
    }
    if (!Next) { attentionRequest_.clear(); return; }

    auto* Window = ParentFor(Next->id_);
    const auto* Active = QApplication::activeWindow();
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
        if (attentionRequest_ != Next->interaction_->id_) {
            attentionRequest_ = Next->interaction_->id_;
            QApplication::alert(Window, 3000);
        }
        return;
    }
    if (QApplication::activePopupWidget()) return;
    // A modal window accepts input only for itself and its children.
    if (auto* Host = HostOf(Next->id_); Host && QApplication::activeModalWidget() == Host) {
        if (Active == Host) showInteraction(*Next, Host);
        return;
    }
    if ((Active == Window || Active == dialog_ || Active == manager_) && !QApplication::activeModalWidget())
        showInteraction(*Next);
}

void FileJobUi::showInteraction(const JobSnapshot& Snapshot, QWidget* Host)
{
    if (closing_ || passwordDialogOpen_ || Snapshot.state_ != JobState::WaitingForUser
        || !Snapshot.interaction_ || Snapshot.cancelRequested_) return;
    if (interaction_) {
        if (interaction_->Matches(Snapshot)) {
            interaction_->raise(); interaction_->activateWindow();
            return;
        }
        interaction_->Dismiss(); interaction_.clear();
    }
    const auto Id = Snapshot.id_; const auto Request = *Snapshot.interaction_;
    if (Request.kind_ == InteractionKind::Provider && Request.provider_) {
        hc::storage::OperationContext Context;
        Context.stopToken_ = passwordScopes_[Id].get_token();
        passwordDialogOpen_ = true;
        QPointer<FileJobUi> Guard(this);
        auto Answer = hc::passwords::ShowWfxInteraction(*Request.provider_, Context, ParentFor(Id));
        if (!Guard) return;
        passwordDialogOpen_ = false;
        const auto Choice = !Answer.HasValue() ? InteractionChoice::Cancel
            : Answer.Value().accepted_ ? InteractionChoice::Confirm : InteractionChoice::Skip;
        scheduler_.Reply(Id, {Request.id_, Choice, Answer.HasValue() ? Answer.Value().value_.Value() : std::string{}});
        return;
    }
    // 다른 PC의 압축 파일에는 이 PC에 저장한 비밀번호를 자동으로 보내지 않는다.
    // 그 PC로 보내거나 원본을 지우는 동안의 질문은 이 PC의 파일에 대한 것이다.
    const bool Local = !Snapshot.external_ || peers_->Here(Id);
    if (Local && Request.kind_ == InteractionKind::Password && interactionPasswordRequest_ != Id + "\n" + Request.id_) {
        interactionPasswordRequest_ = Id + "\n" + Request.id_;
        hc::storage::OperationContext Context; Context.stopToken_ = passwordScopes_[Id].get_token();
        Context.passwordLeaves_ = Request.passwordLeaves_;
        if (auto Password = hc::passwords::TryAutomaticArchivePassword(Request.source_, Request.passwordAttempt_, Context)) {
            replyInteraction(Id, Request.id_, InteractionChoice::Confirm, QString::fromStdString(Password->Value())); return;
        }
    }
    std::function<void()> SavedPasswords;
    if (Local && Request.kind_ == InteractionKind::Password) SavedPasswords = [this, Id, Key = Request.id_] { answerWithSavedPassword(Id, Key); };
    std::function<void()> Details;
    if (Local && (Request.kind_ == InteractionKind::Elevation || (Request.kind_ == InteractionKind::RetryFailure
        && Request.reason_.starts_with("file-in-use:") && hc::filelocks::IsLocalLockPath(QString::fromStdString(Request.source_)))))
        Details = [this, Snapshot] { showInteractionDetails(Snapshot); };
    // 다른 PC의 질문에는 파일 이름만 온다. 어느 PC의 어느 폴더에 있는지 함께 보인다.
    auto Shown = Snapshot;
    auto Operation = OperationText(Snapshot.metadata_.kind_);
    if (!Local) {
        namespace R = hc::remote::panel;
        const auto& Meta = Snapshot.metadata_;
        const auto Pc = JobEndpoints(Meta).runs_;
        Operation = tr("%1에서 %2").arg(Pc, Operation);
        const auto Place = [&](std::string& Name, const std::string& Of, bool Item) {
            if (Name.empty()) return;
            const auto At = R::ParsePath(StoredPath(Of));
            const auto Folder = At && Item ? R::Up(*At) : At;
            auto Text = Folder ? R::Label(*Folder, {}, true) : Pc;
            if (!Text.endsWith('\\')) Text += '\\';
            // 고른 항목이 아니면 그 폴더의 더 안쪽에 있다.
            if (!peers_->Chosen(Id, QString::fromStdString(Name))) Text += QStringLiteral("…\\");
            Name = Text.toStdString() + Name;
        };
        Place(Shown.interaction_->source_, Meta.source_, true);
        Place(Shown.interaction_->destination_, Meta.destination_,
            Meta.kind_ == JobKind::Rename || Meta.kind_ == JobKind::MakeDirectory || Meta.kind_ == JobKind::ArchiveCreate);
        Shown.metadata_.source_ = DisplayPath(Meta.source_).toStdString();
        Shown.metadata_.destination_ = DisplayPath(Meta.destination_).toStdString();
    }
    // 받아서 푸는 압축 파일은 원래 있던 곳으로 보인다.
    if (Local && Request.kind_ == InteractionKind::Password && hc::passwords::ArchiveLocation
        && (Request.source_.starts_with("hc://") || Request.source_.starts_with("sftp://")))
        Shown.interaction_->source_ = hc::passwords::ArchiveLocation(QString::fromStdString(Request.source_)).toStdString();
    interaction_ = new hc::ui::FileJobInteraction(std::move(Shown), Operation,
        [this, Id, Key = Request.id_](InteractionChoice Choice, const QString& Value) { replyInteraction(Id, Key, Choice, Value); },
        std::move(SavedPasswords), std::move(Details), Host ? Host : ParentFor(Id));
    interaction_->show(); interaction_->raise(); interaction_->activateWindow();
}

void FileJobUi::replyInteraction(const std::string& Id, const std::string& Request, InteractionChoice Choice, const QString& Value)
{
    const bool OwnsPrompt = interaction_ && interaction_->IsRequest(Id, Request);
    const auto Now = scheduler_.Snapshot(Id);
    if (!Now.HasValue() || Now.Value().state_ != JobState::WaitingForUser || Now.Value().cancelRequested_
        || !Now.Value().interaction_ || Now.Value().interaction_->id_ != Request) {
        if (OwnsPrompt) { interaction_->Dismiss(); interaction_.clear(); }
        return;
    }
    if (Choice != InteractionChoice::Cancel && std::ranges::find(Now.Value().interaction_->choices_, Choice) == Now.Value().interaction_->choices_.end()) return;
    // A storage worker cannot ask for credentials. Resolve the prompt on the
    // requesting window, then recheck that the operation still awaits this reply.
    const auto& Query = *Now.Value().interaction_;
    if (OwnsPrompt && Choice == InteractionChoice::Retry && Query.reason_.starts_with("network-disconnected:")) {
        namespace R = hc::remote::panel;
        auto At = ParseLocator(Query.destination_);
        if (!At.HasValue() || !R::IsRemote(At.Value())) At = ParseLocator(Query.source_);
        if (At.HasValue() && R::IsRemote(At.Value())) {
            if (interaction_->property("hc.openPending").toBool()) return;
            interaction_->setProperty("hc.openPending", true);
            const auto Profiles = hc::settings::AppSettings().CommittedObject()["connections"].toObject();
            R::Sessions::Shared().Open(ParentFor(Id), this, hc::settings::Paths().directory_, Profiles, At.Value(),
                [this, Id, Request, Prompt = interaction_](const hc::remote::Frame& Reply) {
                    if (!Prompt || Prompt != interaction_ || !Prompt->IsRequest(Id, Request)) return;
                    Prompt->setProperty("hc.openPending", {});
                    const auto Current = scheduler_.Snapshot(Id);
                    if (!Current.HasValue() || Current.Value().cancelRequested_ || !Current.Value().interaction_
                        || Current.Value().interaction_->id_ != Request) return;
                    if (Reply.kind_ != hc::remote::Kind::Response ||
                        !service_->Reply(Id, {Request, InteractionChoice::Retry, {}}).HasValue()) {
                        Prompt->SetError(tr("연결하지 못했습니다. 연결 설정을 확인한 뒤 다시 시도하세요."));
                        return;
                    }
                    Prompt->Dismiss();
                    interaction_.clear();
                    updateSelection();
                });
            return;
        }
    }
    const auto Replied = Choice == InteractionChoice::Cancel ? scheduler_.Cancel(Id)
        : service_->Reply(Id, {Request, Choice, Value.toStdString()});
    if (!Replied.HasValue()) { if (OwnsPrompt) interaction_->SetError(tr("응답을 적용할 수 없습니다: %1").arg(hc::ui::ErrorText(Replied.Failure()))); return; }
    if (Choice == InteractionChoice::Confirm && !Now.Value().external_ && Now.Value().interaction_->kind_ == InteractionKind::Password) {
        hc::storage::OperationContext Context; Context.stopToken_ = passwordScopes_[Id].get_token();
        hc::passwords::RememberArchivePasswordForJob(Now.Value().interaction_->source_, Value, Context);
    }
    if (OwnsPrompt) { interaction_->Dismiss(); interaction_.clear(); }
    updateSelection();
}

void FileJobUi::showInteractionDetails(const JobSnapshot& Snapshot)
{
    const auto Current = scheduler_.Snapshot(Snapshot.id_);
    if (!Current.HasValue() || !Current.Value().interaction_ || Current.Value().cancelRequested_
        || Current.Value().interaction_->id_ != Snapshot.interaction_->id_) return;
    const auto& Query = *Snapshot.interaction_;
    const auto Has = [&](InteractionChoice Choice) { return std::ranges::find(Query.choices_, Choice) != Query.choices_.end(); };
    if (Query.kind_ == InteractionKind::RetryFailure) {
        hc::ui::FileLockDialogRequest Request;
        Request.source_ = QString::fromStdString(Query.source_); Request.destination_ = QString::fromStdString(Query.destination_);
        Request.reason_ = QString::fromStdString(Query.reason_); Request.canRetry_ = Has(InteractionChoice::Retry); Request.canSkip_ = Has(InteractionChoice::Skip);
        QPointer<FileJobUi> Owner(this);
        Request.current_ = [Owner, Id = Snapshot.id_, Key = Query.id_] {
            if (!Owner) return false; const auto Now = Owner->Scheduler().Snapshot(Id);
            return Now.HasValue() && !Now.Value().cancelRequested_ && Now.Value().interaction_ && Now.Value().interaction_->id_ == Key;
        };
        hc::ui::FileLockDialog Dialog(std::move(Request), ParentFor(Snapshot.id_)); Dialog.exec();
        using Reply = hc::ui::FileLockDialog::Reply;
        if (Dialog.SelectedReply() == Reply::Retry || Dialog.SelectedReply() == Reply::Skip || Dialog.SelectedReply() == Reply::CancelJob)
            replyInteraction(Snapshot.id_, Query.id_, Dialog.SelectedReply() == Reply::Retry ? InteractionChoice::Retry
                : Dialog.SelectedReply() == Reply::Skip ? InteractionChoice::Skip : InteractionChoice::Cancel, {});
    }
    else {
        hc::ui::PermissionRequest Request; Request.screen_ = BaseKind(Snapshot.metadata_.kind_) == JobKind::Move ? "A03" : "A02";
        Request.source_ = QString::fromStdString(Query.source_); Request.destination_ = QString::fromStdString(Query.destination_);
        Request.reason_ = QString::fromStdString(Query.reason_); Request.jobId_ = QString::fromStdString(Snapshot.id_);
        Request.canSkip_ = Has(InteractionChoice::Skip); Request.canRetry_ = Has(InteractionChoice::Retry); Request.canCopyOnly_ = Has(InteractionChoice::CopyOnly);
        Request.canElevate_ = Has(InteractionChoice::Elevate); Request.canApplyAll_ = Has(InteractionChoice::ElevateAll) || Has(InteractionChoice::SkipAll);
        hc::ui::PermissionDialog Dialog(Request, ParentFor(Snapshot.id_)); Dialog.exec();
        switch (Dialog.ResultDecision()) {
        case hc::ui::PermissionDialog::Elevate: replyInteraction(Snapshot.id_, Query.id_, Dialog.ApplyAll() ? InteractionChoice::ElevateAll : InteractionChoice::Elevate, {}); break;
        case hc::ui::PermissionDialog::Skip: replyInteraction(Snapshot.id_, Query.id_, Dialog.ApplyAll() ? InteractionChoice::SkipAll : InteractionChoice::Skip, {}); break;
        case hc::ui::PermissionDialog::Retry: replyInteraction(Snapshot.id_, Query.id_, InteractionChoice::Retry, {}); break;
        case hc::ui::PermissionDialog::CopyOnly: replyInteraction(Snapshot.id_, Query.id_, InteractionChoice::CopyOnly, {}); break;
        default: break;
        }
    }
}

void FileJobUi::answerWithSavedPassword(const std::string& Id, const std::string& Request)
{
    const auto Current = scheduler_.Snapshot(Id);
    if (passwordDialogOpen_ || !Current.HasValue() || Current.Value().cancelRequested_
        || !Current.Value().interaction_ || Current.Value().interaction_->id_ != Request) return;
    const auto Query = *Current.Value().interaction_;
    passwordDialogOpen_ = true; auto Reset = qScopeGuard([this] { passwordDialogOpen_ = false; });
    auto Source = passwordScopes_[Id];
    hc::storage::OperationContext Context; Context.stopToken_ = Source.get_token();
    Context.passwordLeaves_ = Query.passwordLeaves_;
    QTimer Cancellation;
    connect(&Cancellation, &QTimer::timeout, this, [this, Id, Request, Source]() mutable {
        const auto Now = scheduler_.Snapshot(Id);
        if (!Now.HasValue() || Now.Value().cancelRequested_ || !Now.Value().interaction_ || Now.Value().interaction_->id_ != Request)
            Source.request_stop();
    });
    Cancellation.start(50);
    if (Context.Check({"wcx"})) return;
    auto Reply = hc::passwords::AcquireArchivePassword(Query.source_, Query.passwordAttempt_, Context, ParentFor(Id));
    if (Reply.HasValue()) replyInteraction(Id, Request, InteractionChoice::Confirm, QString::fromStdString(Reply.Value().Value()));
    else replyInteraction(Id, Request, InteractionChoice::Cancel, {});
}

// 다른 PC에서 실행 중인 작업은 창을 닫아도 계속되므로 기다리지 않는다.
bool FileJobUi::blocksClosing() const
{
    return std::ranges::any_of(pending_, [this](const auto& One) { return !peers_->Continues(One.first); });
}

void FileJobUi::Reopen()
{
    if (!closing_ || blocksClosing()) return;
    closing_ = false; timer_->start();
}

QList<JobSnapshot> FileJobUi::ClosingJobs() const
{
    QList<JobSnapshot> Result;
    for (const auto& [Id, Handle] : pending_)
        if (!peers_->Continues(Id))
            if (const auto Job = scheduler_.Snapshot(Id); Job.HasValue() && !IsTerminal(Job.Value().state_)) Result.append(Job.Value());
    return Result;
}

bool FileJobUi::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == concurrency_ && (Event->type() == QEvent::Show || Event->type() == QEvent::FontChange))
        concurrency_->setFixedHeight(qMax(32, concurrency_->fontMetrics().height() + 12));
    if (Object == manager_ && Event->type() == QEvent::Resize) updateManagerLayout();
    if (managerDetails_ && Object == managerDetails_->widget()
        && (Event->type() == QEvent::Show || Event->type() == QEvent::FontChange || Event->type() == QEvent::StyleChange)) {
        QTimer::singleShot(0, this, [this] {
            // The tree's frame sits above its header, unlike the detail title band.
            const int Height = managerDetails_->widget()->contentsRect().top() - jobList_->frameWidth();
            jobList_->header()->setMinimumHeight(std::max(0, Height));
        });
    }
    if (Object == manager_ && Event->type() == QEvent::Hide && !Event->spontaneous()) {
        auto& Store = hc::settings::AppSettings();
        if (!Store.Editing()) {
            auto Options = Store.Read(hc::settings::Section::Options).toObject();
            const QJsonObject Layout{{"width", manager_->width()}, {"height", manager_->height()}, {"details", managerOpen_->isChecked()}};
            if (Options["fileJobManagerLayout"].toObject() != Layout) {
                Options["fileJobManagerLayout"] = Layout;
                Store.Put(hc::settings::Section::Options, Options);
            }
        }
    }
    if (Object == dialog_ && Event->type() == QEvent::FontChange && progressFooter_) {
        // Child font metrics settle after the parent's FontChange. Recompute the
        // minimum height once; progress text updates must not resize the window.
        QTimer::singleShot(0, this, [this] {
            if (dialog_->isVisible()) { layoutProgressFooter(); fitProgressDialog(); }
        });
    }
    if (Object == dialog_ && Event->type() == QEvent::Resize && progressFooter_ && metricsLayout_) {
        layoutProgressFooter();
        // Defer the progress refresh to avoid changing child visibility
        // while a child show event is still being processed.
        if (!progressResizePending_) {
            progressResizePending_ = true;
            QTimer::singleShot(0, this, [this] {
                progressResizePending_ = false;
                const auto Snapshot = scheduler_.Snapshot(selectedId());
                if (Snapshot.HasValue() && dialog_->isVisible()) updateProgressView(Snapshot.Value());
            });
        }
    }
    if (Object == main_ && Event->type() == QEvent::Close && !keepOnClose_ && blocksClosing())
    {
        closing_ = true;
        main_->setProperty("hc.jobs.closePending", true);
        for (const auto& [Id, Handle] : pending_) if (!peers_->Continues(Id)) scheduler_.Cancel(Id);
        static_cast<QCloseEvent*>(Event)->ignore();
        Show();
        return true;
    }
    return QObject::eventFilter(Object, Event);
}
