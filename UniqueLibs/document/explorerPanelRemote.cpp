#include "stdafx.h"
#include "explorerPanel.hpp"

/// 모듈
#include "remotePath.hpp"

/// 기타 헤더파일
#include "UniqueLibs/document/explorer/explorerModel.hpp"
#include "UniqueLibs/document/explorer/explorerNames.hpp"
#include "UniqueLibs/document/workspace/workspacePaths.hpp"
#include "UniqueLibs/nativeIconExtractor.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/remote/linkFailure.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/client/find.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/StatusBand.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBoxLayout>
#include <QFileInfo>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QTreeView>
#include <shellapi.h>

// 탐색기에서 다른 PC 와 SSH 서버를 다루는 부분. 모든 요청은 결과를 나중에 받으며, 이 파일의 어느 함수도 네트워크를 기다리지 않는다.
namespace hc::document
{
    using explorer::RemoteItem;
    using explorer::RemoteLink;
    using explorer::RemoteModel;
    namespace
    {
        QString Parent(const QString& Uri)
        {
            const auto At = remote::Parse(Uri);
            const auto Up = At ? remote::Parent(*At) : std::nullopt;
            return Up ? remote::Uri(*Up) : QString();
        }

        // 로컬 트리의 드라이브와 같은 셸 그림. 원격 경로는 셸에 넘기지 않는다.
        QIcon driveIcon(int Pixels)
        {
            SHSTOCKICONINFO Info{};
            Info.cbSize = sizeof(Info);
            if (FAILED(SHGetStockIconInfo(SIID_DRIVEFIXED, SHGSI_ICON | (Pixels > 16 ? SHGSI_LARGEICON : SHGSI_SMALLICON), &Info)) || !Info.hIcon) return {};
            const auto Image = QImage::fromHICON(Info.hIcon);
            DestroyIcon(Info.hIcon);
            return QIcon(QPixmap::fromImage(Image));
        }
    }

    void ExplorerPanel::setupRemote()
    {
        remote_ = new RemoteModel(this);
        remote_->icon_ = [this](RemoteModel::Kind Type, const QString& Suffix, bool Peer) -> QIcon {
            if (Type == RemoteModel::Kind::Place) return fm::style::themedGlyphIcon(Peer ? fm::style::Glyph::Computer : fm::style::Glyph::Server, this);
            const int Pixels = qRound(16 * devicePixelRatioF());
            if (Suffix == QLatin1String(":")) if (const auto Icon = driveIcon(Pixels); !Icon.isNull()) return Icon;
            // 셸에는 경로나 이름 대신 확장자와 폴더 여부만 전달한다.
            icons::Request Request;
            const bool Folder = Type == RemoteModel::Kind::Folder;
            const bool Known = !Folder && !Suffix.isEmpty() && Suffix.size() <= 32 && !Suffix.contains(QLatin1Char('\\')) && !Suffix.contains(QLatin1Char(':')) && !Suffix.contains(QLatin1Char('/'));
            Request.kind_ = Folder ? icons::Kind::Folder : Known ? icons::Kind::Associated : icons::Kind::File;
            if (Known) Request.extension_ = Suffix;
            Request.pixels_ = Pixels;
            auto Pixmap = QPixmap::fromImage(icons::ExtractNativeIcon(Request).image_);
            if (!Pixmap.isNull()) Pixmap.setDevicePixelRatio(Pixmap.width() / 16.0);
            return QIcon(Pixmap);
        };
        remote_->explain_ = [this](const QString& Uri, const QString& Code, bool Connection) { return explainRemote(Uri, Code, Connection); };
        outside_->describe_ = [this](const QString& Uri, bool Name) {
            const auto Text = DisplayPath(Uri);
            return Name ? Text.section(remote_->IsPeer(Uri) ? QLatin1Char('\\') : QLatin1Char('/'), -1) : Text;
        };
        outside_->SetRemote(remote_);
        // 닫아 둔 탐색기는 다른 PC 의 폴더를 읽지 않는다. 보일 때 읽는다.
        remote_->SetShown(isVisible());

        const auto Inserted = [this](const QModelIndex& Parent, int First, int Last) {
            if (editor_) QTimer::singleShot(0, this, &ExplorerPanel::placeEditor);
            if (Parent.isValid() && !outside_->IsRemote(Parent)) return;
            for (int Row = First; Row <= Last; ++Row)
                if (const auto Index = outside_->index(Row, 0, Parent); outside_->IsRemote(Index) && remote_->KindOf(outside_->ToRemote(Index)) == RemoteModel::Kind::Failure) addFailure(Index);
        };
        connect(outside_, &QAbstractItemModel::rowsInserted, this, Inserted);
        connect(outside_, &QAbstractItemModel::rowsRemoved, this, [this] {
            if (editor_) QTimer::singleShot(0, this, &ExplorerPanel::placeEditor);
            if (!failures_.isEmpty()) dropFailures();
        });
        connect(remote_, &RemoteModel::ExpandRequested, this, [this](const QModelIndex& Index) {
            const auto View = outside_->FromRemote(Index);
            if (!View.isValid()) return;
            // 문서를 찾아가며 펼친 것만 다음 문서에서 다시 접는다.
            const QScopedValueRollback Guard(expanding_, workspace::IsInside(remoteTarget_.path_, remote_->Uri(Index), false));
            tree_->expand(View);
            if (!remote_->IsOpen(Index)) remote_->Open(Index);
        });
        connect(remote_, &RemoteModel::CollapseRequested, this, [this](const QModelIndex& Index) {
            const auto View = outside_->FromRemote(Index);
            tree_->collapse(View);
            if (remote_->IsOpen(Index)) remote_->Close(Index);
        });
        connect(remote_, &RemoteModel::Revealed, this, &ExplorerPanel::remoteRevealed);
        connect(remote_, &RemoteModel::LinkChanged, this, [this] { refreshBand(); refreshHeader(); tree_->viewport()->update(); });
        connect(remote_, &RemoteModel::WritableChanged, this, [this] { refreshHeader(); });
        connect(remote_, &RemoteModel::FilterProgress, this, [this](int Matches, qint64 Checked, bool Running, int Reason) {
            if (!filter_->IsFiltering() || !RemotePath(remoteBase())) return;
            if (Running) footer_->setText(Checked ? tr("항목 %1개 확인").arg(Checked) : tr("거르는 중…"));
            else if (!remote_->FindsRemotely()) footer_->setText(tr("펼친 폴더에서 %1개 찾음").arg(Matches));
            else if (Reason == remote::find::Count) footer_->setText(tr("맞는 항목이 많아 처음 %1개만 표시합니다").arg(Matches));
            else if (Reason == remote::find::Time) footer_->setText(tr("시간이 오래 걸려 여기까지만 찾았습니다 · %1개").arg(Matches));
            else footer_->setText(tr("%1개 찾음").arg(Matches));
            footer_->show();
        });
        connect(band_, &fm::ui::StatusBand::actionTriggered, this, [this] { remote_->Retry(remote_->Lost(remoteBase())); });
    }

    // ---------------------------------------------------------------------------------------- 자리

    void ExplorerPanel::SetComputers(const QList<Place>& Items)
    {
        const bool Same = Items.size() == computers_.size() && std::equal(Items.begin(), Items.end(), computers_.begin(),
            [](const Place& A, const Place& B) { return A.root_ == B.root_ && A.name_ == B.name_; });
        if (Same) return;
        computers_ = Items;
        applyPlaces();
        refreshHeader();
    }

    void ExplorerPanel::SetRemoteBase(const Place& Item)
    {
        const bool Same = Item.root_ == base_.root_ && Item.name_ == base_.name_;
        base_ = Item;
        // 등록한 PC 는 연결을 나누어 쓰지만, 서버는 문서를 열 때마다 연결 번호가 바뀔 수 있다.
        if (!Item.peer_) remote_->SetSource(Item.root_, Item.source_);
        if (!Same) applyPlaces();
    }

    bool ExplorerPanel::isPlace(const QString& Path) const { return !Path.isEmpty() && Path == explorer::RemoteRootOf(Path); }

    ExplorerPanel::Place ExplorerPanel::placeFor(const QString& Path) const
    {
        const auto Root = explorer::RemoteRootOf(Path);
        for (const auto& Each : computers_) if (Each.root_ == Root) return Each;
        if (base_.root_ == Root) return base_;
        Place Unknown; Unknown.root_ = Root; Unknown.name_ = Root.section(QLatin1Char('/'), 2, 2); Unknown.peer_ = remote_->IsPeer(Root);
        return Unknown;
    }

    QString ExplorerPanel::placeName(const QString& Path) const { return placeFor(Path).name_; }

    QList<ExplorerPanel::Place> ExplorerPanel::shownPlaces() const
    {
        // 워크스페이스에는 그 폴더의 항목만 있다.
        if (mode_ == Mode::Workspace) return {};
        QList<Place> Result;
        const auto Here = explorer::RemoteRootOf(documentFolder_);
        // 지금 문서가 있는 PC 는 표시를 꺼도 남는다. 없으면 트리가 빈다.
        for (const auto& Each : computers_) if (settings_.showComputers_ || Each.root_ == Here) Result.append(Each);
        if (!Here.isEmpty() && base_.root_ == Here && std::none_of(Result.cbegin(), Result.cend(), [&Here](const Place& Each) { return Each.root_ == Here; })) Result.prepend(base_);
        return Result;
    }

    bool ExplorerPanel::isFixed(const QString& Path) const
    {
        // PC · 드라이브 · 허용한 폴더 · 워크스페이스 자신은 이름을 바꾸거나 지우지 않는다.
        if (isPlace(Path) || Path == workspaceRoot_) return true;
        const auto Above = remote_->Find(Path).parent();
        return remote_->IsPeer(Path) && Above.isValid() && remote_->KindOf(Above) == RemoteModel::Kind::Place;
    }

    void ExplorerPanel::applyPlaces()
    {
        if (mode_ == Mode::Workspace) {
            if (RemotePath(workspaceRoot_)) remote_->SetRoot(workspaceRoot_, placeFor(workspaceRoot_));
            else { remote_->SetRoot({}, {}); remote_->SetPlaces({}); }
        } else {
            remote_->SetPlaces(shownPlaces());
            remote_->SetRoot({}, {});
        }
        const bool Empty = mode_ == Mode::Empty, Places = remote_->rowCount() > 0;
        tree_->setVisible(!Empty || (Places && !readOnly_));
        placesHead_->setVisible(Empty && Places && !readOnly_);
        static_cast<QBoxLayout*>(layout())->setStretchFactor(empty_, Places ? 0 : 1);
        refreshOutside();
        refreshBand();
    }

    void ExplorerPanel::syncRemoteView()
    {
        // 프록시를 다시 세우면 뷰는 펼침을 잊는다. 모델이 펼쳐 둔 줄을 그대로 다시 펼친다.
        const QScopedValueRollback Guard(syncing_, true);
        const std::function<void(const QModelIndex&)> Walk = [&](const QModelIndex& Above) {
            for (int Row = 0; Row < remote_->rowCount(Above); ++Row) {
                const auto Index = remote_->index(Row, 0, Above);
                if (remote_->KindOf(Index) == RemoteModel::Kind::Failure) addFailure(outside_->FromRemote(Index));
                if (!remote_->IsOpen(Index)) continue;
                tree_->expand(outside_->FromRemote(Index));
                Walk(Index);
            }
        };
        Walk({});
    }

    QString ExplorerPanel::DisplayPath(const QString& Path) const
    {
        const auto At = RemotePath(Path) ? remote::Parse(Path) : std::nullopt;
        if (!At) return QDir::toNativeSeparators(Path);
        const auto Where = placeFor(Path);
        return remote::Display(*At, Where.name_, Where.charset_, true);
    }

    bool ExplorerPanel::canChange(const QString& Path) const
    {
        return !readOnly_ && (!RemotePath(Path) || remote_->Writable(Path));
    }

    // ---------------------------------------------------------------------------------------- 찾아가기

    void ExplorerPanel::revealRemote(const QString& Path, bool Select, bool Scroll, bool Expand)
    {
        remoteTarget_ = {Path, Select, Scroll, Expand};
        remote_->Reveal(Path);
    }

    void ExplorerPanel::remoteRevealed(const QModelIndex& Index)
    {
        const auto Target = std::exchange(remoteTarget_, {});
        const auto View = outside_->FromRemote(Index);
        if (Target.path_.isEmpty() || !View.isValid()) return;
        const QScopedValueRollback Guard(expanding_, true);
        if (Target.expand_) tree_->expand(View);
        if (Target.select_) tree_->selectionModel()->setCurrentIndex(View, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        if (Target.scroll_ && QDateTime::currentMSecsSinceEpoch() - lastUserScroll_ > 2000) tree_->scrollTo(View);
    }

    // ---------------------------------------------------------------------------------------- 실패와 끊김

    QString ExplorerPanel::explainRemote(const QString& Path, const QString& Code, bool Connection) const
    {
        const auto Where = placeFor(Path);
        if (Connection || remote::panel::Dropped(Code)) {
            remote::panel::Remote To;
            To.name_ = To.host_ = Where.name_; To.peer_ = Where.peer_;
            return remote::panel::Explain(Code, To).description_;
        }
        if (Code == QLatin1String("peer.scope")) return tr("%1에서 허용하지 않은 위치입니다.").arg(Where.name_);
        if (Code == QLatin1String("limit")) return tr("%1에서 처리 중인 요청이 많습니다. 잠시 뒤 다시 시도하세요.").arg(Where.name_);
        if (Code.startsWith(QLatin1String("job."))) return tr("%1에서 작업을 끝내지 못했습니다. 그 PC의 화면에 확인할 것이 있는지 보세요.").arg(Where.name_);
        return hc::ui::DescribeDocumentError(Code).Summary();
    }

    void ExplorerPanel::remoteFailed(const QString& Id, const QString& Title, const QString& Path, const QString& Code)
    {
        ShowNotice(Id, fm::ui::Banner::Warn, Title, explainRemote(Path, Code, false));
    }

    void ExplorerPanel::refreshBand()
    {
        const auto Root = remote_->Lost(remoteBase());
        band_->setVisible(!Root.isEmpty());
        if (Root.isEmpty()) return;
        const bool Failed = remote_->LinkOf(Root) == RemoteLink::Failed;
        band_->setTone(Failed ? fm::style::Token::Danger : fm::style::Token::Warn);
        if (Failed) band_->setText(tr("%1에 연결하지 못했습니다").arg(placeName(Root)), explainRemote(Root, QStringLiteral("peer.offline"), true));
        else band_->setText(tr("%1에 다시 연결하는 중").arg(placeName(Root)), tr("연결되면 폴더를 새로 읽습니다"));
        const auto Retry = QStringLiteral("retry");
        if (Failed && !band_->action(Retry)) (void)band_->addAction(Retry, tr("다시 연결"), true);
        else if (!Failed) band_->clearActions();
    }

    void ExplorerPanel::addFailure(const QModelIndex& Index)
    {
        const auto Source = outside_->ToRemote(Index);
        bool Connection = false;
        (void)remote_->Error(Source, &Connection);
        auto* Box = new QWidget; Box->setObjectName("explorerRemoteFailure");
        auto* Rows = new QVBoxLayout(Box); Rows->setContentsMargins(8, 4, 8, 8); Rows->setSpacing(8);
        auto* Text = new QLabel(Index.data().toString(), Box);
        Text->setObjectName("explorerRemoteReason"); Text->setTextFormat(Qt::PlainText); Text->setWordWrap(true); Text->setFont(fm::style::pixelFont(Text->font(), 12)); Text->setForegroundRole(QPalette::WindowText); Text->setPalette(path_->palette());
        auto* Again = new fm::ui::Button(Connection ? tr("다시 연결") : tr("다시 읽기"), Box); Again->setObjectName("explorerRemoteRetry"); Again->setCompact(true); Again->setFont(Text->font());
        Rows->addWidget(Text); Rows->addWidget(Again, 0, Qt::AlignLeft); Rows->addStretch(1);
        connect(Again, &QPushButton::clicked, this, [this, Key = QPersistentModelIndex(Index)] { if (Key.isValid()) remote_->Retry(outside_->ToRemote(Key)); });
        // 이유는 여러 줄이라 이 줄이 있는 동안만 줄 높이를 따로 잰다.
        failures_.append(Index);
        tree_->setUniformRowHeights(false);
        tree_->setIndexWidget(Index, Box);
        tree_->doItemsLayout();
    }

    void ExplorerPanel::dropFailures()
    {
        failures_.removeIf([](const QPersistentModelIndex& Each) { return !Each.isValid(); });
        if (!failures_.isEmpty() || tree_->uniformRowHeights()) return;
        tree_->setUniformRowHeights(true);
        QMetaObject::invokeMethod(tree_, [Tree = tree_] { Tree->doItemsLayout(); }, Qt::QueuedConnection);
    }

    // ---------------------------------------------------------------------------------------- 파일 조작

    void ExplorerPanel::createRemote(const QString& Folder, bool AsFolder)
    {
        // PC 의 맨 위에는 드라이브만 있다.
        if (!canChange(Folder) || (isPlace(Folder) && remote_->IsPeer(Folder))) return;
        cancelEdit();
        if (const auto Index = outside_->FromRemote(remote_->Find(Folder)); Index.isValid()) tree_->expand(Index);
        const auto Taken = remote_->Names(Folder);
        const auto Base = AsFolder ? tr("새 폴더") : tr("새 문서");
        const auto Suffix = AsFolder ? QString() : insideSphinx(Folder) ? QStringLiteral(".rst") : QStringLiteral(".md");
        auto Name = Base + Suffix;
        for (int Number = 2; Number < 10000 && Taken.contains(Name, Qt::CaseInsensitive); ++Number) Name = QStringLiteral("%1 (%2)%3").arg(Base).arg(Number).arg(Suffix);
        // 이름을 정하기 전에는 상대 쪽에 아무것도 만들지 않는다. 취소해도 지울 것이 없다.
        const auto Index = outside_->FromRemote(remote_->BeginDraft(Folder, AsFolder, Name));
        if (!Index.isValid()) return;
        tree_->setCurrentIndex(Index); tree_->scrollTo(Index);
        startEdit(Index, {}, Name, true, AsFolder);
        editParent_ = Folder;
    }

    void ExplorerPanel::commitRemote(const QString& Name)
    {
        const auto Folder = editParent_; const bool AsFolder = editFolder_;
        cancelEdit(false);
        const auto Source = remote_->Source(Folder);
        // 답이 올 때까지 정한 이름의 줄을 그대로 보인다.
        const auto Index = outside_->FromRemote(remote_->BeginDraft(Folder, AsFolder, Name));
        if (Index.isValid()) tree_->setCurrentIndex(Index);
        if (!Source) { remote_->EndDraft(); return; }
        Source->Create(this, Folder, Name, AsFolder, [this, Folder, AsFolder, Serial = ++draft_](const QString& Error, const RemoteItem& Item) {
            if (Serial == draft_ && !editor_) remote_->EndDraft();
            if (!Error.isEmpty()) return remoteFailed(QStringLiteral("createFailed"), AsFolder ? tr("폴더를 만들지 못했습니다") : tr("파일을 만들지 못했습니다"), Folder, Error);
            remote_->Added(Folder, Item);
            reveal(Item.uri_, true, true);
            emit Created(Item.uri_, AsFolder);
        });
    }

    void ExplorerPanel::RenameRemote(const QString& Path, const QString& Name, std::function<void(const QString&, const QString&)> Finished)
    {
        const auto* Item = remote_->Item(remote_->Find(Path));
        const auto Source = remote_->Source(Path);
        if (!Item || !Source) { Finished({}, QStringLiteral("name.invalid")); return; }
        Source->Rename(this, *Item, Name, [this, Path, Finished = std::move(Finished)](const QString& Error, const RemoteItem& Moved) {
            if (Error.isEmpty()) remote_->Renamed(Path, Moved);
            Finished(Moved.uri_, Error);
        });
    }

    void ExplorerPanel::deleteRemote(const RowInfo& Info, bool Permanent)
    {
        const auto Path = Info.path_;
        const auto* Found = remote_->Item(remote_->Find(Path));
        const auto Source = remote_->Source(Path);
        if (!Found || !Source || !canChange(Path) || isFixed(Path)) return;
        const auto Item = *Found;
        const bool Peer = remote_->IsPeer(Path);
        if (Peer && Permanent) {
            ShowNotice(QStringLiteral("deleteOnlyRecycle"), fm::ui::Banner::Info, tr("다른 PC의 파일은 휴지통으로만 지울 수 있습니다"), tr("Del 키를 누르면 %1의 휴지통으로 옮깁니다.").arg(placeName(Path)));
            return;
        }
        int Open = 0; QString OpenName;
        for (auto At = openDocuments_.cbegin(); At != openDocuments_.cend(); ++At)
            if (workspace::IsInside(At.key(), Path, false)) { ++Open; if (OpenName.isEmpty()) OpenName = outside_->describe_(At.key(), true); }
        QString Text;
        if (!Peer) Text = tr("%1에서 ‘%2’ 을(를) 지웁니다. 서버에는 휴지통이 없어 되돌릴 수 없습니다.").arg(placeName(Path), Item.name_);
        else if (Item.folder_) Text = tr("‘%1’ 폴더와 그 안의 항목을 %2의 휴지통으로 옮깁니다.").arg(Item.name_, placeName(Path));
        else Text = tr("‘%1’ 을(를) %2의 휴지통으로 옮깁니다.").arg(Item.name_, placeName(Path));
        Text += QStringLiteral("\n\n") + DisplayPath(Path);
        if (Open > 0) Text += QStringLiteral("\n\n") + tr("열린 문서 %1개(%2)는 닫히지 않고 ‘사라진 파일’로 표시됩니다.").arg(Open).arg(OpenName);
        if (!Peer || settings_.confirmRecycle_) {
            hc::ui::MessageDialog Box(Peer ? QMessageBox::Question : QMessageBox::Warning, Peer ? tr("휴지통으로 옮기기") : tr("영구 삭제"), Text, QMessageBox::Yes | QMessageBox::Cancel, this);
            Box.button(QMessageBox::Yes)->setText(Peer ? tr("휴지통으로 옮기기") : tr("영구 삭제"));
            Box.button(QMessageBox::Cancel)->setText(tr("취소"));
            Box.setDefaultButton(Peer ? QMessageBox::Yes : QMessageBox::Cancel);
            if (Box.exec() != QMessageBox::Yes) return;
        }
        Source->Remove(this, Item, [this, Path, Peer](const QString& Error, const RemoteItem&) {
            if (Error.isEmpty()) { remote_->Removed(Path); return; }
            remoteFailed(QStringLiteral("deleteFailed"), Peer ? tr("%1의 휴지통으로 옮기지 못했습니다").arg(placeName(Path)) : tr("지우지 못했습니다"), Path, Error);
        });
    }

    // ---------------------------------------------------------------------------------------- 메뉴

    void ExplorerPanel::showRemoteMenu(const QPoint& Position, const RowInfo& Info)
    {
        if (Info.path_.isEmpty()) return;
        fm::ui::Menu Menu(this); Menu.setObjectName("explorerContextMenu");
        const auto Add = [&Menu](const QString& Label, const QString& Key, const char* Name, auto Slot, bool Enabled = true) {
            auto* Action = Menu.addAction(Key.isEmpty() ? Label : Label + QLatin1Char('\t') + Key); Action->setObjectName(QString::fromLatin1(Name)); Action->setEnabled(Enabled);
            QObject::connect(Action, &QAction::triggered, Slot); return Action;
        };
        const auto Path = Info.path_;
        const bool Peer = remote_->IsPeer(Path), Change = canChange(Path), Outside = Info.outside_;
        const auto BesideKey = key("explorer.openBeside").isEmpty() ? QStringLiteral("Ctrl+Enter") : key("explorer.openBeside");
        const auto Show = [&] {
            Add(tr("HyperCommander에서 보기"), {}, "explorerMenuReveal", [this, Folder = Info.folder_ ? Path : Parent(Path)] { emit RevealRemoteRequested(Folder); });
        };
        const auto Exec = [&] { Menu.exec(tree_->viewport()->mapToGlobal(Position)); };
        if (isPlace(Path) && Peer) {
            // PC 자신은 파일이 아니다.
            const auto Link = remote_->LinkOf(Path);
            if (Link == RemoteLink::Failed || Link == RemoteLink::Retrying) Add(tr("다시 연결"), {}, "explorerMenuReconnect", [this, Path] { remote_->Retry(Path); });
            Add(tr("새로 고침"), key("explorer.refresh"), "explorerMenuRefresh", [this, Path] { remote_->Reload(Path); }, Link == RemoteLink::Ready);
            Menu.addSeparator();
            Show();
            return Exec();
        }
        if (readOnly_) {
            Add(tr("열기"), QStringLiteral("Enter"), "explorerMenuOpen", [this] { OpenCurrent(false); }, !Info.folder_);
            Add(tr("HyperEditor에서 편집"), {}, "explorerMenuEdit", [this, Path] { emit EditInEditorRequested(Path); }, !Info.folder_);
            Add(tr("HyperEditor에서 폴더 열기"), {}, "explorerMenuEditorFolder", [this, Folder = Info.folder_ ? Path : Parent(Path)] { emit OpenFolderInEditorRequested(Folder); });
            Menu.addSeparator();
            Add(tr("경로 복사"), key("explorer.copyPath"), "explorerMenuCopyPath", [this] { CopyCurrentPath(false); });
            Show();
            return Exec();
        }
        if (Info.folder_) {
            if (sphinxRoots_.contains(workspace::PathKey(Path))) { Add(tr("빌드…"), {}, "explorerMenuBuild", [this, Path] { emit BuildRequested(Path); }); Menu.addSeparator(); }
            Add(tr("새 파일…"), key("explorer.newFile"), "explorerMenuNewFile", [this] { NewFile(); }, Change);
            Add(tr("새 폴더…"), key("explorer.newFolder"), "explorerMenuNewFolder", [this] { NewFolder(); }, Change);
            Menu.addSeparator();
            // SSH 서버에는 그 자리에서 찾아 줄 프로그램이 없다.
            Add(tr("이 폴더에서 찾기…"), {}, "explorerMenuFindHere", [this, Path] { emit FindInFolderRequested(Path); }, Peer);
            Add(tr("워크스페이스로 열기"), {}, "explorerMenuOpenWorkspace", [this, Path] { emit OpenWorkspaceRequested(Path); }, Path != workspaceRoot_);
            Menu.addSeparator();
        } else {
            Add(tr("열기"), QStringLiteral("Enter"), "explorerMenuOpen", [this] { OpenCurrent(false); });
            Add(tr("옆에 열기"), BesideKey, "explorerMenuOpenBeside", [this] { OpenCurrent(true); });
            Menu.addSeparator();
        }
        if (!Outside) {
            if (!Info.folder_) {
                Add(tr("새 파일…"), key("explorer.newFile"), "explorerMenuNewFile", [this] { NewFile(); }, Change);
                Add(tr("새 폴더…"), key("explorer.newFolder"), "explorerMenuNewFolder", [this] { NewFolder(); }, Change);
                Menu.addSeparator();
            }
            const bool Fixed = isFixed(Path);
            Add(tr("이름 바꾸기"), key("explorer.rename"), "explorerMenuRename", [this] { RenameCurrent(); }, Change && !Fixed);
            Add(Peer ? tr("%1의 휴지통으로 삭제").arg(placeName(Path)) : tr("영구 삭제…"), key(Peer ? QStringLiteral("explorer.recycle") : QStringLiteral("explorer.delete")),
                "explorerMenuDelete", [this, Peer] { DeleteCurrent(!Peer); }, Change && !Fixed);
            Menu.addSeparator();
        }
        Add(tr("경로 복사"), key("explorer.copyPath"), "explorerMenuCopyPath", [this] { CopyCurrentPath(false); });
        if (!Outside) Add(tr("상대 경로 복사"), key("explorer.copyRelativePath"), "explorerMenuCopyRelative", [this] { CopyCurrentPath(true); });
        Show();
        Exec();
    }
}
