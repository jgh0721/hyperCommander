#include "stdafx.h"
#include "cmpPanelGit.hpp"

/// UIs
#include "panelSet.hpp"
#include "UniqueLibs/gitDisplay.hpp"
#include "UniqueLibs/gitColumns.hpp"
#include "UniqueLibs/gitExtraction.hpp"
#include "UniqueLibs/menuIcons.hpp"
#include <fmstyle/MenuIcons.h>
#include <QWidgetAction>

/// 모듈
#include "Modules/mdlFileSystem.hpp"

/// UIs
#include "dlgMain.hpp"
#include "panelPathBar.hpp"
#include "soloMode.hpp"
#include "dialogShell.hpp"
#include "gitCopyDialog.hpp"
#include "UniqueLibs/git/runtime/gitRuntime.hpp"
#include <QCryptographicHash>
#include <QProgressDialog>
#include <QStandardPaths>

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include <QLineEdit>
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/git/core/gitProvider.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/archive/creationDialog.hpp"
#include "UniqueLibs/archive/creationJob.hpp"
#include "HyperCommanderUpdater/updateController.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/materializedContent.hpp"
#include "commonLibs/storage/entryIndex.hpp"
#include "commonLibs/operations/remotePath.hpp"
#include "commonLibs/columns/columnProfileStorage.hpp"

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <QStylePainter>
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DriveButton.h>
#include <fmwidgets/PanelStatusBar.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>
#include <QWinEventNotifier>
#include <QPainter>
#include <QTabBar>
#include <fmwidgets/LabelTone.h>
#include <QScopeGuard>

namespace git = hc::git;
namespace gui = hc::git::ui;
using Reader = std::shared_ptr<hc::storage::IStorageProvider>;
using Repo = std::shared_ptr<git::Repository>;

namespace
{
    // 공용 패널의 크기와 테마 토큰을 유지하면서 커밋 띠에 필요한 선과 이름표만 그린다.
    class Strip final : public QWidget
    {
    public:
        using QWidget::QWidget;
    private:
        void paintEvent(QPaintEvent*) override
        {
            const auto& Colors = fm::style::themeColorsFor(this);
            QPainter Painter(this);
            Painter.fillRect(rect(), Colors[fm::style::Token::Win]);
            Painter.fillRect(0, 0, width(), 1, Colors[fm::style::Token::Line]);
        }
    };

    class ReadOnlyBadge final : public QWidget
    {
    public:
        using QWidget::QWidget;
        QSize sizeHint() const override { return QSize(fontMetrics().horizontalAdvance(accessibleName()) + 16, 16); }
    private:
        void paintEvent(QPaintEvent*) override
        {
            const auto& Colors = fm::style::themeColorsFor(this);
            QPainter Painter(this);
            Painter.setRenderHint(QPainter::Antialiasing);
            Painter.setPen(Qt::NoPen);
            Painter.setBrush(Colors[fm::style::Token::AccentSoft]);
            Painter.drawRoundedRect(rect(), 8, 8);
            Painter.setPen(Colors[fm::style::Token::Fg]);
            Painter.drawText(rect(), Qt::AlignCenter, accessibleName());
        }
    };

    class BranchButton final : public fm::ui::Button
    {
    public:
        explicit BranchButton(QWidget* Owner) : Button(Owner)
        {
            setCompact(true);
            setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        }
        QSize sizeHint() const override
        {
            const auto Status = property("detail").toString();
            const auto Name = QString(text()).replace("&&", "&");
            const int Suffix = Status.isEmpty() ? 0 : QFontMetrics(normalFont()).horizontalAdvance(Status) + 8;
            const int Label = qMin(220, QFontMetrics(direct() ? normalFont() : font()).horizontalAdvance(Name));
            return {qMax(64, Label + Suffix + (direct() ? 42 : 58)), 24};
        }
        QSize minimumSizeHint() const override { return {qMin(78, sizeHint().width()), 24}; }
    private:
        QFont normalFont() const { auto Font = font(); Font.setWeight(QFont::Normal); return Font; }
        bool direct() const { return property("read").toBool() || (property("setup").toBool() && !property("trust").toBool()); }
        void paintEvent(QPaintEvent*) override
        {
            using fm::style::Token;
            const auto& Colors = fm::style::themeColorsFor(this);
            QStylePainter Painter(this);
            QStyleOptionButton Option;
            initStyleOption(&Option);
            Option.text.clear();
            Option.icon = {};
            Painter.drawControl(QStyle::CE_PushButton, Option);
            const auto Status = property("detail").toString();
            const auto Name = QString(text()).replace("&&", "&");
            const bool Trust = property("trust").toBool();
            const bool Muted = direct() && !Trust;
            fm::style::paintMenuIcon(&Painter, Trust ? u"lock" : u"branch", QRectF(8, (height() - 16) / 2, 16, 16), Colors[Muted ? Token::Fg2 : Token::Fg]);
            Painter.setPen(Colors[Muted ? Token::Fg2 : Token::Fg]);
            Painter.setFont(Muted ? normalFont() : font());
            auto Area = rect().adjusted(32, 0, direct() ? -8 : -24, 0);
            const auto Metrics = Painter.fontMetrics();
            const int Suffix = Status.isEmpty() ? 0 : QFontMetrics(normalFont()).horizontalAdvance(Status) + 8;
            const int NameWidth = qMin(Area.width(), qMax(qMin(160, Metrics.horizontalAdvance(Name)), Area.width() - Suffix));
            const auto Shown = Metrics.elidedText(Name, Qt::ElideMiddle, NameWidth);
            Painter.drawText(Area, Qt::AlignLeft | Qt::AlignVCenter, Shown);
            if (!Status.isEmpty()) {
                Area.setLeft(Area.left() + Metrics.horizontalAdvance(Shown) + 8);
                Painter.setFont(normalFont());
                Painter.setPen(Colors[Token::Fg2]);
                Painter.drawText(Area, Qt::AlignLeft | Qt::AlignVCenter, Painter.fontMetrics().elidedText(Status, Qt::ElideRight, Area.width()));
            }
            if (!direct()) fm::style::paintGlyph(&Painter, fm::style::Glyph::ChevronDown,
                QRectF(width() - 18, height() / 2 - 5, 10, 10), Colors[Token::Fg2]);
        }
    };

    QString RebaseProgress(const QString& Directory, bool Merge)
    {
        const auto Number = [&](const QString& FileName) {
            const auto Path = Directory + '/' + FileName;
            const QFileInfo FileInfo(Path);
            if (!FileInfo.isFile() || FileInfo.isSymLink() || FileInfo.size() > 16) return 0;
            QFile File(Path);
            bool Ok = false;
            const auto Value = File.open(QIODevice::ReadOnly) ? File.read(17).trimmed().toInt(&Ok) : 0;
            return Ok && Value > 0 ? Value : 0;
        };
        const auto Current = Number(Merge ? "msgnum" : "next");
        const auto Total = Number(Merge ? "end" : "last");
        return Current && Current <= Total ? QObject::tr("리베이스 %1 / %2").arg(Current).arg(Total) : QObject::tr("리베이스 중");
    }

    // 수신자가 사라지면 콜백도 함께 끊긴다. 작업에는 QObject 포인터를 넘기지 않는다.
    template<class Work, class Done> void Background(QObject* Owner, Work Run, Done Finish)
    {
        using Value = std::invoke_result_t<Work>;
        auto* Watch = new QFutureWatcher<Value>(Owner);
        QObject::connect(Watch, &QFutureWatcher<Value>::finished, Owner, [Watch, Finish = std::move(Finish)]() mutable {
            Watch->deleteLater();
            if (!Watch->isCanceled()) Finish(Watch->result());
        });
        Watch->setFuture(QtConcurrent::run(std::move(Run)));
    }

    hc::columns::ColumnProfile ProfileFor(bool Changed, const QString& Label, const QByteArray& Peer);

    QString WithKey(const QString& Text, const QString& Id);

    bool InsideWorkTree(const QString& Path, const QString& Root)
    {
        if (Path.isEmpty() || Root.isEmpty()) return false;
        const auto Name = QDir::cleanPath(QDir::fromNativeSeparators(Path));
        const auto Base = QDir::cleanPath(QDir::fromNativeSeparators(Root));
        return Name.compare(Base, Qt::CaseInsensitive) == 0 ||
            Name.startsWith(Base.endsWith('/') ? Base : Base + '/', Qt::CaseInsensitive);
    }

    QString Label(const git::Location& At)
    {
        const auto Recent = git::RepositoryRegistry::Shared().Opened(At.repository_, At.commit_);
        return Recent && !Recent->label_.isEmpty() ? Recent->label_ : git::ShortId(At.commit_);
    }

    QString WorkDirectory(const git::RepositoryInfo& Info, const QByteArray& Path)
    {
        if (Info.bare_) return {};
        QString Directory = Info.workTree_;
        for (const auto& Part : Path.split('/')) {
            const auto Name = QString::fromUtf8(Part);
            if (Part.isEmpty() || Name.toUtf8() != Part || Name.contains('\\') || Name.contains(':') || Name == "..") break;
            const auto Child = QDir(Directory).filePath(Name);
            if (!QFileInfo(Child).isDir()) break;
            Directory = Child;
        }
        return QDir::toNativeSeparators(Directory);
    }

    QDir CompareRoot()
    {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/git-compare");
    }

    struct Prepared
    {
        Repo repository_;
        git::Commit commit_;
        git::Location at_;
        QString work_, trustRoot_;
        std::string error_;
    };

    class GitView final : public CViewT
    {
    public:
        explicit GitView(QWidget* Content, bool Quick = false)
        {
            viewMode_ = Quick ? VM_DETAIL : VM_SYSTEM;
            setObjectName(Quick ? "hc.git.preview" : "hc.git.page");
            auto* Layout = new QVBoxLayout(this);
            Layout->setContentsMargins(0, 0, 0, 0);
            Layout->addWidget(Content);
            setFocusProxy(Content);
            // 페이지가 검색 결과에 맞춰 자식을 교체하므로 현재 이 탭에 속한 위젯만 골라 처리한다.
            qApp->installEventFilter(this);
            connect(qApp, &QApplication::focusChanged, this, [this](QWidget* Before, QWidget* After) {
                if (After && isAncestorOf(After) && (!Before || !isAncestorOf(Before))) emit sig_NotifyViewActivated();
            });
        }
        bool eventFilter(QObject* Watched, QEvent* Event) override
        {
            if (Event->type() != QEvent::KeyPress && Event->type() != QEvent::ShortcutOverride) return false;
            auto* Widget = qobject_cast<QWidget*>(Watched);
            if (!Widget || (Widget != this && !isAncestorOf(Widget)) || Widget->window() != window() || !isVisible()) return false;
            auto* Key = static_cast<QKeyEvent*>(Event);
            auto* Manager = TyStCommandMgr::GetInstance();
            const auto Id = hc::ui::ShortcutCommand(*Key, Manager->Retrieve());
            if (Id.isEmpty()) return false;
            // 창의 단축키만 막고, 일반 파일 키는 현재 위젯에 먼저 보낸다.
            if (Event->type() == QEvent::ShortcutOverride) { Event->accept(); return true; }
            const bool Global = hc::ui::IsSystemViewGlobalCommand(Id);
            if (qobject_cast<QLineEdit*>(Widget)) {
                const bool Printable = !(Key->modifiers() & (Qt::AltModifier | Qt::ControlModifier | Qt::MetaModifier))
                    && !Key->text().isEmpty() && Key->text().front().isPrint();
                if (Printable || (!Global && !Id.startsWith("hc.git."))) return false;
            }
            if (auto* Page = qobject_cast<gui::Page*>(focusProxy()); Page && Page->CanExecute(Id)) {
                Page->Execute(Id);
                return true;
            }
            if (!Global) return false;
            Manager->ProcessKeyPressEvent(this, Key, {});
            return true;
        }
        void keyPressEvent(QKeyEvent* Key) override
        {
            // 대화 상자 밖의 일반 단추는 Enter를 무시한다. Space는 단추가 직접 처리한다.
            if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) {
                auto* Button = qobject_cast<QAbstractButton*>(QApplication::focusWidget());
                if (Button && isAncestorOf(Button) && !(Key->modifiers() & ~Qt::KeypadModifier)) {
                    Button->click();
                    Key->accept();
                    return;
                }
            }
            // 자식이 쓰지 않은 파일 명령이 뒤의 파일 목록으로 넘어가지 않게 여기서 끝낸다.
            if (!hc::ui::ShortcutCommand(*Key, TyStCommandMgr::GetInstance()->Retrieve()).isEmpty()) Key->accept();
            else CViewT::keyPressEvent(Key);
        }
        void EnsureKeyboardFocusOnView() const override
        {
            if (auto* Page = qobject_cast<gui::Page*>(focusProxy())) Page->FocusContent();
            else if (focusProxy()) focusProxy()->setFocus();
        }
    };
    gui::DiffView* Diff(CViewT* View)
    {
        return dynamic_cast<GitView*>(View) ? qobject_cast<gui::DiffView*>(View->focusProxy()) : nullptr;
    }

    QJsonObject Settings()
    {
        return hc::settings::AppSettings().Read(hc::settings::Section::General).toObject().value("git").toObject(hc::defaults::Git());
    }
}

// 모델이 탭과 함께 반대편으로 옮겨져도 커밋과 조회 중단 권한은 모델에 남는다.
class GitSession final : public QObject
{
public:
    explicit GitSession(CFSModel* Model) : QObject(Model) { setObjectName("hc.git.session"); }
    ~GitSession() override { stop_.request_stop(); columns_.request_stop(); }
    static GitSession* For(CFSModel* Model)
    {
        return Model ? dynamic_cast<GitSession*>(Model->findChild<QObject*>("hc.git.session", Qt::FindDirectChildrenOnly)) : nullptr;
    }
    Prepared data_;
    std::stop_source stop_, columns_;
    QByteArray branch_, newer_, ignored_, peer_;
    // 짝이던 탭과, 함께 이동을 끈 상대 탭. 탭을 오가다 다시 마주 보면 같은 짝과 선택을 되살린다.
    QString peerTab_, apart_;
    QString label_, name_, lastPath_;
    bool changed_ = false, following_ = false, publishing_ = false, recorded_ = false, chosen_ = false;
    std::optional<hc::columns::ColumnProfile> origin_;
    QJsonObject originView_;
    int untracked_ = 0;
    QList<git::Change> changes_;
    gui::DiffRequest sides_;
    std::optional<QList<git::Change>> workChanges_;
    int workUntracked_ = 0;
    bool parentComparison_ = false;
    QPointer<GitPanel> owner_;
    GitPanel* controller() const { return owner_.data(); }
    bool readingBranch_ = false, branchAgain_ = false;
    quint64 move_ = 0, trustCheck_ = 0;
    bool comparing_ = false, rechecking_ = false, recheckAgain_ = false, rereadWork_ = false;
    std::optional<QByteArray> pendingFolder_;
    std::optional<hc::columns::ColumnDefinition> hiddenComparison_;
    QPersistentModelIndex pendingPreview_;
};

GitPanel::GitPanel(CmpPanel* Panel) : QObject(Panel), panel_(Panel)
{
    auto* Controls = Panel->path_->parentWidget();
    repository_ = new BranchButton(Panel->ui.frmHDR);
    repository_->setObjectName("hc.git.repository");
    repository_->hide();
    Panel->ui.horizontalLayout->insertWidget(0, repository_);
    connect(repository_, &QPushButton::clicked, this, [this] {
        emit panel_->sig_NotifyPanelActivated();
        if (auto* Menu = panel_->drive_->menu()) Menu->popup(repository_->mapToGlobal(repository_->rect().bottomLeft()));
    });
    auto* Branch = new BranchButton(Controls);
    Branch->setCompact(true);
    branch_ = Branch;
    branch_->setObjectName("hc.git.branch");
    branch_->hide();
    auto* Header = static_cast<QHBoxLayout*>(Controls->layout());
    Header->insertWidget(Header->indexOf(Panel->historyButton_), Branch);
    probe_ = new QTimer(this);
    probe_->setSingleShot(true);
    connect(probe_, &QTimer::timeout, this, [this] { probe(false); });
    connect(branch_, &QPushButton::clicked, this, [this] {
        emit panel_->sig_NotifyPanelActivated();
        if (branch_->property("read").toBool()) probe(true);
        else if (branch_->property("setup").toBool()) Execute("hc.git.history");
        else branchMenu();
    });
    band_ = new Strip(Panel);
    band_->setObjectName("hc.git.band");
    auto* Row = new QHBoxLayout(band_);
    Row->setContentsMargins(9, 4, 8, 4);
    Row->setSpacing(8);
    auto* Badge = new ReadOnlyBadge(band_);
    Badge->setAccessibleName(tr("읽기 전용"));
    Badge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    Badge->setObjectName("hc.git.readOnly");
    readOnly_ = Badge;
    Row->addWidget(readOnly_);
    summary_ = fm::ui::labelTone(new QLabel(band_), fm::style::Token::Fg2);
    summary_->setObjectName("hc.git.summary");
    summary_->setTextFormat(Qt::PlainText);
    summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    Row->addWidget(summary_, 1);
    const auto Button = [&](const QString& Name, const QString& Title, const QString& Id) {
        auto* B = new fm::ui::Button(band_);
        B->setText(Title);
        B->setCompact(true);
        B->setObjectName("hc.git." + Name);
        Row->addWidget(B);
        connect(B, &QPushButton::clicked, this, [this, Id] {
            emit panel_->sig_NotifyPanelActivated();
            Execute("hc.git." + Id);
        });
        return B;
    };
    change_ = Button("changedOnly", tr("달라진 파일만(&D)"), "changedOnly");
    change_->setCheckable(true);
    latest_ = Button("latest", tr("최신으로 이동(&N)"), "latestCommit");
    keep_ = Button("keep", tr("이대로 두기(&K)"), "keep");
    link_ = Button("link", tr("함께 이동(&L)"), "linkPanels");
    link_->setCheckable(true);
    compare_ = Button("compare", tr("양쪽 비교(&O)"), "compareSides");
    other_ = Button("open", tr("다른 커밋(&H)…"), "openCommit");
    more_ = Button("more", tr("더 보기(&M)"), "menu");
    static_cast<fm::ui::Button*>(more_)->setGlyph(fm::ui::glyph::More);
    move_ = Button("relocate", tr("저장소 위치 고르기(&F)…"), "relocate");
    Panel->ui.verticalLayout->insertWidget(3, band_);
    band_->hide();
    connect(&git::RepositoryRegistry::Shared(), &git::RepositoryRegistry::sigChanged, this, [this] {
        // 초기 읽기도 비동기이므로 메뉴가 이미 떠 있으면 목록과 복원 대기 중인 제목을 다시 만든다.
        if (auto* Locations = panel_->drive_->menu(); Locations && Locations->isVisible()) emit Locations->aboutToShow();
        for (int I = 0; I < panel_->vecTabStates.size(); ++I) {
            const auto& State = panel_->vecTabStates[I];
            if (!State || State->SystemView || State->QuickView || !git::IsGit(State->workspace_.location_)) continue;
            Title(I, State->workspace_.location_);
        }
        if (session()) panel_->syncPanelChrome();
    });
}

void GitPanel::ApplyChrome()
{
    // 경로와 도구 줄은 같은 크기 토큰을 사용한다. 글꼴을 바꿔도 한 줄 높이를 맞춘다.
    const auto& Colors = fm::style::themeColorsFor(panel_);
    const auto Font = Colors.isPaperFluent() ? fm::style::pixelFont(panel_->font(), 12) : panel_->font();
    band_->setFont(Font);
    auto Strong = Font;
    Strong.setWeight(QFont::DemiBold);
    branch_->setFont(Strong);
    repository_->setFont(Font);
    for (auto* Button : {change_, other_, more_, latest_, keep_, link_, compare_, move_}) {
        Button->setFont(Font);
        const int Width = Button->fontMetrics().size(Qt::TextShowMnemonic, Button->text()).width() + 18;
        if (Button != move_) Button->setFixedWidth(Width + (Button == more_ ? 24 : 0));
    }
    const auto Height = Colors.isPaperFluent() ? 24 : QWIDGETSIZE_MAX;
    for (auto* Button : {branch_, change_, other_, more_, latest_, keep_, link_, compare_, move_}) {
        Button->setMaximumHeight(Height);
        Button->setAutoDefault(false);
    }
}

void GitPanel::Initialize()
{
    static const bool Installed = [] {
        gui::SetSettingsSource(Settings);
        gui::SetKeySource([](const QString& Id) {
            return hc::ui::CommandKeys(TyStCommandMgr::GetInstance()->RetrieveForCommand(Id), Id).value(0);
        });
        (void)QtConcurrent::run([] {
            // 다른 인스턴스의 비교 창이 살아 있거나 확인할 수 없으면 그대로 둔다.
            const auto Root = CompareRoot();
            if (!Root.exists()) return;
            for (const auto& Temp : Root.entryInfoList({"hc-git-compare-??????"}, QDir::Dirs | QDir::NoSymLinks)) {
                if (Temp.isJunction() || Temp.isSymLink()) continue;
                const QDir Folder(Temp.absoluteFilePath());
                QFile Marker(Folder.filePath(".hc-owner"));
                if (!Marker.open(QIODevice::ReadOnly)) continue;
                const auto Pid = Marker.read(16).toUInt();
                Marker.close();
                if (!Pid) continue;
                const auto Process = OpenProcess(SYNCHRONIZE, FALSE, Pid);
                const bool Finished = Process ? WaitForSingleObject(Process, 0) == WAIT_OBJECT_0 : GetLastError() == ERROR_INVALID_PARAMETER;
                if (Process) CloseHandle(Process);
                if (!Finished) continue;
                for (const auto& Side : {QStringLiteral("0"), QStringLiteral("1")}) {
                    const QFileInfo Child(Folder.filePath(Side));
                    if (Child.isSymLink() || Child.isJunction() || !Child.isDir()) continue;
                    const QDir Contents(Child.absoluteFilePath());
                    for (const auto& File : Contents.entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::Hidden)) {
                        if (File.isSymLink()) continue;
                        QFile::setPermissions(File.absoluteFilePath(), QFile::ReadOwner | QFile::WriteOwner);
                        QFile::remove(File.absoluteFilePath());
                    }
                    Folder.rmdir(Side);
                }
                Marker.remove();
                Root.rmdir(Temp.fileName());
            }
        });
        return true;
    }();
    Q_UNUSED(Installed);
    const auto Density = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["filePanel"].toObject()["density"].toString();
    gui::SetDensity(Density == "compact" ? gui::Density::Compact : Density == "relaxed" ? gui::Density::Relaxed : gui::Density::Normal);
    (void)git::RepositoryRegistry::Shared();
}

CmpPanel* GitPanel::other() const
{
    const auto* Set = CPanelSet::Owner(panel_);
    return Set ? Set->Target(panel_) : nullptr;
}

CViewT* GitPanel::Preview() const { return preview_; }

QString GitPanel::frontTab() const
{
    const auto State = panel_->retrieveFocusState();
    return State ? State->workspace_.id_ : QString{};
}

CmpPanel* GitPanel::partner() const
{
    const auto* Set = CPanelSet::Owner(panel_);
    if (!Set || Set->Count() < 3) return other();
    const auto* Git = pair_ && CPanelSet::Owner(pair_) == Set ? pair_->Git() : nullptr;
    return Git && Git->pair_ == panel_ && pairTab_ == frontTab() && Git->pairTab_ == Git->frontTab() ? pair_.data() : nullptr;
}

// 셋 이상일 때 새로 마주 볼 패널. 이미 다른 패널과 짝인 곳은 건드리지 않는다.
CmpPanel* GitPanel::candidate() const
{
    const auto* Set = CPanelSet::Owner(panel_);
    const auto* Here = session();
    if (!Set || !Here) return nullptr;
    const auto Free = [](CmpPanel* Panel) { return Panel && Panel->Git() && Panel->Git()->session() && !Panel->Git()->partner(); };
    if (!Here->peerTab_.isEmpty())
        for (auto* Panel : Set->Panels())
            if (Panel != panel_ && Free(Panel) && Panel->Git()->frontTab() == Here->peerTab_) return Panel;
    auto* Next = other();
    return Free(Next) ? Next : nullptr;
}

// 짝을 양쪽에서 함께 푼다. 상대가 그새 다른 짝을 맺었으면 그대로 둔다.
void GitPanel::unpair()
{
    const auto Held = std::exchange(pair_, {});
    pairTab_.clear();
    auto* Git = Held ? Held->Git() : nullptr;
    if (!Git || Git->pair_ != panel_) return;
    Git->pair_.clear();
    const auto Tab = std::exchange(Git->pairTab_, {});
    auto* There = Git->session();
    if (!There || Tab != Git->frontTab() || There->peer_.isEmpty()) return;
    There->peer_.clear();
    Git->refreshColumns(There, There->changed_);
    Held->syncPanelChrome();
    emit Held->sigTerminalChanged();
}

GitPanel* GitPanel::beside() const
{
    auto* Peer = other();
    return (Peer ? Peer : panel_)->Git();
}

CmpPanel* GitPanel::previewPanel() const
{
    const auto* Set = preview_ ? CPanelSet::Owner(panel_) : nullptr;
    if (!Set) return nullptr;
    for (auto* Panel : Set->Shown())
        if (Panel != panel_ && Panel->GetFocusView(Panel->CurrentTabIndex()) == preview_) return Panel;
    return nullptr;
}

CFSModel* GitPanel::model() const
{
    const auto State = panel_->retrieveFocusState();
    return State ? static_cast<CFSModel*>(State->Model) : nullptr;
}

GitSession* GitPanel::session() const
{
    const auto State = panel_->retrieveFocusState();
    if (!State || State->SystemView || !State->Model) return nullptr;
    return State->Model->property("hc.git.columns").toBool() ? GitSession::For(static_cast<CFSModel*>(State->Model)) : nullptr;
}

void GitPanel::notice(const QString& Text) const
{
    if (auto* Window = qobject_cast<QMainWindow*>(panel_->window())) Window->statusBar()->showMessage(Text, 6500);
}

void GitPanel::Navigate(int Index, const QString& Address, bool Nearest, bool Following)
{
    const auto Target = git::ParseLocation(Address);
    if (!Target || !Target->folder_) { notice(tr("커밋 폴더 주소를 확인하십시오.")); return; }
    const auto State = panel_->vecTabStates.value(Index);
    if (!State || !State->Model) return;
    auto* Model = static_cast<CFSModel*>(State->Model);
    if (auto* Old = GitSession::For(Model)) {
        const auto& Current = Old->data_.at_;
        // 상대의 비교 목록을 일반 커밋으로 다시 여는 중에는 가장 최근의 이동만 남긴다.
        if (Following && Old->following_ && Current.repository_ == Target->repository_ && Current.commit_ == Target->commit_ &&
            (!Old->data_.repository_ || Model->IsLoading())) {
            Old->pendingFolder_ = Target->path_;
            return;
        }
        const auto Move = ++Old->move_;
        if (Old->data_.repository_ && Current.repository_ == Target->repository_ && Current.commit_ == Target->commit_ &&
            Model->GetRoot() && !Model->GetRoot()->property("hc.git.changed").toBool() && !Model->HasPlaceholder() &&
            git::IsGit(Model->WorkspaceLocation()) && !opening_) {
            // 같은 커밋은 공급자를 유지한다. 늦게 끝난 상위 폴더 탐색은 새 이동을 따라잡지 못하게 한다.
            auto Apply = [Old, Model, Move, Following](const git::Location& At) {
                if (Move != Old->move_ || !Old->controller() || (Following && !Old->controller()->linked_)) return;
                Old->following_ = Following;
                auto Root = At;
                Root.path_.clear();
                Model->SetCurrentPath(git::Address(At).mid(git::Address(Root).size() - 1).replace('/', '\\'));
                Model->Refresh();
            };
            if (!Nearest || Target->path_.isEmpty()) Apply(*Target);
            else Background(Old, [Repo = Old->data_.repository_, At = *Target, Token = Old->stop_.get_token()]() mutable {
                git::OperationContext Context;
                Context.stopToken_ = Token;
                while (!At.path_.isEmpty() && !Token.stop_requested()) {
                    auto Item = Repo->Entry(At.commit_, At.path_, Context);
                    if (Item.HasValue() && Item.Value().kind_ == git::TreeKind::Folder) break;
                    At = *git::ParentOf(At);
                }
                return At;
            }, Apply);
            return;
        }
        SaveColumns(Model, static_cast<CGridView*>(State->View));
        if (Old->origin_) static_cast<CGridView*>(State->View)->ApplyColumnProfile(*Old->origin_, CGridView::ApplyReason::Sync);
        delete Old;
    }
    const auto Ticket = QUuid::createUuid().toString();
    Model->setProperty("hc.workspaceProvider", {});
    Model->setProperty("hc.workspaceNativeRoot", {});
    // SetPlaceholder가 이전 이동의 티켓을 취소하므로 그 뒤에 발급한다.
    Model->SetPlaceholder(git::ToLocator(*Target), tr("커밋을 여는 중…"), true);
    Model->setProperty("hc.restoreTicket", Ticket);
    auto* Session = new GitSession(Model);
    Session->owner_ = this;
    Session->data_.at_ = *Target;
    Session->originView_ = static_cast<CGridView*>(State->View)->CaptureWorkspaceView();
    Session->origin_ = static_cast<CGridView*>(State->View)->ColumnProfile();
    Model->setProperty("hc.git.columns", true);
    Model->setProperty("hc.git.values", {});
    Model->setProperty("hc.git.originView", Session->originView_);
    Session->following_ = Following;
    Session->label_ = Label(*Target);
    const auto Saved = State->workspace_.view_.value("gitDisplay").toObject();
    if (Saved["id"].toString() == Target->repository_) {
        Session->name_ = Saved["name"].toString();
        Session->lastPath_ = Saved["path"].toString();
        if (Saved["commit"].toString().toLatin1() == Target->commit_ && Session->label_ == git::ShortId(Target->commit_))
            Session->label_ = Saved["label"].toString(Session->label_);
    }
    if (const auto Known = git::RepositoryRegistry::Shared().Find(Target->repository_)) {
        if (Session->name_.isEmpty()) Session->name_ = Known->name_;
        if (Session->lastPath_.isEmpty()) Session->lastPath_ = Known->path_;
    }
    if (opening_ && opening_->at_ == *Target) {
        Session->chosen_ = true;
        Session->label_ = opening_->label_.isEmpty() ? git::ShortId(Target->commit_) : opening_->label_;
        Session->branch_ = opening_->ref_;
    }
    // 주소 선택, 브랜치 갱신, 위치 재연결 모두 목록을 실제로 연 한 곳에서만 기록한다.
    connect(Model, &CFSModel::sigRefreshCompleted, Session, [Session, Model] {
        if (Session->recorded_ || !Session->data_.repository_ || !Model->CanUseSnapshot() ||
            Model->LastNavigationError() || Model->HasPlaceholder()) return;
        const auto& At = Session->data_.at_;
        const auto Here = git::ParseLocation(Model->WorkspaceLocation());
        if (!Here || At.repository_ != Here->repository_ || At.commit_ != Here->commit_) return;
        Session->recorded_ = git::RepositoryRegistry::Shared().NoteOpened(At.repository_,
            {At.commit_, Session->label_, Session->branch_, QDateTime::currentDateTimeUtc()});
    });
    Model->setProperty("hc.git.display", QJsonObject{{"id", Target->repository_}, {"name", Session->name_},
        {"path", Session->lastPath_}, {"label", Session->label_}, {"commit", QString::fromLatin1(Target->commit_)}});
    Title(Index, git::ToLocator(*Target));
    panel_->syncPanelChrome();
    Background(Session, [At = *Target, Options = Settings(), Nearest, Token = Session->stop_.get_token()
#ifdef QT_TESTLIB_LIB
        , TestRoot = Model->property("hc.git.testTrustRoot").toString()
#endif
    ]() mutable {
        git::OperationContext Context;
        Context.stopToken_ = Token;
        Prepared Result;
        Result.at_ = At;
#ifdef QT_TESTLIB_LIB
        if (!TestRoot.isEmpty()) {
            Result.trustRoot_ = TestRoot;
            if (!git::RepositoryRegistry::Shared().IsTrusted(TestRoot)) { Result.error_ = git::code::Untrusted; return Result; }
        }
#endif
        auto Opened = git::Repository::OpenId(At.repository_, Options, Context);
        if (!Opened.HasValue()) {
            Result.error_ = Opened.Failure().code_;
            if (Result.error_ == git::code::Untrusted) Result.trustRoot_ = QString::fromStdString(Opened.Failure().nativePath_);
            return Result;
        }
        auto Repository = Opened.Value();
        const auto& Info = Repository->Info();
        const auto Root = Info.bare_ ? Info.gitDirectory_ : Info.workTree_;
        if (const auto Candidate = git::FindCandidate(Root, true); Candidate && Candidate->ownedByOther_) Result.trustRoot_ = Root;
        auto Commit = Repository->Read(At.commit_, Context);
        if (!Commit.HasValue()) { Result.error_ = Commit.Failure().code_; return Result; }
        while (Nearest && !At.path_.isEmpty() && !Token.stop_requested()) {
            auto Item = Repository->Entry(At.commit_, At.path_, Context);
            if (Item.HasValue() && Item.Value().kind_ == git::TreeKind::Folder) break;
            At = *git::ParentOf(At);
        }
        Result.at_ = At;
        Result.work_ = WorkDirectory(Repository->Info(), At.path_);
        Result.repository_ = Repository;
        Result.commit_ = Commit.Value();
        return Result;
    }, [Session, Model, Ticket](Prepared Result) {
        auto* Owner = Session->controller();
        if (!Owner) return;
        if (Model->property("hc.restoreTicket") != Ticket) return;
        Session->data_ = Result;
        if (!Result.trustRoot_.isEmpty()) {
            // 신뢰가 필요한 탭만 다시 검사한다. 최근 커밋 저장도 같은 등록부의 변경 신호를 보낸다.
            auto Check = [Session, Model] {
                const auto Generation = ++Session->trustCheck_;
                Background(Session, [Root = Session->data_.trustRoot_] {
                    return git::RepositoryRegistry::Shared().IsTrusted(Root);
                }, [Session, Model, Generation](bool Trusted) {
                    auto* Current = Session->controller();
                    if (!Current || Session->trustCheck_ != Generation || Trusted != (Session->data_.error_ == git::code::Untrusted)) return;
                    const auto Address = git::Address(Session->data_.at_);
                    for (int Index = 0; Index < Current->panel_->vecTabStates.size(); ++Index) {
                        if (Current->panel_->vecTabStates[Index]->Model != Model) continue;
                        Session->data_.repository_.reset();
                        Current->Navigate(Index, Address);
                        break;
                    }
                });
            };
            connect(&git::RepositoryRegistry::Shared(), &git::RepositoryRegistry::sigChanged, Session, Check);
            Check();
        }
        const auto& At = Result.at_;
        if (!Result.repository_) {
            const auto Message = Result.error_ == git::code::CommitMissing ? tr("이 저장소에 해당 커밋이 없습니다.")
                : tr("커밋 폴더를 다시 열지 못했습니다");
            // 주소와 탭을 보존해야 사용자가 옮겨진 저장소의 위치를 다시 지정할 수 있다.
            Model->setProperty("hc.restoreTicket", {});
            emit Model->sigChangedDirectory(git::Address(At));
            emit Model->sigNavigationFailed(Message);
            emit Model->sigRefreshCompleted();
            for (const auto& Tab : Owner->panel_->vecTabStates) if (Tab->Model == Model && Tab->View)
                static_cast<CGridView*>(Tab->View)->ApplyColumnProfile(ProfileFor(false, Session->label_, {}), CGridView::ApplyReason::Sync);
            if (Owner->session() == Session) {
                Owner->panel_->syncPanelChrome();
                emit Owner->panel_->sigTerminalChanged();
            }
            return;
        }
        auto Root = At;
        Root.path_.clear();
        if (!Session->chosen_) {
            Session->label_ = Label(At);
            if (const auto Recent = git::RepositoryRegistry::Shared().Opened(At.repository_, At.commit_))
                Session->branch_ = Recent->ref_;
        }
        const auto& Info = Result.repository_->Info();
        Session->name_ = Info.name_;
        Session->lastPath_ = Info.bare_ ? Info.gitDirectory_ : Info.workTree_;
        Model->setProperty("hc.git.display", QJsonObject{{"id", At.repository_}, {"name", Session->name_},
            {"path", Session->lastPath_}, {"label", Session->label_}, {"commit", QString::fromLatin1(At.commit_)}});
        Model->SetProviderEnabled(true);
        Model->ClearPlaceholder();
        Model->SetRoot(nsHC::TySpFileSystem(new nsHC::CFSPlugin(git::ToLocator(Root), git::MakeProvider(Result.repository_, At.commit_), {})));
        Model->SetCurrentPath(git::Address(At).mid(git::Address(Root).size() - 1).replace('/', '\\'));
        Model->Refresh();
        if (Session->branch_.startsWith("refs/heads/")) Owner->updateBranch(Session);
    });
}

void GitPanel::DirectoryChanged(CFSModel* Model, const hc::storage::Locator& Where)
{
    const auto Allowed = Model->property("hc.git.allowedRoot").toString();
    if (!Allowed.isEmpty() && !InsideWorkTree(QString::fromStdString(Where.root_), Allowed))
        Model->setProperty("hc.git.allowedRoot", {});
    auto* Session = GitSession::For(Model);
    if (!Session) return;
    const auto At = git::ParseLocation(Where);
    if (!At) {
        if (Model->GetRoot() && Model->GetRoot()->property("hc.git.mount").isValid()) {
            Session->columns_.request_stop();
            Model->setProperty("hc.git.columns", {});
            for (const auto& Tab : panel_->vecTabStates) if (Tab->Model == Model && Session->origin_)
                static_cast<CGridView*>(Tab->View)->ApplyColumnProfile(*Session->origin_, CGridView::ApplyReason::Sync);
            if (Model == model()) updatePeer();
            return;
        }
        refreshColumns(Session, false);
        delete Session;
        if (model() == Model) {
            linked_ = false;
            if (auto* Peer = partner(); Peer && Peer->Git()) Peer->Git()->linked_ = false;
            updatePeer();
        }
        return;
    }
    if (!Session->data_.repository_) return;
    Model->setProperty("hc.git.columns", true);
    if (std::exchange(Session->publishing_, false)) return;
    const auto Old = Session->data_.at_;
    Session->data_.at_ = *At;
    if (At->path_ != Old.path_) {
        Background(Session, [Info = Session->data_.repository_->Info(), Path = At->path_] { return WorkDirectory(Info, Path); },
            [Session, At](const QString& Directory) {
                if (Session->data_.at_ != *At) return;
                Session->data_.work_ = Directory;
                if (auto* Owner = Session->controller(); Owner && Owner->session() == Session) emit Owner->panel_->sig_NotifyCurrentDirectory(git::Address(*At));
            });
    }
    if (session() == Session) {
        const auto Pending = std::exchange(Session->pendingFolder_, {});
        const bool Following = std::exchange(Session->following_, false);
        updatePeer();
        if (Pending && linked_ && !Session->peer_.isEmpty() && *Pending != At->path_) {
            auto Latest = *At;
            Latest.path_ = *Pending;
            Navigate(panel_->CurrentTabIndex(), git::Address(Latest), true, true);
            return;
        }
        if (!Following && linked_ && !Session->peer_.isEmpty()) {
            auto* Peer = partner();
            auto* Partner = Peer && Peer->Git() ? Peer->Git()->session() : nullptr;
            if (!Partner) { linked_ = false; refreshColumns(Session, Session->changed_); return; }
            auto There = Partner->data_.at_;
            if (There.path_ != At->path_) {
                There.path_ = At->path_;
                Peer->Git()->Navigate(Peer->CurrentTabIndex(), git::Address(There), true, true);
            }
        }
    }
    refreshColumns(Session, Session->changed_);
}

bool GitPanel::TwoCommits() const
{
    const auto* Current = session();
    return Current && !Current->peer_.isEmpty();
}

QString GitPanel::WorkingDirectory() const
{
    const auto* Current = session();
    if (!Current) return {};
    if (TwoCommits() && Current->data_.repository_) return QDir::toNativeSeparators(Current->data_.repository_->Info().workTree_);
    return Current->data_.work_;
}

QString GitPanel::Note() const
{
    if (const auto* History = page()) return History->StatusRight();
    if (const auto State = panel_->retrieveFocusState(); State && Diff(State->QuickView)) return Diff(State->QuickView)->StatusLeft();
    const auto* Current = session();
    if (!Current) return {};
    if (!Current->data_.error_.empty()) return tr("커밋 폴더를 다시 열지 못했습니다");
    if (Current->changed_ && Current->parentComparison_) return tr("%1 → %2에서 바뀐 파일 %3개")
        .arg(Current->sides_.old_.label_, Current->sides_.new_.label_).arg(Current->changes_.size());
    if (TwoCommits()) return linked_ ? tr("양쪽 모두 읽기 전용 · 폴더를 옮기면 반대편도 같은 경로로 이동") : tr("양쪽 모두 읽기 전용");
    if (Current->changed_) return tr("%1과 지금 작업 폴더의 차이 %2개").arg(Current->label_).arg(Current->changes_.size());
    return tr("커밋 폴더는 읽기 전용 · Ctrl+C로 반대편 폴더에 꺼내기");
}

QString GitPanel::PlaceTitle(const hc::workspace::TabState& Tab, const GitSession* Current)
{
    const auto At = git::ParseLocation(Tab.location_);
    if (!At) return tr("커밋 폴더");
    auto LabelText = Current && Current->data_.at_.commit_ == At->commit_ ? Current->label_ : Label(*At);
    const auto Display = Tab.view_.value("gitDisplay").toObject();
    const bool Saved = !Current && Display["id"].toString() == At->repository_ && Display["commit"].toString().toLatin1() == At->commit_;
    if (Saved && LabelText == git::ShortId(At->commit_)) LabelText = Display["label"].toString(LabelText);
    if (Current && Current->changed_) return tr("%1과 차이").arg(LabelText);
    auto Name = git::DisplayPath(At->path_).section('/', -1);
    if (Name.isEmpty()) {
        const auto Known = git::RepositoryRegistry::Shared().Find(At->repository_);
        Name = Current && !Current->name_.isEmpty() ? Current->name_ : Known ? Known->name_ : tr("커밋");
        if (Saved) Name = Display["name"].toString(Name);
    }
    return Name + " @ " + LabelText;
}

void GitPanel::Title(int Index, const hc::storage::Locator& Where)
{
    const auto At = git::ParseLocation(Where);
    if (!At) return;
    const auto State = panel_->vecTabStates.value(Index);
    hc::workspace::TabState Place;
    Place.location_ = Where;
    if (State) Place.view_ = State->workspace_.view_;
    panel_->ui.tabWidget->setTabText(Index, PlaceTitle(Place, State && State->Model ? GitSession::For(static_cast<CFSModel*>(State->Model)) : nullptr));
    panel_->ui.tabWidget->setTabToolTip(Index, hc::ui::GitDisplay(git::Address(*At)));
}

void GitPanel::probe(bool Clicked)
{
    const auto Path = candidatePath_;
    if (Path.isEmpty()) return;
    if (Clicked && branch_->isVisible()) {
        if (branch_->property("read").toBool()) branch_->setText(tr("확인 중…"));
        else branch_->setProperty("detail", tr("확인 중…"));
        branch_->updateGeometry();
        branch_->update();
    }
    // 처음 목록을 읽고 정렬하는 중에는 저장소 검사도 디스크를 놓고 경쟁하지 않는다.
    if (!Clicked && model() && model()->IsLoading()) {
        probe_->start(150);
        return;
    }
    probeStop_.request_stop();
    probeStop_ = {};
    bool Network = false;
#ifdef QT_TESTLIB_LIB
    Network = model() && model()->property("hc.git.testNetwork").toBool();
#endif
    const QPointer<CFSModel> Tab(model());
    const auto Allowed = Tab ? Tab->property("hc.git.allowedRoot").toString() : QString{};
    Background(this, [Path, Clicked, Network, Allowed, Options = Settings(), Token = probeStop_.get_token()] {
        QString Text, Name, Detail, Root;
        // 연결되지 않은 드라이브의 종류를 확인하는 일도 UI에서 기다리지 않는다.
        const bool Allow = Clicked || Options["networkDrives"] == "auto" ||
            (Options["networkDrives"] != "never" && InsideWorkTree(Path, Allowed));
        if (!Allow && (Network || Path.size() < 2 || Path.at(1) != ':' ||
            GetDriveTypeW(reinterpret_cast<LPCWSTR>((Path.left(2) + "\\").utf16())) != DRIVE_FIXED)) {
            const bool Read = Options["networkDrives"] != "never";
            return std::make_tuple(Read ? tr("Git 상태 읽기") : QString{}, false, Name, Read, Detail, Root, false);
        }
        bool Setup = false, Trust = false;
        git::OperationContext Context;
        Context.stopToken_ = Token;
        if (const auto Candidate = git::FindCandidate(Path, Allow)) {
            Root = Candidate->bare_ ? Candidate->gitDirectory_ : Candidate->workTree_;
            Name = QFileInfo(Root).fileName();
            if (Candidate->ownedByOther_ && !git::RepositoryRegistry::Shared().IsTrusted(Root)) {
                Setup = Trust = true;
                Text = tr("Git 신뢰 확인");
            } else if (!git::FindProgram(Options, Context).program_.Usable()) {
                Setup = true;
                if (Options["acquire"] != "never") Text = tr("Git 준비");
            } else if (const auto Head = git::ReadHeadLabel(*Candidate, Allow)) {
                const auto& GitDir = Candidate->gitDirectory_;
                const auto Module = QDir::fromNativeSeparators(GitDir).section("/.git/modules/", -1);
                Text = Head->text_;
                if (QFileInfo::exists(GitDir + "/rebase-merge")) Detail = RebaseProgress(GitDir + "/rebase-merge", true);
                else if (QFileInfo::exists(GitDir + "/rebase-apply")) Detail = RebaseProgress(GitDir + "/rebase-apply", false);
                else if (QFileInfo::exists(GitDir + "/MERGE_HEAD")) Detail = tr("병합 중");
                else if (Head->unborn_) Detail = tr("첫 커밋 전");
                else if (Head->detached_ && QDir::fromNativeSeparators(GitDir).contains("/.git/modules/")) {
                    Detail = Text;
                    Text = Module;
                } else if (Head->detached_) Detail = tr("브랜치 없음");
            }
        }
        return std::make_tuple(Text, Setup, Name, false, Detail, Root, Trust);
    }, [this, Path, Clicked, Tab, Token = probeStop_.get_token()](const auto& Result) {
        if (!Tab || Tab != model() || Path != candidatePath_ || Token.stop_requested()) return;
        const auto& [Label, Setup, Name, Read, Detail, Root, Trust] = Result;
        if (Clicked && InsideWorkTree(Path, Root)) Tab->setProperty("hc.git.allowedRoot", Root);
        branch_->setText(QString(Label).replace("&", "&&"));
        branch_->setToolTip(Detail.isEmpty() ? Label : Label + " " + Detail);
        branch_->setProperty("root", Root);
        branch_->setProperty("detail", Detail);
        branch_->setProperty("trust", Trust);
        branch_->setProperty("name", Name);
        branch_->setProperty("setup", Setup);
        branch_->setProperty("read", Read);
        branch_->updateGeometry();
        branch_->update();
        branch_->setVisible(!Label.isEmpty());
        if (Clicked && Label.isEmpty()) notice(tr("이 폴더에서 Git 저장소를 찾지 못했습니다."));
    });
}

bool GitPanel::Sync()
{
    const auto State = panel_->retrieveFocusState();
    auto* Session = session();
    const bool Plain = State && !State->QuickView && !State->SystemView && !State->tool_ && !State->pending_;
    const auto Where = Plain && State->Model ? model()->WorkspaceLocation() : hc::storage::Locator{};
    const bool Local = Where.kind_ == hc::storage::LocatorKind::Local || Where.kind_ == hc::storage::LocatorKind::Smb;
    const auto Next = Local && !Where.root_.empty() ? QString::fromStdString(Where.root_) : QString{};
    if (Next != candidatePath_) {
        probe_->stop();
        probeStop_.request_stop();
        candidatePath_ = Next;
        if (!InsideWorkTree(Next, branch_->property("root").toString())) branch_->hide();
        if (!Next.isEmpty() && Settings()["branchButton"].toBool(true)) probe_->start(150);
    }
    const bool Commit = Plain && Session && !panel_->bare_ && !panel_->detailPane_;
    repository_->setVisible(Commit);
    panel_->drive_->setVisible(!Commit);
    band_->setVisible(Commit);
    if (State && (Page(State->SystemView) || Diff(State->QuickView)) && (!State->QuickView || Diff(State->QuickView))) {
        panel_->ui.frmHDR->hide();
        panel_->pathRow_->hide();
        Status();
        return true;
    }
    if (Plain && Session) {
        const auto& Data = Session->data_;
        const bool Failed = !Data.error_.empty();
        const bool Two = !Session->peer_.isEmpty();
        const bool Update = !Session->newer_.isEmpty();
        QString Text;
        readOnly_->setVisible(bool(Data.repository_));
        if (Failed) {
            Text = Data.error_ == git::code::CommitMissing ? tr("이 저장소에 해당 커밋이 없습니다.") :
                Data.error_ == git::code::Untrusted ? tr("이 저장소를 신뢰할지 확인해 주세요.") :
                Data.error_ == git::code::ProgramMissing || Data.error_ == git::code::ProgramOld ? tr("Git을 준비해야 합니다.") :
                Data.error_ == git::code::RepositoryMissing || Data.error_ == git::code::NotRepository ?
                    tr("저장소를 찾지 못했습니다") : tr("지금은 커밋 폴더를 읽을 수 없습니다. 다시 시도하십시오.");
            if (!Session->lastPath_.isEmpty()) Text += tr(" · 마지막 위치 %1").arg(QDir::toNativeSeparators(Session->lastPath_));
        }
        else if (!Data.repository_) Text = tr("커밋을 여는 중…");
        else if (Update) Text = tr("%1에 새 커밋이 생겼습니다").arg(Session->label_);
        else if (Session->changed_ && Session->parentComparison_) Text = tr("%1 → %2에서 바뀐 파일")
            .arg(Session->sides_.old_.label_, Session->sides_.new_.label_);
        else if (Session->changed_) Text = tr("기준 %1 → %2 · 추적하지 않는 파일 %3개는 빠짐")
            .arg(Session->sides_.old_.label_, Two ? Session->sides_.new_.label_ : tr("지금 파일")).arg(Session->untracked_);
        else Text = tr("%1 · %2 · %3").arg(Data.commit_.subject_, Data.commit_.author_,
            Data.commit_.committed_.toLocalTime().toString("yyyy-MM-dd HH:mm"));
        summary_->setText(Text);
        summary_->setToolTip(Text);
        change_->setVisible(!Failed && !Update && (!Two || Session->changed_));
        change_->setEnabled(Data.repository_ && (Session->changed_ || Two || !Data.repository_->Info().bare_));
        change_->setChecked(Session->changed_);
        latest_->setVisible(Update);
        keep_->setVisible(Update);
        link_->setVisible(Two && !Update);
        link_->setChecked(linked_);
        compare_->setVisible(Two && !Update && !Session->changed_);
        other_->setVisible(!Failed && !Update);
        more_->setVisible(!Failed && !Update && !Two);
        move_->setVisible(Failed);
        move_->setText(Data.error_ == git::code::ProgramMissing || Data.error_ == git::code::ProgramOld ||
            Data.error_ == git::code::Untrusted ? tr("Git 준비(&G)…") : tr("저장소 위치 고르기(&F)…"));
    }
    return false;
}

bool GitPanel::Header(const hc::storage::Locator& Where)
{
    const auto* Session = session();
    if (!Session || !git::IsGit(Where)) return false;
    auto At = Session->data_.at_;
    const auto Name = Session->name_.isEmpty() ? tr("Git") : Session->name_;
    panel_->drive_->setText(Name);
    repository_->setText(QString(Name).replace("&", "&&"));
    repository_->setToolTip(Name);
    const auto Parts = At.path_.split('/');
    At.path_.clear();
    QList<QPair<QString, QString>> Names{{Name, git::Address(At)},
        {hc::ui::GitRevision(Session->label_, At.commit_), git::Address(At)}};
    if (Session->changed_) Names.append({tr("달라진 파일"), git::Address(At)});
    else for (const auto& Part : Parts) {
        if (Part.isEmpty()) continue;
        At = git::ChildOf(At, Part, true);
        Names.append({git::DisplayPath(Part), git::Address(At)});
    }
    panel_->path_->SetBreadcrumbsEnabled(true);
    panel_->path_->SetNamedPath(QString::fromStdString(Where.root_), Names);
    Volume();
    return true;
}

bool GitPanel::Volume()
{
    auto* Session = session();
    if (!Session) return false;
    if (!Session->data_.error_.empty()) {
        panel_->ui.lblVolumeStatus->setText(tr("커밋 %1").arg(git::ShortId(Session->data_.at_.commit_)));
        return true;
    }
    panel_->ui.lblVolumeStatus->setText(Session->changed_
        ? tr("기준 %1 → %2").arg(Session->sides_.old_.label_, Session->sides_.new_.label_)
        : tr("커밋 %1 · 원격에 접속하지 않음").arg(git::ShortId(Session->data_.at_.commit_)));
    return true;
}

bool GitPanel::Status()
{
    const auto State = panel_->retrieveFocusState();
    if (!State || !panel_->status_) return false;
    auto* DiffView = Diff(State->QuickView);
    auto* History = page();
    if (!DiffView && !History) return false;
    const auto Left = DiffView ? DiffView->StatusLeft() : History->StatusLeft();
    panel_->ui.lblStatus->setText(Left);
    panel_->status_->setLeftText(Left);
    panel_->status_->setRightText(DiffView ? DiffView->StatusRight() : QString{});
    return true;
}

void GitPanel::updatePeer()
{
    auto* Here = session();
    const auto Facing = [Here](const CmpPanel* Panel) {
        const auto* There = Panel && Panel->Git() ? Panel->Git()->session() : nullptr;
        return Here && There && (Here->data_.repository_ || Here->following_) &&
            (There->data_.repository_ || There->following_) && Here->data_.at_.repository_ == There->data_.at_.repository_;
    };
    const auto* Set = CPanelSet::Owner(panel_);
    const bool Many = Set && Set->Count() > 2;
    auto* Peer = partner();
    bool Fresh = false;
    if (Many && !Facing(Peer)) {
        unpair();
        Peer = candidate();
        Fresh = Facing(Peer);
        if (!Fresh) Peer = nullptr;
    }
    if (!Peer || !Peer->Git()) {
        // 마주 볼 패널이 없어졌다. 상대 커밋을 남겨 두면 없는 쪽과 계속 비교한다.
        if (Here) Here->peer_.clear();
        linked_ = false;
        return;
    }
    auto* There = Peer->Git()->session();
    const bool Both = Facing(Peer);
    // 새로 마주 본 커밋끼리는 처음에 함께 이동한다. 하위 폴더 이동 중 사용자가 끈 상태는 보존한다.
    const bool Entering = Both && !Here->following_ && !There->following_ && Here->peer_.isEmpty() && There->peer_.isEmpty();
    if (Fresh) linked_ = Peer->Git()->linked_ = Here->apart_.isEmpty() || Here->apart_ != Peer->Git()->frontTab();
    else if (Entering) linked_ = Peer->Git()->linked_ = true;
    if (Both) {
        pair_ = Peer;
        Peer->Git()->pair_ = panel_;
        There->peerTab_ = pairTab_ = frontTab();
        Here->peerTab_ = Peer->Git()->pairTab_ = Peer->Git()->frontTab();
    }
    if (Here) Here->peer_ = Both ? There->data_.at_.commit_ : QByteArray{};
    const auto Next = Both ? Here->data_.at_.commit_ : QByteArray{};
    if (There && There->peer_ != Next) {
        There->peer_ = Next;
        Peer->Git()->refreshColumns(There, There->changed_);
        Peer->syncPanelChrome();
        emit Peer->sigTerminalChanged();
    }
}

void GitPanel::TabLeaving(const QString& Id)
{
    if (pairTab_ == Id) unpair();
    // 이동한 이력 탭과 다른 작업공간의 비교 화면을 연결한 채 두지 않는다.
    const auto View = std::exchange(preview_, {});
    auto* Set = View ? CPanelSet::Owner(View) : nullptr;
    auto* Peer = Set ? Set->PanelOf(View) : nullptr;
    if (!Peer) return;
    for (int I = 0; I < Peer->TabCount(); ++I)
        if (Peer->GetFocusView(I) == View.data()) {
            Peer->CloseQuickView(I);
            break;
        }
}

void GitPanel::Adopt(CFSModel* Model)
{
    if (auto* Session = GitSession::For(Model)) Session->owner_ = this;
}

void GitPanel::ReadFailed(CFSModel* Model, bool Missing)
{
    auto* Session = GitSession::For(Model);
    if (!Session || (!Session->data_.repository_ && !Missing)) return;
    Session->columns_.request_stop();
    Session->data_.repository_.reset();
    const auto Failure = Model->LastNavigationError();
    Session->data_.error_ = Missing ? git::code::RepositoryMissing : Failure && !Failure->code_.empty() ? Failure->code_ : git::code::Failed;
    Session->newer_.clear();
    Session->workChanges_.reset();
    Model->SetPlaceholder(git::ToLocator(Session->data_.at_), tr("커밋 폴더를 다시 열지 못했습니다"), true);
    if (session() == Session) {
        panel_->syncPanelChrome();
        emit panel_->sigTerminalChanged();
    }
}

void GitPanel::Refresh(RefreshReason Reason)
{
    const bool Command = Reason == RefreshReason::Command;
    if (Reason != RefreshReason::FileJob && !candidatePath_.isEmpty() && Settings()["branchButton"].toBool(true)) probe(false);
    for (const auto& Tab : panel_->vecTabStates) {
        auto* Model = static_cast<CFSModel*>(Tab->Model);
        auto* Current = GitSession::For(Model);
        if (!Current || !Current->data_.repository_) continue;
        if (Command || Current != session() || Model->IsLoading() || !Current->peer_.isEmpty() || Current->parentComparison_)
            Current->workChanges_.reset();
        if (Current != session()) continue;
        // 먼저 시작한 배경 비교가 지금 끝나더라도 그 결과를 다시 쓰지 않는다.
        if (Command) Current->rereadWork_ = true;
        // 여는 중 시작했던 조회가 아직 끝나지 않은 상태에서 F5를 누른 경우 마지막 요청을 한 번 더 읽는다.
        if (Current->readingBranch_) Current->branchAgain_ = true;
        else updateBranch(Current);
        if (!Command && !Model->IsLoading() && Current->peer_.isEmpty() && !Current->parentComparison_ && !Current->data_.repository_->Info().bare_)
            refreshColumns(Current, Current->changed_, true);
    }
}

void GitPanel::updateBranch(GitSession* Session)
{
    if (!Session->data_.repository_ || std::exchange(Session->readingBranch_, true)) return;
    Background(Session, [Repository = Session->data_.repository_, Ref = Session->branch_, Token = Session->stop_.get_token()] {
        if (!QFileInfo(Repository->Info().gitDirectory_).isDir()) return std::optional<QByteArray>{};
        QByteArray Id;
        if (Ref.startsWith("refs/heads/")) {
            git::OperationContext Context;
            Context.stopToken_ = Token;
            const auto Found = Repository->Lookup(QString::fromUtf8(Ref), Context);
            if (Found.HasValue() && Found.Value().commit_) Id = Found.Value().commit_->id_;
        }
        return std::optional<QByteArray>{Id};
    }, [Session](const std::optional<QByteArray>& Id) {
        Session->readingBranch_ = false;
        auto* Owner = Session->controller();
        if (!Owner) return;
        // 같은 새로 고침에서 목록 읽기가 먼저 실패해도 저장소가 사라진 이유를 구분한다.
        if (!Id) { Owner->ReadFailed(static_cast<CFSModel*>(Session->parent()), true); return; }
        if (!Session->data_.repository_) return;
        if (std::exchange(Session->branchAgain_, false)) { Owner->updateBranch(Session); return; }
        Session->newer_ = *Id == Session->data_.at_.commit_ || *Id == Session->ignored_ ? QByteArray{} : *Id;
        if (Owner->session() == Session) Owner->panel_->syncPanelChrome();
    });
}

void GitPanel::relocate()
{
    auto* Session = session();
    if (!Session) return;
    const auto At = Session->data_.at_;
    if (Session->data_.error_ == git::code::Untrusted || Session->data_.error_ == git::code::ProgramMissing
        || Session->data_.error_ == git::code::ProgramOld) {
        const auto Known = git::RepositoryRegistry::Shared().Find(At.repository_);
        if (Known) beside()->history(Known->path_);
        return;
    }
    auto* Dialog = new QFileDialog(panel_, tr("저장소 위치 고르기"));
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    Dialog->setObjectName("hc.git.relocateDialog");
    if (QGuiApplication::platformName() == "offscreen") Dialog->setOption(QFileDialog::DontUseNativeDialog);
    Dialog->setFileMode(QFileDialog::Directory);
    connect(Dialog, &QFileDialog::fileSelected, Session, [Session, At](const QString& Path) {
        Background(Session, [Path, At, Options = Settings()] {
            auto& Registry = git::RepositoryRegistry::Shared();
            const auto Known = Registry.Repositories();
            const auto Repo = git::Repository::Open(Path, Options, {});
            if (!Repo.HasValue()) return false;
            const auto& Info = Repo.Value()->Info();
            // 위치 검증용으로 Open이 만든 항목만 정리한다. 기존 즐겨찾기의 UUID는 보존한다.
            const bool Temporary = Info.id_ != At.repository_ && std::none_of(Known.begin(), Known.end(),
                [&](const auto& Item) { return Item.id_ == Info.id_; });
            const auto Cleanup = qScopeGuard([&] {
                if (Temporary) {
                    const auto Check = Registry.Find(Info.id_);
                    if (Check && Check->commits_.isEmpty()) Registry.Forget(Info.id_);
                }
            });
            if (!Repo.Value()->Read(At.commit_, {}).HasValue() ||
                !Registry.Move(At.repository_, Info.bare_ ? Info.gitDirectory_ : Info.workTree_, Info.commonDirectory_)) return false;
            return true;
        }, [Session, At](bool Moved) {
            auto* Owner = Session->controller();
            if (!Owner) return;
            if (!Moved) { Owner->notice(tr("다른 저장소이거나 해당 커밋을 찾을 수 없습니다.")); return; }
            if (Owner->session() == Session) Owner->Navigate(Owner->panel_->CurrentTabIndex(), git::Address(At));
        });
    });
    Dialog->open();
}

void GitPanel::AddLocations(QMenu* Menu)
{
    Menu->addSeparator();
    auto* Header = Menu->addAction(tr("Git 저장소"));
    Header->setEnabled(false);
    Header->setObjectName("hc.location.header");
    Header->setProperty("fm.menuCaption", true);
    Header->setFont(fm::style::pixelFont(Menu->font(), 12));
    const auto Branch = fm::style::menuIcon(u"branch", Menu), Commit = fm::style::menuIcon(u"commit", Menu);
    for (const auto& Repository : git::RepositoryRegistry::Shared().Repositories().mid(0, 8)) {
        const auto Path = Repository.path_;
        auto Text = QString(Repository.name_).replace("&", "&&") + "\t" + QDir::toNativeSeparators(Path).replace("&", "&&");
        auto* Action = Menu->addAction(Branch, Text, this, [this, Path] { panel_->ChangeCurrentPath(Path, {}); });
        // 위치 메뉴를 펼치는 것만으로 네트워크 드라이브에 접근하지 않는다.
        Background(Action, [Path]() -> QString {
            if (Path.size() < 2 || Path.at(1) != ':' ||
                GetDriveTypeW(reinterpret_cast<LPCWSTR>((Path.left(2) + "\\").utf16())) != DRIVE_FIXED) return {};
            if (const auto Candidate = git::FindCandidate(Path); Candidate && !Candidate->ownedByOther_) {
                if (const auto Head = git::ReadHeadLabel(*Candidate)) return Head->text_;
            }
            return {};
        }, [Action, Text](QString Head) {
            if (!Head.isEmpty()) Action->setText(Text + " · " + Head.replace("&", "&&"));
        });
        if (Repository.commits_.isEmpty()) continue;
        const auto& Recent = Repository.commits_.front();
        const git::Location At{Repository.id_, Recent.commit_, {}, true};
        Menu->addAction(Commit, tr("%1 @ %2\t커밋 폴더 · %3").arg(Repository.name_, Label(At), git::ShortId(At.commit_)), this,
            [this, At] { panel_->ChangeCurrentPath(git::Address(At), {}); });
    }
    Menu->addSeparator();
    Menu->addAction(Commit, WithKey(tr("커밋을 폴더로 열기(&H)…"), "hc.git.openCommit"), this, [this] { Execute("hc.git.openCommit"); });
}

void GitPanel::Switched()
{
    auto* Session = session();
    if (Session) updateBranch(Session);
    else if (!candidatePath_.isEmpty() && Settings()["branchButton"].toBool(true)) probe_->start(150);
    // 셋 이상이면 떠난 탭의 짝이 대상이 아닌 패널에 있을 수 있다.
    auto* Peer = pair_ ? pair_.data() : other();
    if (!Peer || !Peer->Git() || (!Session && !Peer->Git()->session())) return;
    const auto Previous = Session ? Session->peer_ : QByteArray{};
    updatePeer();
    if (Session && Session->peer_ != Previous && !model()->IsLoading()) refreshColumns(Session, Session->changed_);
}

void GitPanel::PanelsChanged()
{
    auto* Here = session();
    if (!Here) return;
    const auto Previous = Here->peer_;
    updatePeer();
    if (Here->peer_ == Previous) return;
    if (!model()->IsLoading()) refreshColumns(Here, Here->changed_);
    panel_->syncPanelChrome();
    emit panel_->sigTerminalChanged();
}

gui::Page* GitPanel::Page(CViewT* View)
{
    return dynamic_cast<GitView*>(View) ? qobject_cast<gui::Page*>(View->focusProxy()) : nullptr;
}

gui::Page* GitPanel::page() const
{
    const auto State = panel_->retrieveFocusState();
    return State && !State->QuickView ? Page(State->SystemView) : nullptr;
}

bool GitPanel::ApplyTitle(int Index)
{
    const auto State = panel_->vecTabStates.value(Index);
    if (!State) return false;
    const auto* History = Page(State->SystemView);
    const auto* Preview = Diff(State->QuickView);
    if (!Preview && (!History || State->QuickView)) return false;
    const auto Name = Preview ? Preview->Title() : History->Title();
    panel_->ui.tabWidget->setTabText(Index, Name);
    panel_->ui.tabWidget->setTabToolTip(Index, Preview ? Name : History->ToolTip());
    return true;
}

QJsonObject GitPanel::Capture(gui::Page* Page) const
{
    auto State = Page->property("hc.git.origin").toJsonObject();
    State["kind"] = "git";
    State["title"] = Page->Title();
    State["page"] = Page->CaptureState();
    return State;
}

void GitPanel::Restore(const QJsonObject& Saved)
{
    history(Saved["path"].toString(), Saved["repository"].toString(), Saved["commit"].toString().toLatin1(),
        QByteArray::fromBase64(Saved["file"].toString().toLatin1()), Saved);
}

void GitPanel::history(const QString& Path, const QString& Repository, const QByteArray& From, const QByteArray& File, const QJsonObject& Saved)
{
    if (Saved.isEmpty()) {
        if (panel_->TabCount() >= 64) { notice(tr("새 탭을 열 수 없습니다.")); return; }
        panel_->AddTab();
    }
    const int Index = panel_->CurrentTabIndex();
    const auto State = panel_->vecTabStates.value(Index);
    if (!State || !panel_->CloseQuickView(Index) || !panel_->HideSystemView(Index)) return;
    auto* Page = File.isEmpty() ? gui::MakeHistoryPage(Path) : gui::MakeFileHistoryPage(Repository, From, File);
    Page->setProperty("hc.git.origin", QJsonObject{{"path", Path}, {"repository", Repository},
        {"commit", QString::fromLatin1(From)}, {"file", QString::fromLatin1(File.toBase64())}});
    auto* View = new GitView(Page);
    State->SystemView = View;
    panel_->bindSystemView(View);
    panel_->replacePage(Index, View);
    if (!Saved.isEmpty()) Page->RestoreState(Saved["page"].toObject());
    panel_->syncPanelChrome();
    if (!panel_->IsRestoring()) {
        if (auto* Window = qobject_cast<QMainUI*>(panel_->window()); Window && Window->Solo() && Window->Solo()->IsHidden(panel_))
            Window->Solo()->ShowOnly(panel_);
        emit panel_->sig_NotifyPanelActivated();
        panel_->SetFocusView(Index);
        emit panel_->sigViewSettingsChanged();
    }
}

void GitPanel::Bind(CViewT* View)
{
    auto* History = Page(View);
    if (!History) return;
    // 패널 이동 시 새 주인만 신호를 받는다.
    if (auto* Old = History->property("hc.git.binding").value<QObject*>()) delete Old;
    auto* Life = new QObject(View);
    History->setProperty("hc.git.binding", QVariant::fromValue(Life));
    History->SetPanelActive(panel_->activePanel_);
    connect(History, &gui::Page::sigChanged, Life, [this, View] {
        for (const auto& State : panel_->vecTabStates) if (State->SystemView == View) ApplyTitle(State->Index);
        Status();
        emit panel_->sigTerminalChanged();
        emit panel_->sigNavigationStateChanged();
        emit panel_->sigDeferredWorkspaceSave();
    });
    connect(History, &gui::Page::sigOpenCommit, Life, [this](const auto& Choice) { open(Choice); });
    connect(History, &gui::Page::sigFileHistory, Life, [this](const auto& Id, const auto& Commit, const auto& Path) {
        beside()->history({}, Id, Commit, Path);
    });
    connect(History, &gui::Page::sigSettings, Life, [this] { Execute("hc.git.settings"); });
    connect(History, &gui::Page::sigSelectionChanged, Life, [this] { FollowSelection(); });
    connect(History, &gui::Page::sigPreview, Life, [this](const auto& Request) { showDiff(Request); });
    connect(History, &gui::Page::sigView, Life, [this](const auto& Id, const auto& Commit, const auto& Path) { view(Id, Commit, Path); });
    connect(History, &gui::Page::sigCopy, Life, [this](const auto& Id, const auto& Commit, const auto& Paths) { copy(Id, Commit, Paths); });
    connect(History, &gui::Page::sigCompare, Life, [this](const auto& Request) { compare(Request); });
}

void GitPanel::open(const gui::OpenCommitChoice& Choice)
{
    auto* Peer = Choice.newTab_ ? nullptr : other();
    auto* Target = Peer ? Peer : panel_;
    if (!Peer) {
        if (Target->TabCount() >= 64) { notice(tr("새 탭을 열 수 없습니다.")); return; }
        Target->AddTab();
    }
    Target->Git()->opening_ = Choice;
    Target->ChangeCurrentPath(git::Address(Choice.at_), {});
    Target->Git()->opening_.reset();
    Target->SetFocusView(Target->CurrentTabIndex());
}

void GitPanel::showDiff(const gui::DiffRequest& Request, CmpPanel* Into)
{
    if (Request.repository_.isEmpty() || (Request.old_.kind_ == gui::DiffSide::Kind::None &&
        Request.new_.kind_ == gui::DiffSide::Kind::None)) {
        if (auto* Existing = Diff(preview_)) Existing->Clear();
        return;
    }
    // 이미 보이는 차이 화면을 이어 쓴다. 셋 이상이면 그 사이에 대상이 바뀌었을 수 있다. 다른 패널이 없으면 옆에 잠시 연다.
    auto* Set = CPanelSet::Owner(panel_);
    auto* Peer = Into ? Into : previewPanel();
    if (!Peer && Set) Peer = Set->TargetOrTemporary(panel_);
    if (!Peer) return;
    const int Index = Peer->UseFileTab();
    const auto State = Peer->vecTabStates.value(Index);
    if (!State) return;
    auto* Preview = Diff(State->QuickView);
    if (!Preview) {
        if (!Peer->CloseQuickView(Index)) return;
        if (auto* Tags = Peer->TagEditor(); Tags && !Peer->HideSystemView()) return;
        Preview = gui::MakeDiffView();
        auto* View = new GitView(Preview, true);
        State->QuickView = View;
        Peer->replacePage(Index, View);
        connect(View, &CViewT::sig_NotifyViewActivated, Peer, &CmpPanel::sig_NotifyPanelActivated);
        // 탭을 다른 패널로 옮긴 뒤에는 그 패널의 상태 줄을 고친다.
        connect(Preview, &gui::DiffView::sigChanged, View, [View] {
            const auto* Shown = CPanelSet::Owner(View);
            if (auto* Panel = Shown ? Shown->PanelOf(View) : nullptr) { Panel->syncPanelChrome(); Panel->UpdateStatus(); }
        });
        emit Peer->sigContentChanged();
    }
    if (preview_ != State->QuickView) {
        // 다른 패널이 열어 둔 화면을 넘겨받을 수 있다. 비교 단추와 닫기는 지금 보이는 차이의 주인만 듣는다.
        for (auto* Panel : Set->Shown()) if (auto* Git = Panel->Git(); Git && Git != this && Git->preview_ == State->QuickView) Git->preview_.clear();
        disconnect(Preview, &gui::DiffView::sigCompare, nullptr, nullptr);
        connect(Preview, &gui::DiffView::sigCompare, this, &GitPanel::compare);
        preview_ = State->QuickView;
    }
    Preview->Show(Request);
    Peer->syncPanelChrome();
}

void GitPanel::FollowSelection()
{
    if (!previewPanel()) return;
    if (const auto Request = currentDiff()) showDiff(*Request);
    else if (auto* Existing = Diff(preview_)) Existing->Clear();
}

std::optional<gui::DiffRequest> GitPanel::currentDiff() const { return page() ? page()->CurrentDiff() : selected({}); }

QString GitPanel::DiffKey() const
{
    if (const auto* Session = page() ? nullptr : session(); Session && Session->comparing_) return {};
    const auto Request = currentDiff();
    if (!Request || Request->repository_.isEmpty()) return {};
    QCryptographicHash Hash(QCryptographicHash::Sha256);
    bool Any = false;
    for (const auto& Side : {Request->old_, Request->new_}) {
        Any |= Side.kind_ != gui::DiffSide::Kind::None;
        Hash.addData(QByteArray::number(int(Side.kind_)) + ' ' + Side.commit_ + ' ' + Side.path_ + '\n');
    }
    Hash.addData(Request->repository_.toUtf8());
    return Any ? QString::fromLatin1(Hash.result().toHex()) : QString{};
}

void GitPanel::ShowPreview(CmpPanel* Into)
{
    if (const auto Request = currentDiff()) showDiff(*Request, Into);
}

std::optional<gui::DiffRequest> GitPanel::selected(const QModelIndex& Index) const
{
    auto* Session = session();
    if (!Session || !Session->data_.repository_) return {};
    const auto State = panel_->retrieveFocusState();
    auto* Grid = static_cast<CGridView*>(State->View);
    auto Item = Index.isValid() ? Index : Grid->CursorIndexForMenu();
    if (!Item.isValid()) return {};
    if (Item.model() != model()) Item = State->ConvertToSrcIndex(Item);
    const auto Info = model()->GetFileInfo(Item);
    if (!Info || !Info->storageEntry_ || Info->storageEntry_->directory_ || Info->Name_ == "..") return {};
    const auto& Entry = *Info->storageEntry_;
    const auto At = git::ParseLocation(Entry.locator_);
    if (!At) return {};
    using Side = gui::DiffSide;
    auto Request = Session->sides_;
    Request.old_.path_ = Request.new_.path_ = At->path_;
    for (const auto& Change : Session->changes_) {
        const auto& MainPath = Session->parentComparison_ && !Change.newPath_.isEmpty() ? Change.newPath_ :
            Change.oldPath_.isEmpty() ? Change.newPath_ : Change.oldPath_;
        if (MainPath != At->path_) continue;
        Request.old_.path_ = Change.oldPath_;
        Request.new_.path_ = Change.newPath_;
        if (Change.oldPath_.isEmpty()) Request.old_ = {};
        if (Change.newPath_.isEmpty()) Request.new_ = {};
        break;
    }
    return Request;
}

bool GitPanel::Blocked(const QString& Id) const
{
    if (!session()) return false;
    if (const auto* Peer = Id == "hc.file.copy" ? other() : nullptr) {
        const auto* Set = CPanelSet::Owner(panel_);
        const auto* Folder = Set && Set->Count() > 2 ? Peer->TargetModel() : nullptr;
        // 셋 이상이면 복사 창이 처음에 적는 폴더로 판단한다. 화면이 덮은 폴더가 커밋일 수도, 아닐 수도 있다.
        if (Set && Set->Count() > 2 ? Folder && git::IsGit(Folder->WorkspaceLocation()) : Peer->Git() && Peer->Git()->session()) return true;
    }
    static const QSet<QString> Writes{"hc.file.rename", "hc.file.mkdir", "hc.file.move", "hc.file.delete", "hc.file.new",
        "hc.file.edit", "hc.file.batchRename", "hc.file.attributes", "hc.file.normalize", "hc.file.mklink", "hc.file.permissions",
        "hc.file.ads.allowInternetBlock", "hc.clipboard.cut", "hc.clipboard.paste", "hc.navigate.compatibility", "hc.file.runAsAdmin",
        "hc.file.shellMenu", "hc.file.openWith"};
    return Writes.contains(Id);
}

void GitPanel::UpdateCommands(CommandUiBridge* Bridge)
{
    const auto* Session = session();
    const auto* History = page();
    auto* Window = Bridge->Current();
    if (!Window) return;
    for (auto It = Window->actions_.cbegin(); It != Window->actions_.cend(); ++It) {
        auto* Action = It.value().data();
        if (!Action) continue;
        const auto& Id = It.key();
        if (History && History->CanExecute(Id)) Action->setEnabled(true);
        else if (Id.startsWith("hc.git.")) {
            const bool Anywhere = Id == "hc.git.openCommit" || Id == "hc.git.history" || Id == "hc.git.settings" ||
                Id == "hc.git.menu" || Id == "hc.git.fileHistory";
            const bool Both = Id == "hc.git.compareSides" || Id == "hc.git.linkPanels";
            Action->setEnabled(Anywhere || (Session && Session->data_.repository_ && (!Both || !Session->peer_.isEmpty())));
        } else if (Session && Blocked(Id)) {
            Action->setEnabled(false);
            Window->systemDisabled_.insert(Id);
        } else if (Session && Session->data_.repository_ && (Id == "hc.file.compare" || Id == "hc.viewer.open"
            || Id == "hc.viewer.quick" || Id == "hc.file.copy" || Id == "hc.clipboard.copy" || Id == "hc.archive.create"))
            Action->setEnabled(true);
    }
}

namespace
{
    void MenuHeading(QMenu* Menu, const QString& Detail, const QString& Name = {})
    {
        auto* Header = new QWidget(Menu);
        Header->setObjectName("hc.fileContextHeader");
        Header->setFocusPolicy(Qt::NoFocus);
        auto* Rows = new QVBoxLayout(Header);
        Rows->setContentsMargins(Name.isEmpty() ? 12 : 28, 8, 16, 8);
        Rows->setSpacing(3);
        if (!Name.isEmpty()) {
            auto* Title = new QLabel(Header);
            Title->setObjectName("hc.fileContextTitle");
            Title->setTextFormat(Qt::PlainText);
            Title->setText(Title->fontMetrics().elidedText(Name, Qt::ElideMiddle, 360));
            auto Font = Title->font();
            Font.setBold(true);
            Title->setFont(Font);
            Rows->addWidget(Title);
        }
        auto* Text = fm::ui::labelTone(new QLabel(Header), fm::style::Token::Fg3);
        Text->setObjectName("hc.fileContextDetail");
        Text->setTextFormat(Qt::PlainText);
        Text->setFont(fm::style::pixelFont(Menu->font(), 12));
        Text->setText(Text->fontMetrics().elidedText(Detail, Qt::ElideMiddle, 360));
        auto* Action = new QWidgetAction(Menu);
        Rows->addWidget(Text);
        Action->setDefaultWidget(Header);
        Menu->addAction(Action);
        if (!Name.isEmpty()) Menu->addSeparator();
    }

    QString WithKey(const QString& Text, const QString& Id)
    {
        const auto Keys = hc::ui::CommandKeys(TyStCommandMgr::GetInstance()->RetrieveForCommand(Id), Id);
        return Keys.isEmpty() ? Text : Text + '\t' + Keys.front().toString(QKeySequence::NativeText);
    }

    void MenuPicture(QMenu* Menu, QAction* Action, const QString& Key)
    {
        if (Key.isEmpty()) return;
        hc::ui::SetMenuIcon(Action, Key);
        Action->setIcon(fm::style::menuIcon(Key, Menu));
    }

    enum class WebTarget { Repository, File, Commit };

    void WebAction(QMenu* Menu, const QString& Title, WebTarget Target, const QString& Path,
        const Repo& Repository = {}, const git::Location& At = {})
    {
        auto* Action = Menu->addAction(Title);
        Action->setObjectName("hc.git.webPage");
        Action->setEnabled(false);
        if (Target != WebTarget::File) MenuPicture(Menu, Action, "chain");
        // 주소를 확인할 때도 저장소를 여는 계약을 거친다. 원격 서버에 접속하지 않는다.
        QObject::connect(Menu, &QMenu::aboutToShow, Action, [Action, Target, Path, Repository, At] {
            Background(Action, [Target, Path, Repository, At, Options = Settings()]() -> QString {
                auto Opened = Repository;
                auto Id = At.commit_;
                auto File = At.path_;
                if (!Opened) {
                    if (Path.isEmpty()) return {};
                    const auto Result = git::Repository::Open(Target == WebTarget::File ? QFileInfo(Path).absolutePath() : Path, Options, {});
                    if (!Result.HasValue()) return {};
                    Opened = Result.Value();
                    const auto Head = Opened->Lookup("HEAD", {});
                    if (!Head.HasValue() || !Head.Value().commit_) return {};
                    Id = Head.Value().commit_->id_;
                    if (Target == WebTarget::File) {
                        File = QDir(Opened->Info().workTree_).relativeFilePath(Path).toUtf8();
                        if (File.startsWith("../") || File == "..") return {};
                    }
                }
                const auto Link = Opened->WebAddress(Id, File, {});
                if (!Link.HasValue()) return {};
                auto Address = Link.Value();
                const QUrl Url(Address, QUrl::StrictMode);
                if (!Url.isValid() || Url.scheme() != "https" || Url.host().isEmpty()) return {};
                if (Target == WebTarget::Repository) {
                    const auto End = QString::fromLatin1(Id);
                    for (const auto* Part : {"/-/commit/", "/commit/", "/commits/"}) {
                        const auto Tail = QString::fromLatin1(Part) + End;
                        if (Address.endsWith(Tail)) return Address.chopped(Tail.size());
                    }
                    return {};
                }
                return Address;
            }, [Action, Target](const QString& Address) {
                if (Address.isEmpty()) return;
                Action->setEnabled(true);
                QObject::connect(Action, &QAction::triggered, Action, [Target, Address] {
                    if (Target == WebTarget::File) QApplication::clipboard()->setText(Address);
                    else QDesktopServices::openUrl(QUrl(Address));
                });
            });
        }, Qt::SingleShotConnection);
    }
}

void GitPanel::branchMenu()
{
    auto* Menu = new QMenu(panel_);
    Menu->setObjectName("hc.git.branchMenu");
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    MenuHeading(Menu, tr("%1 · %2").arg(branch_->property("name").toString(), branch_->toolTip()));
    MenuPicture(Menu, Menu->addAction(tr("이력 보기(&L)"), this, [this] { Execute("hc.git.history"); }), "clock");
    MenuPicture(Menu, Menu->addAction(WithKey(tr("커밋을 폴더로 열기(&H)…"), "hc.git.openCommit"), this, [this] { Execute("hc.git.openCommit"); }), "commit");
    Menu->addSeparator();
    MenuPicture(Menu, Menu->addAction(WithKey(tr("상태 다시 읽기(&R)"), "hc.navigate.refresh"), this, [this] { probe(true); }), "refresh");
    Menu->addSeparator();
    WebAction(Menu, tr("원격 저장소 웹 페이지(&W)"), WebTarget::Repository, panel_->CurrentPath());
    MenuPicture(Menu, Menu->addAction(tr("Git 설정(&O)…"), this, [this] { Execute("hc.git.settings"); }), "gear");
    Menu->popup(branch_->isVisible() ? branch_->mapToGlobal(branch_->rect().bottomLeft()) : QCursor::pos());
}

void GitPanel::moreMenu()
{
    auto* Session = session();
    if (!Session) return;
    auto* Menu = new QMenu(panel_);
    Menu->setObjectName("hc.git.moreMenu");
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto Add = [&](const QString& Text, const QString& Command) {
        const auto Id = "hc.git." + Command;
        auto* Item = Menu->addAction(WithKey(Text, Id), this, [this, Id] { Execute(Id); });
        Item->setObjectName(Id);
        if (Command == "linkPanels" && linked_ && !Session->peer_.isEmpty())
            Item->setIcon(fm::style::themedGlyphIcon(fm::style::Glyph::CheckCircle, Menu));
        else MenuPicture(Menu, Item, hc::ui::MenuIconKey(Id));
        return Item;
    };
    MenuHeading(Menu, hc::ui::GitRevision(Session->label_, Session->data_.at_.commit_));
    Add(tr("반대편과 함께 이동(&L)"), "linkPanels")->setEnabled(!Session->peer_.isEmpty());
    Add(tr("이 커밋에서 바뀐 파일 보기(&I)"), "commitFiles");
    Add(tr("부모 커밋으로 이동(&A)"), "parentCommit")->setEnabled(!Session->data_.commit_.parents_.isEmpty());
    Menu->addSeparator();
    MenuPicture(Menu, Menu->addAction(WithKey(tr("즐겨찾기에 추가(&F)…"), "hc.navigate.favorites"), this, [this] {
        if (auto* Main = qobject_cast<QMainUI*>(panel_->window())) QMetaObject::invokeMethod(Main, "OnAddCurrentDirToFavorite");
    }), "star");
    Add(tr("전체를 압축 파일로 저장(&Z)…"), "archiveCommit");
    Menu->addSeparator();
    WebAction(Menu, tr("원격 웹 페이지에서 보기(&W)"), WebTarget::Commit, {}, Session->data_.repository_, Session->data_.at_);
    Menu->popup(more_->mapToGlobal(more_->rect().bottomLeft()));
}

bool GitPanel::ContextMenu(QMenu* Menu, const QModelIndex& Index)
{
    if (!session() && (branch_->isHidden() || branch_->property("read").toBool())) return false;
    auto* Into = session() ? Menu : Menu->addMenu(fm::style::menuIcon(u"branch", Menu), tr("Git(&I)"));
    if (Into != Menu) {
        Into->setObjectName("hc.git.localFileMenu");
        const auto Actions = Menu->actions();
        for (int I = 0; I + 1 < Actions.size(); ++I) {
            if (Actions[I]->property("hc.commandId") != "hc.file.edit") continue;
            if (Actions[I + 1] != Into->menuAction()) Menu->insertAction(Actions[I + 1], Into->menuAction());
            break;
        }
    }
    const auto Add = [this, Into, Cursor = QPersistentModelIndex(Index)](const QString& Text, const QString& Id) {
        auto* Item = Into->addAction(WithKey(Text, Id), this, [this, Cursor, Id] {
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->ExecuteFrom(this, Id, Cursor);
        });
        Item->setObjectName(Id);
        MenuPicture(Into, Item, hc::ui::MenuIconKey(Id));
        Item->setEnabled(!Blocked(Id));
    };
    if (session()) {
        const auto* Current = session();
        auto Row = Index;
        if (Row.isValid() && Row.model() != model()) Row = panel_->retrieveFocusState()->ConvertToSrcIndex(Row);
        const auto Item = Row.isValid() ? model()->GetFileInfo(Row) : nsHC::TySpFileSource{};
        const auto Size = Item && Item->storageEntry_ && !Item->storageEntry_->directory_ ?
            QLocale().formattedDataSize(qint64(Item->storageEntry_->size_), 2) + " · " : QString{};
        MenuHeading(Into, Size + hc::ui::GitRevision(Current->label_, Current->data_.at_.commit_), Item ? Item->Name_ : QString{});
        Add(tr("보기(&V)"), "hc.viewer.open");
        Add(tr("현재 파일과 비교(&O)"), "hc.file.compare");
    }
    Add(tr("이 파일의 이력(&H)"), "hc.git.fileHistory");
    if (!session()) {
        auto Row = Index;
        if (Row.isValid() && Row.model() != model()) Row = panel_->retrieveFocusState()->ConvertToSrcIndex(Row);
        Into->addSeparator();
        WebAction(Into, tr("원격 웹 주소 복사(&W)"), WebTarget::File, Row.isValid() ? model()->GetFileFullPath(Row) : QString{});
        return false;
    }
    Into->addSeparator();
    Add(tr("다른 패널로 복사(&Y)…"), "hc.file.copy");
    Add(tr("복사(&C)"), "hc.clipboard.copy");
    Into->addSeparator();
    Add(tr("커밋 폴더 주소 복사(&P)"), "hc.git.copyAddress");
    Add(tr("커밋 번호 복사(&N)"), "hc.git.copyCommitId");
    Into->addSeparator();
    Add(tr("이름 변경(&M)"), "hc.file.rename");
    Add(tr("삭제(&D)"), "hc.file.delete");
    return true;
}

bool GitPanel::Execute(const QString& Id, const QModelIndex& Index)
{
    if (Blocked(Id)) {
        notice(Id == "hc.file.copy" ? tr("양쪽 모두 읽기 전용입니다. 반대편에 폴더를 열거나 Ctrl+Alt+C로 복사해 붙여넣으세요.") : Note());
        return true;
    }
    if (Id == "hc.git.settings") {
        if (auto* Main = qobject_cast<QMainUI*>(panel_->window())) Main->ShowSearchSettings("git");
        return true;
    }
    if (Id == "hc.viewer.quick" || Id == "hc.viewer.close") {
        if (auto* Current = session(); Current && Current->pendingPreview_.isValid()) {
            Current->pendingPreview_ = QModelIndex{};
            return true;
        }
        const auto State = panel_->retrieveFocusState();
        if (State && Diff(State->QuickView)) return panel_->CloseQuickView(panel_->CurrentTabIndex());
        if (auto* Shown = previewPanel()) {
            preview_.clear();
            return Shown->CloseQuickView(Shown->CurrentTabIndex());
        }
    }
    if (auto* History = page(); History && History->CanExecute(Id)) return History->Execute(Id);
    auto* Session = session();
    if (!Session && !Id.startsWith("hc.git.")) return false;
    if (Id == "hc.git.menu") { if (Session) moreMenu(); else branchMenu(); return true; }
    if (Id == "hc.git.relocate") { relocate(); return true; }
    const auto At = Session ? Session->data_.at_ : git::Location{};
    if ((Id == "hc.git.compareSides" || Id == "hc.git.linkPanels") && (!Session || Session->peer_.isEmpty())) {
        notice(tr("같은 저장소의 커밋을 양쪽 패널에 여십시오."));
        return true;
    }
    if (Id == "hc.git.openCommit") {
        gui::OpenCommitRequest Request{panel_->CurrentPath(), At.repository_, At.commit_, At.path_, Settings()["openIn"] == "tab"};
        gui::OpenCommit(panel_, Request,
            [Guard = QPointer<GitPanel>(this)](const auto& Choice) { if (Guard) Guard->open(Choice); },
            [Guard = QPointer<GitPanel>(this)] { if (Guard) Guard->Execute("hc.git.settings"); });
        return true;
    }
    if (Id == "hc.git.history") {
        auto Path = panel_->CurrentPath();
        if (Session) {
            const auto Known = git::RepositoryRegistry::Shared().Find(At.repository_);
            if (!Known) return true;
            Path = Known->path_;
        }
        beside()->history(Path);
        return true;
    }
    if (Id == "hc.git.fileHistory" && !Session) {
        const auto State = panel_->retrieveFocusState();
        if (!State || State->SystemView || !State->View) return true;
        auto Item = Index.isValid() ? Index : static_cast<CGridView*>(State->View)->CursorIndexForMenu();
        if (Item.model() != model()) Item = State->ConvertToSrcIndex(Item);
        if (!Item.isValid()) return true;
        const auto File = model()->GetFileFullPath(Item);
        Background(this, [File, Options = Settings()] {
            return git::Repository::Open(QFileInfo(File).absolutePath(), Options, {});
        }, [this, File, Target = QPointer<CmpPanel>(beside()->panel_)](const auto& Repo) {
            // 저장소를 여는 동안 다른 패널을 써도 처음 정한 패널에 연다. 그 패널이 닫혔으면 그만둔다.
            if (!Target || !CPanelSet::Owner(Target)) return;
            if (!Repo.HasValue()) { Target->Git()->history(QFileInfo(File).absolutePath()); return; }
            const auto& Info = Repo.Value()->Info();
            const auto Relative = QDir(Info.workTree_).relativeFilePath(File).toUtf8();
            if (Relative.startsWith("../")) return;
            Target->Git()->history({}, Info.id_, {}, Relative);
        });
        return true;
    }
    if (!Session || !Session->data_.repository_) return Id.startsWith("hc.git.");
    if (Id == "hc.file.compare" || Id == "hc.viewer.quick" || Id == "hc.git.fileHistory" || Id == "hc.viewer.open") {
        auto Request = selected(Index);
        if (!Request) return Id == "hc.git.fileHistory" || Id == "hc.file.compare";
        if (Id == "hc.git.fileHistory") {
            const auto& Preferred = Session->parentComparison_ ? Request->new_ : Request->old_;
            const auto& Fallback = Session->parentComparison_ ? Request->old_ : Request->new_;
            const auto& Side = Preferred.path_.isEmpty() ? Fallback : Preferred;
            if (!Side.path_.isEmpty()) beside()->history({}, At.repository_, Side.commit_, Side.path_);
        } else if (Id == "hc.file.compare") compare(*Request);
        else if (Id == "hc.viewer.quick") {
            // 목록보다 차이가 늦게 오면 같은 파일에 대한 요청만 그 결과로 처리한다.
            if (Session->comparing_) {
                const auto State = panel_->retrieveFocusState();
                const auto Item = Index.isValid() ? Index : static_cast<CGridView*>(State->View)->CursorIndexForMenu();
                Session->pendingPreview_ = Item.model() == model() ? Item : State->ConvertToSrcIndex(Item);
                return true;
            }
            const bool Changed = std::any_of(Session->changes_.cbegin(), Session->changes_.cend(), [&](const auto& Item) {
                return !Item.oldPath_.isEmpty() && Item.oldPath_ == Request->old_.path_;
            });
            if (!Changed || Request->new_.kind_ == gui::DiffSide::Kind::None) return false;
            showDiff(*Request);
        } else {
            if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->RunFrom(this, [&](CommandWindow*) { (void)Bridge->Dispatch(Id, {}, "git-view", Index); });
        }
        return true;
    }
    if (!Id.startsWith("hc.git.")) return false;
    if (Id == "hc.git.copyAddress") QApplication::clipboard()->setText(git::Address(At));
    else if (Id == "hc.git.copyCommitId") QApplication::clipboard()->setText(QString::fromLatin1(At.commit_));
    else if (auto* Peer = Id == "hc.git.linkPanels" ? partner() : nullptr) {
        linked_ = !linked_;
        Peer->Git()->linked_ = linked_;
        auto* Partner = Peer->Git()->session();
        Session->apart_ = linked_ ? QString{} : Peer->Git()->frontTab();
        if (Partner) Partner->apart_ = linked_ ? QString{} : frontTab();
        panel_->syncPanelChrome();
        Peer->syncPanelChrome();
        emit panel_->sigTerminalChanged();
        emit Peer->sigTerminalChanged();
        if (linked_ && Partner) {
            auto There = Partner->data_.at_;
            There.path_ = At.path_;
            Peer->Git()->Navigate(Peer->CurrentTabIndex(), git::Address(There), true, true);
        }
    } else if (Id == "hc.git.keep") {
        Session->ignored_ = std::exchange(Session->newer_, {});
        panel_->syncPanelChrome();
    } else if (Id == "hc.git.parentCommit" || Id == "hc.git.latestCommit") {
        auto Next = At;
        const bool Latest = Id == "hc.git.latestCommit";
        Next.commit_ = Latest ? Session->newer_ : Session->data_.commit_.parents_.value(0);
        if (Next.commit_.isEmpty()) { notice(tr("이동할 커밋이 없습니다.")); return true; }
        if (Latest) opening_ = gui::OpenCommitChoice{Next, Session->label_, Session->branch_};
        Navigate(panel_->CurrentTabIndex(), git::Address(Next), true);
        opening_.reset();
    } else if (Id == "hc.git.webPage") {
        Background(this, [Repository = Session->data_.repository_, At] { return Repository->WebAddress(At.commit_, At.path_, {}); },
            [this](const auto& Address) {
                if (Address.HasValue() && QUrl(Address.Value()).scheme() == "https") QDesktopServices::openUrl(QUrl(Address.Value()));
                else notice(tr("이 저장소의 웹 주소를 찾을 수 없습니다."));
            });
    } else if (Id == "hc.git.archiveCommit") copy(At.repository_, At.commit_, {}, true);
    else if (Id == "hc.git.changedOnly" || Id == "hc.git.compareSides" || Id == "hc.git.commitFiles") {
        if (Id == "hc.git.changedOnly" && !Session->changed_ && Session->peer_.isEmpty() &&
            Session->data_.repository_->Info().bare_) { notice(tr("이 저장소에는 작업 폴더가 없습니다.")); return true; }
        Session->parentComparison_ = Id == "hc.git.commitFiles";
        refreshColumns(Session, Id != "hc.git.changedOnly" || !Session->changed_);
    } else return false;
    return true;
}

void GitPanel::view(const QString& Repository, const QByteArray& Commit, const QByteArray& Path)
{
    Background(this, [At = git::Location{Repository, Commit, Path, false}, Options = Settings()] {
        std::shared_ptr<hc::storage::ProviderContentSource> Source;
        const auto Repo = git::Repository::OpenId(At.repository_, Options, {});
        if (Repo.HasValue()) {
            auto Provider = git::MakeProvider(Repo.Value(), At.commit_);
            auto Entry = Provider->Resolve(git::ToLocator(At), {}).get();
            if (Entry.HasValue()) Source = std::make_shared<hc::storage::ProviderContentSource>(Provider, Entry.Value());
        }
        return Source;
    }, [this](const auto& Source) {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Source && Bridge) Bridge->Viewers()->OpenFull(Source);
        else notice(tr("이 버전의 내용을 열 수 없습니다."));
    });
}

namespace
{
    struct CompareFiles
    {
        QTemporaryDir directory_{CompareRoot().filePath("hc-git-compare-XXXXXX")};
        QStringList files_;
        ~CompareFiles()
        {
            if (!directory_.autoRemove()) return;
            for (const auto& File : files_) QFile::setPermissions(File, QFile::ReadOwner | QFile::WriteOwner);
        }
    };

    QString ExtractSide(const Repo& Repository, const gui::DiffSide& Side, const QString& Folder)
    {
        using Kind = gui::DiffSide::Kind;
        if (Side.kind_ == Kind::None || !QDir().mkpath(Folder)) return {};
        const auto Name = git::DisplayPath(Side.path_).section('/', -1);
        if (!hc::operations::WindowsLeaf(Name.toStdString())) return {};
        const auto FilePath = QDir(Folder).filePath(Name);
        if (Side.kind_ == Kind::WorkFile) {
            const auto Path = QString::fromUtf8(Side.path_);
            if (Path.toUtf8() != Side.path_ || Path.contains('\\') || Path.contains(':') ||
                QDir::isAbsolutePath(Path) || Path.split('/').contains("..") || Repository->Info().workTree_.isEmpty()) return {};
            const QDir Tree(Repository->Info().workTree_);
            const QFileInfo Work(Tree.filePath(Path));
            const auto Canonical = Work.canonicalFilePath();
            if (Canonical.isEmpty() || Work.isSymLink() || !Work.isFile() ||
                !Canonical.startsWith(Tree.canonicalPath() + '/', Qt::CaseInsensitive) || !QFile::copy(Work.filePath(), FilePath)) return {};
        } else {
            const auto Entry = Repository->Entry(Side.commit_, Side.path_, {});
            if (!Entry.HasValue() || Entry.Value().kind_ == git::TreeKind::Submodule) return {};
            auto Stream = Repository->OpenBlob(Entry.Value().id_, {});
            QFile File(FilePath);
            if (!Stream.HasValue() || !File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return {};
            while (true) {
                auto Read = Stream.Value()->Read(1024 * 1024, {}).get();
                if (!Read.HasValue()) return {};
                const auto& Bytes = Read.Value().bytes_;
                if (File.write(reinterpret_cast<const char*>(Bytes.data()), qint64(Bytes.size())) != qint64(Bytes.size())) return {};
                if (Read.Value().eof_) break;
                if (Bytes.empty()) return {};
            }
            if (!File.flush()) return {};
        }
        return QFile::setPermissions(FilePath, QFile::ReadOwner) ? FilePath : QString{};
    }
}

void GitPanel::compare(const gui::DiffRequest& Request)
{
    Background(this, [Request, Options = Settings()] {
        CompareRoot().mkpath(".");
        auto Files = std::make_shared<CompareFiles>();
        const auto Repo = git::Repository::OpenId(Request.repository_, Options, {});
        if (Files->directory_.isValid() && Repo.HasValue()) {
            for (const auto& Side : {Request.old_, Request.new_}) {
                const auto Path = ExtractSide(Repo.Value(), Side, Files->directory_.filePath(QString::number(Files->files_.size())));
                if (Path.isEmpty()) break;
                Files->files_ << Path;
            }
        }
        return Files;
    }, [this](const auto& Files) {
        if (Files->files_.size() != 2) { notice(tr("비교할 두 버전의 내용이 필요합니다.")); return; }
#ifdef QT_TESTLIB_LIB
        if (compareForTest_) { compareForTest_(Files->files_, Files); return; }
#endif
        const auto Program = QDir(QCoreApplication::applicationDirPath()).filePath("HyperCompare.exe");
        if (!hc::update::PrepareRootFiles(Program, panel_)) { notice(tr("HyperCompare를 찾을 수 없습니다.")); return; }
        qint64 Pid = 0;
        if (!QProcess::startDetached(Program, {"-mode", "compare", "-file1", Files->files_[0], "-file2", Files->files_[1]}, {}, &Pid)) {
            notice(tr("HyperCompare를 시작할 수 없습니다."));
            return;
        }
        // 비교 창보다 먼저 종료해도 파일을 지우지 않는다. 종료가 확인된 다음만 임시 폴더를 회수한다.
        Files->directory_.setAutoRemove(false);
        QFile Marker(Files->directory_.filePath(".hc-owner"));
        if (Marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) Marker.write(QByteArray::number(Pid));
        const auto Process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(Pid));
        if (!Process) {
            if (GetLastError() == ERROR_INVALID_PARAMETER) Files->directory_.setAutoRemove(true);
            return;
        }
        auto* Wait = new QWinEventNotifier(Process, qApp);
        connect(Wait, &QObject::destroyed, [Process] { CloseHandle(Process); });
        connect(Wait, &QWinEventNotifier::activated, Wait, [Wait, Files] {
            Wait->setEnabled(false);
            Files->directory_.setAutoRemove(true);
            Wait->deleteLater();
        });
    });
}

void GitPanel::ReloadSettings()
{
    candidatePath_.clear();
    panel_->syncPanelChrome();
    if (auto* Session = session(); Session && Session->data_.repository_) refreshColumns(Session, Session->changed_);
}

namespace
{
    git::ProviderOptions OptionsFor(const QString& Date, bool Filtered)
    {
        using Choice = git::ProviderOptions::Date;
        git::ProviderOptions Options;
        Options.date_ = Date == "now" ? Choice::Now : Date == "commit" ? Choice::Commit : Choice::LastChange;
        Options.filtered_ = Filtered;
        return Options;
    }

    void UseFilter(hc::storage::EntrySnapshot& Entry)
    {
        if (Entry.hints_.contains("git.path") && !Entry.hints_.contains("git.id")) return;
        if (Entry.id_.revision_ && !Entry.id_.revision_->token_.ends_with(":filtered"))
            Entry.id_.revision_->token_ += ":filtered";
    }

    class CopySelection final : public hc::storage::ISelectionManifest
    {
    public:
        CopySelection(std::shared_ptr<ISelectionManifest> Entries, Reader Provider, hc::storage::Locator Root, bool Filtered, bool Gather)
            : entries_(std::move(Entries)), provider_(std::move(Provider)), root_(std::move(Root)), filtered_(Filtered), gather_(Gather) {}
        std::uint64_t Count() const override { return entries_->Count(); }
        Reader Provider() const override { return provider_; }
        git::Result<hc::storage::EntryPage> Read(std::uint64_t Offset, std::size_t Limit, const git::OperationContext& Context) const override
        {
            auto Page = entries_->Read(Offset, Limit, Context);
            if (Page.HasValue()) for (auto& Entry : Page.Value().entries_) {
                if (!git::InSelection(Entry, root_))
                    return hc::storage::Error{hc::storage::ErrorCategory::InvalidRequest, "selection-container-mismatch"};
                if (Entry.hints_.contains("git.path")) Entry.hints_["git.selectionRoot"] = root_.root_;
                if (filtered_) UseFilter(Entry);
                if (gather_) Entry.hints_["git.gather"] = "1";
            }
            return Page;
        }
    private:
        std::shared_ptr<ISelectionManifest> entries_;
        Reader provider_;
        hc::storage::Locator root_;
        bool filtered_, gather_;
    };
}

void GitPanel::copy(const QString& Repository, const QByteArray& Commit, const QList<QByteArray>& Paths, bool Archive)
{
    using namespace hc::storage;
    const auto* Set = CPanelSet::Owner(panel_);
    const auto* Peer = other();
    QString Target = Peer ? Peer->CurrentPath() : QString{};
    if (Peer && Set->Count() > 2) {
        // 다른 복사와 같은 폴더를 처음 값으로 쓴다. 터미널이나 미리 보기가 그 폴더를 덮고 있을 수 있다.
        const auto* Folder = Peer->TargetModel();
        const auto Where = Folder ? Folder->WorkspaceLocation() : hc::storage::Locator{};
        Target = Folder && (Where.kind_ == LocatorKind::Local || Where.kind_ == LocatorKind::Smb) ? Folder->GetCurrentPathWithRoot() : QString{};
    }
    // 받을 폴더가 없으면 묻는다. 아무 폴더나 적어 두면 그대로 눌러 엉뚱한 곳에 풀게 된다.
    if (!QDir::isAbsolutePath(Target)) Target = Archive || (Set && Set->Count() == 2) ? QDir::homePath() : QString{};
    git::Location Root{Repository, Commit, {}, true};
    hc::ui::GitCopyDialog Choices;
    if (!Archive) {
        hc::ui::FileOperationDialogRequest DialogRequest;
        DialogRequest.command_ = "hc.file.copy";
        DialogRequest.source_ = git::Address(Root);
        const auto Known = git::RepositoryRegistry::Shared().Find(Root.repository_);
        DialogRequest.sourceText_ = tr("커밋 %1에서 꺼내기 · %2").arg(hc::ui::GitRevision(Label(Root), Root.commit_),
            Known ? Known->name_ : QStringLiteral("Git"));
        DialogRequest.initialValue_ = Target;
        DialogRequest.nativeDestination_ = true;
        for (const auto& Path : Paths) DialogRequest.names_.append(git::DisplayPath(Path));
        hc::ui::FileOperationDialog Dialog(DialogRequest, panel_);
        hc::ui::GitCopyDialog::SetDefaultConflict(Dialog);
        if (Dialog.exec() != QDialog::Accepted) return;
        Target = Dialog.Input();
        if (!QDir::isAbsolutePath(Target)) { notice(tr("대상 폴더의 전체 경로를 입력하십시오.")); return; }
        Choices = hc::ui::GitCopyDialog::Read(Dialog);
    }
    Background(this, [Root, Paths, Config = Settings(), Archive] {
        std::pair<Repo, std::vector<hc::operations::OperationSource>> Result;
        auto& Sources = Result.second;
        auto Repo = git::Repository::OpenId(Root.repository_, Config, {});
        if (!Repo.HasValue()) return Result;
        Result.first = Repo.Value();
        auto Provider = git::MakeProvider(Repo.Value(), Root.commit_);
        if (Archive) {
            auto Listing = Provider->Enumerate(git::ToLocator(Root), {}).get();
            if (!Listing.HasValue()) return Result;
            for (;;) {
                auto Page = Listing.Value()->Next(1024, {}).get();
                if (!Page.HasValue()) { Sources.clear(); break; }
                for (auto& Row : Page.Value().entries_) Sources.push_back({std::move(Row), Provider, {}});
                if (Page.Value().end_) break;
            }
        } else for (const auto& Path : Paths) {
            auto At = Root;
            At.path_ = Path;
            At.folder_ = false;
            git::OperationContext Context;
            auto Item = Provider->Resolve(git::ToLocator(At), Context).get();
            if (Item.HasValue()) Sources.push_back({std::move(Item.Value()), Provider, {}});
        }
        return Result;
    }, [this, Root, Target, Archive, Choices, Requested = Paths.size()](auto Result) {
        auto& [Opened, Sources] = Result;
        if (!Opened) { notice(hc::ui::DescribeError("git-copy-source-unavailable").Summary()); return; }
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge || Sources.empty() || (!Archive && Requested != Sources.size())) {
            notice(tr("선택한 커밋 내용을 모두 찾을 수 없습니다.")); return;
        }
        hc::operations::FileOperationRequest Input;
        const auto Configure = [&] {
            Input.sources_ = std::move(Sources);
            const auto Ready = ConfigureCopy(panel_, Input, Choices.date_, Archive ? std::nullopt : std::optional<bool>(Choices.filtered_), false, Opened);
            if (!Ready.HasValue()) notice(hc::ui::ErrorText(Ready.Failure()));
            return Ready.HasValue() && Ready.Value();
        };
        if (Archive) {
            std::vector<EntrySnapshot> Preview;
            for (const auto& Row : Sources) { if (Preview.size() >= 128) break; Preview.push_back(Row.entry_); }
            hc::archive::CreationDialog Dialog(hc::settings::AppSettings(), git::ToLocator(Root), Target, Sources.size(),
                panel_, {}, std::move(Preview), {}, {}, true);
            if (Dialog.exec() != QDialog::Accepted) return;
            hc::archive::CreateJobRequest Request;
            Request.value_ = Dialog.Request();
            Request.value_.deleteSources_ = false;
            Request.creator_ = Dialog.Creator();
            if (!Configure()) return;
            Request.sources_ = std::move(Input.sources_);
            for (const auto& Source : Request.sources_) Request.value_.sources_.push_back(Source.entry_);
            auto Prepared = hc::archive::PrepareCreation(std::move(Request), {}, Dialog.TakePassword());
            if (!Prepared.HasValue() || !Bridge->FileJobs()->Submit(std::move(Prepared.Value()), tr("커밋 전체 압축"), {}, {}, Dialog.Background()).HasValue())
                notice(tr("커밋 전체를 압축할 수 없습니다."));
            return;
        }
        if (!Configure()) return;
        auto& Request = Input;
        const auto Path = QDir::toNativeSeparators(Target);
        Request.destination_ = {Path.startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local, Path.toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(Request.destination_.kind_, MakeNativeReadProvider(Request.destination_.kind_));
        hc::ui::GitCopyDialog::Apply(Request, Choices.conflict_, Choices.parents_);
        if (Choices.rename_) hc::ui::GitCopyDialog::UseTargetName(Request);
        if (!Bridge->FileJobs()->Submit(std::move(Request), {}, false, Choices.background_).HasValue())
            notice(tr("복사를 시작할 수 없습니다."));
    });
}

namespace
{
    // 기존 VFS 열 ID 규약을 사용한다. 같은 ID로 저장한 너비와 열 순서를 로컬 폴더에 적용하지 않는다.
    const QUuid TreeId("537fd665-6e8c-41e9-bdaf-ac9d76b7cd63");
    const QUuid ChangesId("4f2f183b-4ff1-4fee-983b-fe535e14eab6");

    hc::columns::ColumnProfile ProfileFor(bool Changed, const QString& Label, const QByteArray& Peer)
    {
        using namespace hc::columns;
        ColumnProfile Profile;
        Profile.id_ = Changed ? ChangesId : TreeId;
        Profile.title_ = QObject::tr("커밋 폴더");
        const QStringList Fields = Changed ? QStringList{"file.name", git::DifferenceColumn, git::OldSizeColumn, git::NewSizeColumn}
            : QStringList{"file.name", "file.size", git::DifferenceColumn, git::DateColumn};
        const QStringList Titles = Changed ? QStringList{QObject::tr("경로"), QObject::tr("달라진 점"), Label, Peer.isEmpty() ? QObject::tr("현재") : git::ShortId(Peer)}
            : QStringList{QObject::tr("이름"), QObject::tr("크기"), Peer.isEmpty() ? QObject::tr("현재와") : QObject::tr("반대편과"), QObject::tr("마지막 변경")};
        const auto Key = Changed ? "gitChanges" : "gitCommit";
        const auto Saved = DecodeProfile(hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject().value(Key).toObject());
        if (Saved && Saved->id_ == Profile.id_ && Saved->columns_.size() == Fields.size()) {
            auto Restored = *Saved;
            bool Valid = true;
            for (auto& Column : Restored.columns_) {
                const auto Position = Fields.indexOf(Column.fieldId_);
                if (Position < 0) { Valid = false; break; }
                Column.title_ = Titles[Position];
            }
            if (Valid) return Restored;
        }
        // ‘반대편 없음’까지 보이도록 기본 너비만 바꾼다. 사용자가 저장한 열은 위에서 그대로 돌려준다.
        static constexpr int Widths[3][4]{{55, 12, 13, 20}, {59, 15, 13, 13}, {52, 12, 16, 20}};
        for (int I = 0; I < 4; ++I) {
            ColumnDefinition Column;
            Column.id_ = QUuid::createUuidV5(Profile.id_, Fields[I].toUtf8());
            Column.fieldId_ = Fields[I];
            Column.title_ = Titles[I];
            Column.alignment_ = (Changed ? I >= 2 : I == 1) ? Qt::AlignRight : Qt::AlignLeft;
            if (I == 1 && !Changed) Column.format_.size_ = SizeFormat::Adaptive;
            for (auto& Width : Column.widths_) {
                Width.mode_ = hc::view::WidthMode::Flexible;
                Width.unit_ = hc::view::WidthUnit::Percent;
                Width.value_ = Widths[Changed ? 1 : Peer.isEmpty() ? 0 : 2][I];
            }
            Profile.columns_.append(Column);
        }
        Profile.primaryNameId_ = Profile.columns_.front().id_;
        Profile.sorts_ = {{Profile.primaryNameId_, Qt::AscendingOrder}};
        if (Changed) {
            ProfileGrouping Groups;
            Groups.levels_.append({true, Profile.columns_[1].id_});
            Profile.grouping_ = Groups;
        }
        return Profile;
    }

    using namespace hc::storage;
    class DeltaCursor final : public IEntryCursor
    {
    public:
        explicit DeltaCursor(std::vector<EntrySnapshot> Rows) : rows_(std::move(Rows)) {}
        Task<EntryPage> Next(std::size_t Max, OperationContext Context) override
        {
            EntryPage Page;
            const auto End = position_ + std::min(Max, rows_.size() - position_);
            while (position_ < End) Page.entries_.push_back(std::move(rows_[position_++]));
            Page.end_ = position_ == rows_.size();
            return Ready<EntryPage>(std::move(Page));
        }
    private:
        std::vector<EntrySnapshot> rows_;
        std::size_t position_ = 0;
    };

    // 경로를 한 줄로 보이지만 복사와 미리 보기는 실제 원본 이름, 리비전, 공급자를 쓴다.
    class DeltaProvider final : public IStorageProvider
    {
    public:
        struct Origin { Reader provider_; EntrySnapshot entry_; };
        std::vector<EntrySnapshot> rows_;
        std::map<std::string, Origin> origins_;
        Reader base_;
        std::shared_ptr<const DeltaProvider> listing_;
        QHash<QByteArray, Reader> copies_;
        ProviderId Id() const override { return base_->Id(); }
        Task<SupportDecision> Supports(Operation Op, OperationContext Context) override { return base_->Supports(Op, Context); }
        Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator, OperationContext) override
        {
            std::unique_ptr<IEntryCursor> Cursor = std::make_unique<DeltaCursor>(rows_);
            return Ready<std::unique_ptr<IEntryCursor>>(std::move(Cursor));
        }
        Task<EntrySnapshot> Stat(ResourceId Id, OperationContext Context) override
        {
            if (const auto Source = origin(Id)) {
                if (!listing_) return Ready<EntrySnapshot>(rowsFor(*Source, Id));
                // 작업 폴더에만 있는 행도 원래 공급자에서 다시 확인한다.
                auto Item = Source->provider_->Stat(Source->entry_.id_, Context).get();
                if (!Item.HasValue()) return Ready<EntrySnapshot>(Item.Failure());
                if (Item.Value().id_ != Source->entry_.id_)
                    return Ready<EntrySnapshot>(Error{ErrorCategory::StaleRevision, "git-source-changed"});
                Item.Value().id_ = Id;
                Item.Value().locator_ = {LocatorKind::Plugin, Id.key_};
                return Ready<EntrySnapshot>(std::move(Item.Value()));
            }
            return base_->Stat(Id, Context);
        }
        Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext Context) override
        {
            if (const auto Source = origin(Id)) return Source->provider_->OpenRead(Source->entry_.id_, Context);
            return base_->OpenRead(Id, Context);
        }
    private:
        std::optional<Origin> origin(const ResourceId& Id) const
        {
            const auto& Entries = listing_ ? listing_->origins_ : origins_;
            const auto It = Entries.find(Id.key_);
            if (It == Entries.end()) return {};
            auto Source = It->second;
            if (listing_) {
                if (const auto At = git::ParseLocation(Source.entry_.locator_)) {
                    Source.provider_ = copies_.value(At->commit_, Source.provider_);
                    Source.entry_.id_.revision_ = Id.revision_;
                }
            }
            return Source;
        }
        static EntrySnapshot rowsFor(const Origin& Source, const ResourceId& Id)
        {
            auto Result = Source.entry_;
            Result.id_ = Id;
            Result.locator_ = {LocatorKind::Plugin, Id.key_};
            return Result;
        }
    };

    struct Details
    {
        QList<git::Change> changes_;
        QVariantHash table_;
        std::shared_ptr<DeltaProvider> listing_;
        int untracked_ = 0;
        bool failed_ = false;
    };
    QString ChangeName(git::ChangeKind Kind, bool Flat, bool Peer)
    {
        switch (Kind) {
        case git::ChangeKind::Added: return QObject::tr("추가");
        case git::ChangeKind::Deleted: return Flat ? QObject::tr("삭제") : Peer ? QObject::tr("반대편 없음") : QObject::tr("현재 없음");
        case git::ChangeKind::Renamed: return QObject::tr("이름 바뀜");
        default: return Flat ? QObject::tr("내용 바뀜") : QObject::tr("다름");
        }
    }

    Details LoadDetails(const Prepared& Data, const gui::DiffRequest& Sides, bool Changed, bool CommitFiles,
        const std::optional<QList<git::Change>>& Cached, int Untracked, std::stop_token Token)
    {
        OperationContext Context;
        Context.stopToken_ = Token;
        Details Result;
        const auto Repo = Data.repository_;
        const auto& At = Data.at_;
        const auto Prefix = At.path_.isEmpty() ? QByteArray{} : At.path_ + '/';
        const auto Peer = CommitFiles ? QByteArray{} : Sides.new_.commit_;
        Result.untracked_ = Untracked;
        const bool NoWork = !CommitFiles && Peer.isEmpty() && Repo->Info().bare_;
        const auto Changes = CommitFiles ? Repo->CommitChanges(Sides.new_.commit_, 0, Context)
            : !Peer.isEmpty() ? Repo->TreeChanges(Sides.old_.commit_, Peer, Context)
            : NoWork || Cached ? git::Result<QList<git::Change>>(Cached.value_or(QList<git::Change>{}))
            : Repo->WorkChanges(At.commit_, &Result.untracked_, Context);
        auto Base = git::MakeProvider(Repo, At.commit_);
        auto Other = Peer.isEmpty() ? MakeNativeReadProvider(LocatorKind::Local) : git::MakeProvider(Repo, Peer);
        if (Changed) {
            Result.listing_ = std::make_shared<DeltaProvider>();
            Result.listing_->base_ = Base;
        }
        if (Changes.HasValue()) {
            Result.changes_ = Changes.Value();
            if (!NoWork) Result.table_["default"] = QObject::tr("같음");
        } else Result.failed_ = true;
        for (const auto& Change : std::as_const(Result.changes_)) {
            if (Token.stop_requested()) return {};
            const auto Group = ChangeName(Change.kind_, Changed, !Peer.isEmpty());
            const auto Name = Change.noLongerTracked_ ? QObject::tr("추적 안 함") :
                Change.comparisonUnavailable_ ? QObject::tr("확인 안 됨") :
                Changed && Change.kind_ == git::ChangeKind::Renamed ? QObject::tr("이름") :
                Changed && Change.kind_ != git::ChangeKind::Added && Change.kind_ != git::ChangeKind::Deleted ? QObject::tr("내용") : Group;
            const auto Status = [&](bool Folder) {
                return QVariantHash{{"1", Folder ? QObject::tr("다름") : Name},
                    {"kind", int(Folder ? git::ChangeKind::Modified : Change.kind_)},
                    {"untracked", !Folder && Change.noLongerTracked_}, {"unknown", !Folder && Change.comparisonUnavailable_},
                    {"peer", !Changed && !Peer.isEmpty()}};
            };
            if (!Changed) {
                for (const auto& Path : {Change.oldPath_, Change.newPath_}) {
                    if (!Path.startsWith(Prefix) || Path.isEmpty()) continue;
                    const auto End = Path.indexOf('/', Prefix.size());
                    const auto Child = git::Location{At.repository_, At.commit_, End < 0 ? Path : Path.left(End), End >= 0};
                    Result.table_[git::Address(Child)] = Status(End >= 0);
                }
                continue;
            }
            const bool Addition = Change.oldPath_.isEmpty();
            const auto Path = Addition || (CommitFiles && !Change.newPath_.isEmpty()) ? Change.newPath_ : Change.oldPath_;
            git::Location Source{At.repository_, At.commit_, Path, false};
            Reader Provider = Base;
            if (CommitFiles && Change.newPath_.isEmpty() && !Data.commit_.parents_.isEmpty()) {
                Source.commit_ = Data.commit_.parents_.front();
                Provider = git::MakeProvider(Repo, Source.commit_);
            } else if (!CommitFiles && Addition && !Peer.isEmpty()) {
                Source.commit_ = Peer;
                Provider = Other;
            }
            EntrySnapshot Row;
            const auto Key = git::Address(Source);
            const auto Id = (Addition || (CommitFiles && !Change.newPath_.isEmpty())) ? Change.newId_ : Change.oldId_;
            const auto Mode = (Addition || (CommitFiles && !Change.newPath_.isEmpty())) ? Change.newMode_ : Change.oldMode_;
            const auto Kind = Mode == 0160000 ? "submodule" : Mode == 0120000 ? "link" : Mode == 0100755 ? "executable" : "file";
            const bool Work = Addition && Peer.isEmpty() && !CommitFiles;
            if (Work) {
                const auto Relative = QString::fromUtf8(Path);
                if (Relative.toUtf8() != Path || Relative.contains(':') || Relative.contains('\\') || Relative.split('/').contains("..")
                    || QDir::isAbsolutePath(Relative) || Repo->Info().workTree_.isEmpty()) continue;
                const auto Native = QDir::toNativeSeparators(QDir(Repo->Info().workTree_).filePath(Relative));
                auto Resolved = Other->Resolve({LocatorKind::Local, Native.toStdString()}, Context).get();
                if (!Resolved.HasValue() || Resolved.Value().directory_) continue;
                Provider = Other;
                Row = Resolved.Value();
            } else {
                Row.id_ = {Provider->Id(), Key.toStdString(), IdentityScope::Persistent, ResourceRevision{Id.toStdString() + ":" + Kind}};
                Row.name_ = git::DisplayPath(Path).section('/', -1).toStdString();
                Row.attributes_ = FILE_ATTRIBUTE_NORMAL;
                Row.size_ = std::max<qint64>(0, Addition || (CommitFiles && !Change.newPath_.isEmpty()) ? Change.newSize_ : Change.oldSize_);
                Row.hints_["git.kind"] = Kind;
                Row.hints_["git.id"] = Id.toStdString();
                Row.locator_ = git::ToLocator(Source);
            }
            Result.listing_->origins_.emplace(Key.toStdString(), DeltaProvider::Origin{Provider, Row});
            Row.locator_ = git::ToLocator(Source);
            Row.id_.providerId_ = Base->Id();
            Row.id_.key_ = Key.toStdString();
            const auto Shown = Change.kind_ == git::ChangeKind::Renamed ?
                git::DisplayPath(Change.oldPath_) + " → " + git::DisplayPath(Change.newPath_) : git::DisplayPath(Path);
            Row.hints_["git.path"] = Shown.toStdString();
            Row.hints_["git.group"] = Group.toStdString();
            Row.hints_["caseSensitive"] = "1";
            Row.hints_["git.groupOrder"] = Change.kind_ == git::ChangeKind::Added ? "0" : Change.kind_ == git::ChangeKind::Deleted ?
                "1" : Change.kind_ == git::ChangeKind::Renamed ? "2" : "3";
            if (git::WindowsPath(Path)) Row.hints_["git.relative"] = Path.toStdString();
            else Row.hints_["git.copyError"] = "windows-name-invalid";
            QVariantHash Values = Status(false);
            if (Change.oldSize_ >= 0) Values["3"] = Change.oldSize_;
            if (Change.newSize_ >= 0) Values["4"] = Change.newSize_;
            Result.table_[Key] = Values;
            Result.listing_->rows_.push_back(std::move(Row));
        }
        Result.table_["done"] = true;
        return Result;
    }
}

namespace
{
    struct CopyCheck
    {
        Repo repository_;
        QSet<QByteArray> commits_;
        int pointers_ = 0;
    };

    bool CountPointers(CopyCheck& Check, const git::Location& At, const git::TreeEntry& Entry, const git::OperationContext& Context)
    {
        if (Context.stopToken_.stop_requested()) return false;
        if (Entry.kind_ == git::TreeKind::Folder) {
            const auto Children = Check.repository_->Tree(At.commit_, At.path_, Context);
            if (!Children.HasValue()) return false;
            for (const auto& Child : Children.Value()) {
                if (!git::WindowsPath(Child.name_)) continue;
                const auto Next = git::ChildOf(At, Child.name_, Child.kind_ == git::TreeKind::Folder);
                if (!CountPointers(Check, Next, Child, Context)) return false;
            }
        } else if ((Entry.kind_ == git::TreeKind::File || Entry.kind_ == git::TreeKind::Executable) && Entry.size_ <= 1024) {
            auto Head = Check.repository_->ReadBlobHead(Entry.id_, 1024, Context);
            if (!Head.HasValue()) return false;
            if (!Head.Value().truncated_ && git::IsLfsPointer(Head.Value().bytes_)) ++Check.pointers_;
        }
        return true;
    }

    CopyCheck CheckSources(const hc::operations::FileOperationRequest& Request, const git::Location& Root,
        bool Filtered, const QJsonObject& Options, std::stop_token Token, Repo Opened)
    {
        git::OperationContext Context;
        Context.stopToken_ = Token;
        if (!Opened) {
            auto Open = git::Repository::OpenId(Root.repository_, Options, Context);
            if (!Open.HasValue()) return {};
            Opened = Open.Value();
        }
        if (Opened->Info().id_ != Root.repository_) return {};
        CopyCheck Check{std::move(Opened), {Root.commit_}};
        const bool Inspect = Filtered && Check.repository_->Info().program_.lfsPath_.isEmpty();
        const auto Add = [&](const EntrySnapshot& Row) {
            if (Token.stop_requested()) return false;
            const auto At = git::ParseLocation(Row.locator_);
            if (!At || At->repository_ != Root.repository_) return false;
            Check.commits_.insert(At->commit_);
            if (!Inspect || Row.hints_.contains("git.copyError") || (Row.hints_.contains("git.path") && !Row.hints_.contains("git.id"))) return true;
            const auto Entry = Check.repository_->Entry(At->commit_, At->path_, Context);
            return Entry.HasValue() && CountPointers(Check, *At, Entry.Value(), Context);
        };
        if (Request.selection_) {
            for (quint64 Start = 0; Start < Request.selection_->Count();) {
                auto Page = Request.selection_->Read(Start, 512, Context);
                if (!Page.HasValue() || Page.Value().entries_.empty()) return {};
                for (const auto& Row : Page.Value().entries_) if (!Add(Row)) return {};
                Start += Page.Value().entries_.size();
            }
        } else for (const auto& Source : Request.sources_) if (!Add(Source.entry_)) return {};
        return Check;
    }
}

// 대화 상자, 붙여넣기, 끌어놓기가 모두 최종 대상이 정해진 뒤 이곳을 지난다.
// 클립보드는 원본 탭을 닫아도 쓸 수 있으므로 현재 탭 대신 보관한 주소로 공급자를 만든다.
git::Result<bool> GitPanel::ConfigureCopy(QWidget* Parent, hc::operations::FileOperationRequest& Request,
    const QString& Date, std::optional<bool> Filtered, bool Gather, Repo Opened)
{
    if (Request.sources_.empty() && !Request.selection_) return true;
    const auto Root = git::ParseLocation(Request.selection_ ? Request.selectionRoot_ : Request.sources_.front().entry_.locator_);
    if (!Root) return true;
    const auto Options = Settings();
    const auto Policy = OptionsFor(Date.isEmpty() ? Options["extractDate"].toString("last") : Date,
        Filtered.value_or(Options["extractContent"] == "filtered"));
    const auto Source = Request.selection_ ? Request.selection_->Provider() : Request.sources_.front().reader_;
    auto Listing = std::dynamic_pointer_cast<DeltaProvider>(Source);
    QPointer<QWidget> Window(Parent);
    std::stop_source Stop;
    // 창 활성화나 열 갱신도 선택 신호를 보낸다. 신호 횟수 대신 실제 원본 주소를 비교한다.
    const auto Selection = [Window] {
        QStringList Keys;
        auto* Panel = qobject_cast<CmpPanel*>(Window.data());
        if (!Panel) return Keys;
        const auto State = Panel->retrieveFocusState();
        if (!State) return Keys;
        if (auto* History = Page(State->SystemView)) {
            if (const auto Diff = History->CurrentDiff()) {
                Keys << Diff->repository_;
                for (const auto& Side : {Diff->old_, Diff->new_})
                    Keys << QString::fromLatin1(Side.commit_) << QString::fromLatin1(Side.path_.toBase64());
            }
        } else if (State->View && State->Model) {
            const auto* Grid = static_cast<CGridView*>(State->View);
            Keys = Grid->CaptureSelection();
            if (Keys.empty()) Keys << Grid->CaptureFocus();
            else Keys.sort();
            Keys.prepend(Panel->CurrentPath());
        }
        return Keys;
    };
    const auto Original = Policy.filtered_ ? Selection() : QStringList{};
    const auto Check = [&]() -> CopyCheck {
        QFutureWatcher<CopyCheck> Watcher;
        QEventLoop Loop;
        QProgressDialog Progress(tr("꺼낼 파일 확인 중…"), tr("취소"), 0, 0, Parent);
        Progress.setWindowModality(Qt::ApplicationModal);
        Progress.setMinimumDuration(700);
        connect(&Watcher, &QFutureWatcher<CopyCheck>::finished, &Loop, &QEventLoop::quit);
        connect(&Progress, &QProgressDialog::canceled, &Loop, [&] { Stop.request_stop(); Loop.quit(); });
        Watcher.setFuture(QtConcurrent::run([Request, Root, Token = Stop.get_token(), Policy, Options, Opened] {
            return CheckSources(Request, *Root, Policy.filtered_, Options, Token, Opened);
        }));
        if (!Watcher.isFinished()) Loop.exec();
        if (!Window || Stop.stop_requested() || !Watcher.isFinished()) return {};
        return Watcher.result();
    };
    const Error Missing{ErrorCategory::Unavailable, "git-copy-source-unavailable"};
    const Error Failed{ErrorCategory::Unavailable, "git-lfs-download-failed"};
    auto Verified = Check();
    if (!Window || Stop.stop_requested()) return false;
    if (!Verified.repository_) return Missing;
#ifdef QT_TESTLIB_LIB
    auto* TestPanel = qobject_cast<CmpPanel*>(Parent);
    const auto Offer = TestPanel ? TestPanel->Git()->offerForTest_ : std::function<CopyResult()>{};
    if (Offer) Verified.pointers_ = 1;
#endif
    if (Verified.pointers_) {
        const auto Install = [&]() -> CopyResult {
            // 내려받지 않기로 한 것은 취소가 아니다. 물어볼 수 없으므로 복사하지 못한 까닭을 알린다.
            if (Options["acquire"] == "never") return CopyResult::Disabled;
#ifdef QT_TESTLIB_LIB
            if (Offer) return Offer();
#endif
            auto& Installer = git::RuntimeInstaller::Shared();
            QEventLoop Waiting;
            const auto Finished = [&] {
                const auto State = Installer.State();
                return State == git::RuntimeState::Ready || State == git::RuntimeState::Failed || State == git::RuntimeState::Idle;
            };
            connect(Parent, &QObject::destroyed, &Waiting, &QEventLoop::quit);
            connect(&Installer, &git::RuntimeInstaller::sigChanged, &Waiting, [&] { if (Finished()) Waiting.quit(); });
            if (!gui::OfferLfs(Parent, Verified.repository_->Info().name_, Verified.pointers_)) return CopyResult::Cancelled;
            if (Window && !Finished()) Waiting.exec();
            if (Installer.State() == git::RuntimeState::Failed) return CopyResult::Failed;
            return Installer.State() == git::RuntimeState::Ready ? CopyResult::Ready : CopyResult::Cancelled;
        };
        const auto Result = Install();
        if (!Window || Result == CopyResult::Cancelled || Original != Selection()) return false;
        if (Result == CopyResult::Failed) return Failed;
        if (Result == CopyResult::Disabled) return Error{ErrorCategory::Unavailable, "git-lfs-disabled"};
        // 설치가 끝나면 이전 프로그램 경로를 갖고 있는 저장소만 새로 연다.
        Opened.reset();
        Verified = Check();
        if (!Window || Stop.stop_requested() || Original != Selection()) return false;
        if (!Verified.repository_) return Missing;
        if (Verified.repository_->Info().program_.lfsPath_.isEmpty()) return Failed;
    }
    auto Reader = git::MakeProvider(Verified.repository_, Root->commit_, Policy);
    if (Listing) {
        auto Bound = std::make_shared<DeltaProvider>();
        Bound->base_ = Reader;
        Bound->listing_ = Listing;
        for (const auto& Id : Verified.commits_)
            Bound->copies_[Id] = git::MakeProvider(Verified.repository_, Id, Policy);
        Reader = Bound;
    }
    for (auto& Source : Request.sources_) {
        if (Policy.filtered_) UseFilter(Source.entry_);
        if (Gather) Source.entry_.hints_["git.gather"] = "1";
        Source.reader_ = Reader;
    }
    if (Request.selection_) Request.selection_ = std::make_shared<CopySelection>(Request.selection_, Reader, Request.selectionRoot_, Policy.filtered_, Gather);
    return true;
}

void GitPanel::SaveColumns(CFSModel* Model, CGridView* Grid) const
{
    if (!Model || !Model->property("hc.git.columns").toBool() || !Grid) return;
    auto Profile = Grid->ColumnProfile();
    if (Profile.id_ != TreeId && Profile.id_ != ChangesId) return;
    if (const auto* Session = GitSession::For(Model); Session && Session->hiddenComparison_) {
        for (auto& Column : Profile.columns_)
            if (Column.id_ == Session->hiddenComparison_->id_) Column = *Session->hiddenComparison_;
    }
    auto& Store = hc::settings::AppSettings();
    auto Columns = Store.Read(hc::settings::Section::Columns).toObject();
    const auto Key = Profile.id_ == ChangesId ? "gitChanges" : "gitCommit";
    const auto Encoded = hc::columns::EncodeProfile(Profile);
    if (Columns.value(Key) != Encoded) {
        Columns[Key] = Encoded;
        Store.Put(hc::settings::Section::Columns, Columns);
    }
}

namespace
{
    bool SameChange(const git::Change& A, const git::Change& B)
    {
        const auto Key = [](const git::Change& C) {
            return std::tie(C.kind_, C.oldPath_, C.newPath_, C.oldId_, C.newId_, C.oldMode_, C.newMode_,
                C.oldSize_, C.newSize_, C.comparisonUnavailable_, C.noLongerTracked_);
        };
        return Key(A) == Key(B);
    }

    void PublishValues(CFSModel* Model, const QVariantHash& Values, const QString& Field)
    {
        if (Model->property("hc.git.values").toHash() == Values) return;
        Model->setProperty("hc.git.values", Values);
        if (!Model->rowCount() || !Model->columnCount()) return;
        Model->RefreshColumnRanks(Field);
        emit Model->dataChanged(Model->index(0, 0), Model->index(Model->rowCount() - 1, Model->columnCount() - 1));
    }
}

void GitPanel::refreshColumns(GitSession* Session, bool Changed, bool Recheck)
{
    auto* Model = static_cast<CFSModel*>(Session->parent());
    CGridView* Grid = nullptr;
    for (const auto& State : panel_->vecTabStates)
        if (State->Model == Model) Grid = static_cast<CGridView*>(State->View);
    if (!Grid) return;
    if (Recheck) {
        // 창 활성화가 겹쳐도 진행 중인 비교나 날짜 조회를 취소하지 않는다.
        if (Session->comparing_ || Session->rechecking_) {
            Session->recheckAgain_ = true;
            return;
        }
        Session->rechecking_ = true;
    } else {
        Session->columns_.request_stop();
        Session->columns_ = {};
        Session->rechecking_ = Session->recheckAgain_ = false;
        if (std::exchange(Session->rereadWork_, false)) Session->workChanges_.reset();
        SaveColumns(Model, Grid);
    }
    if (!git::IsGit(Model->WorkspaceLocation())) {
        Model->setProperty("hc.git.columns", {});
        Model->setProperty("hc.git.values", {});
        Model->setProperty("hc.git.originView", {});
        Model->setProperty("hc.git.display", {});
        if (Session->origin_) Grid->ApplyColumnProfile(*Session->origin_, CGridView::ApplyReason::Sync);
        return;
    }
    if (!Session->data_.repository_) return;
    const bool WasChanged = Session->changed_;
    Session->changed_ = Changed;
    if (!Changed) Session->parentComparison_ = false;
    using Side = gui::DiffSide;
    const auto& At = Session->data_.at_;
    const auto CommitSide = [&](const QByteArray& Id) {
        return Side{Side::Kind::Commit, Id, {}, Id == At.commit_ ? Session->label_ : Label({At.repository_, Id, {}, true})};
    };
    auto& Sides = Session->sides_;
    Sides.repository_ = At.repository_;
    Sides.old_ = CommitSide(At.commit_);
    Sides.new_ = Session->peer_.isEmpty() ? Side{Side::Kind::WorkFile, {}, {}, tr("현재")} : CommitSide(Session->peer_);
    if (Session->parentComparison_) {
        Sides.new_ = Sides.old_;
        Sides.old_ = Session->data_.commit_.parents_.isEmpty() ? Side{Side::Kind::None, {}, {}, tr("첫 커밋 전")} :
            CommitSide(Session->data_.commit_.parents_.front());
    }
    const bool Bare = Session->data_.repository_->Info().bare_ && Session->peer_.isEmpty();
    if (!Recheck) {
        if (WasChanged && !Changed) {
            Navigate(panel_->CurrentTabIndex(), git::Address(Session->data_.at_));
            return;
        }
        auto Profile = ProfileFor(Changed, Session->label_, Session->peer_);
        Grid->setProperty("hc.git.peer", !Session->peer_.isEmpty() && !Changed);
        Session->hiddenComparison_.reset();
        for (auto& Column : Profile.columns_) {
            if (Changed && Column.fieldId_ == git::OldSizeColumn) Column.title_ = Sides.old_.label_;
            if (Changed && Column.fieldId_ == git::NewSizeColumn) Column.title_ = Sides.new_.label_;
            if (Bare && !Changed && Column.fieldId_ == git::DifferenceColumn) {
                Session->hiddenComparison_ = Column;
                for (auto& Width : Column.widths_) Width.hidden_ = true;
            }
        }
        // 결과를 기다리는 동안 바꾼 너비와 정렬을 덮지 않도록 시작할 때만 적용한다.
        Grid->ApplyColumnProfile(Profile, CGridView::ApplyReason::Sync);
        Session->comparing_ = true;
    }
    const auto Token = Session->columns_.get_token();
    const bool Work = !Bare && !Session->parentComparison_ && Session->peer_.isEmpty();
    Background(Session, [Data = Session->data_, Sides, Token, Changed, CommitFiles = Session->parentComparison_,
        Cached = Session->workChanges_, Untracked = Session->workUntracked_, Recheck]() mutable -> std::optional<Details> {
        if (Recheck) {
            git::OperationContext Context;
            Context.stopToken_ = Token;
            int Count = 0;
            auto Fresh = Data.repository_->WorkChanges(Data.at_.commit_, &Count, Context);
            if (!Fresh.HasValue()) {
                Details Failed;
                Failed.failed_ = true;
                return Failed;
            }
            if (Cached && Count == Untracked && std::equal(Cached->cbegin(), Cached->cend(),
                Fresh.Value().cbegin(), Fresh.Value().cend(), SameChange)) return {};
            Cached = std::move(Fresh.Value());
            Untracked = Count;
        }
        return LoadDetails(Data, Sides, Changed, CommitFiles, Cached, Untracked, Token);
    }, [Session, Model, Grid, Token, Changed, Work, Recheck](std::optional<Details> Update) {
        auto* Owner = Session->controller();
        if (!Owner || Token.stop_requested() || !git::IsGit(Model->WorkspaceLocation())) return;
        Session->comparing_ = Session->rechecking_ = false;
        const auto Again = qScopeGuard([&] {
            if (!Token.stop_requested() && std::exchange(Session->recheckAgain_, false) && Owner->session() == Session)
                Owner->refreshColumns(Session, Changed, true);
        });
        if (!Update || (Recheck && Update->failed_)) return;
        auto& Result = *Update;
        if (Work && !Result.failed_) {
            Session->workChanges_ = Result.changes_;
            Session->workUntracked_ = Result.untracked_;
        }
        if (Recheck && !Changed) {
            const auto Previous = Model->property("hc.git.values").toHash();
            for (auto It = Previous.cbegin(); It != Previous.cend(); ++It) {
                const auto Date = It.value().toHash().value("2");
                if (!Date.isValid()) continue;
                auto Values = Result.table_.value(It.key()).toHash();
                Values["2"] = Date;
                Result.table_[It.key()] = Values;
            }
        }
        Session->changes_ = std::move(Result.changes_);
        Session->untracked_ = Result.untracked_;
        PublishValues(Model, Result.table_, git::DifferenceColumn);
        // 먼저 비교와 빠른 보기를 풀어 주고, 늦은 날짜는 이미 고른 정렬 · 열 너비를 덮지 않는다.
        if (!Recheck && !Changed && Settings()["lastChange"].toBool(true)) {
            Background(Session, [Data = Session->data_, Token] {
                git::OperationContext Context;
                Context.stopToken_ = Token;
                QList<git::LastChange> Dates;
                (void)Data.repository_->LastChanges(Data.at_.commit_, Data.at_.path_, false, [&](const QList<git::LastChange>& Items) {
                    Dates.append(Items);
                    return !Token.stop_requested();
                }, Context);
                return Dates;
            }, [Session, Model, Token](const QList<git::LastChange>& Dates) {
                if (Token.stop_requested()) return;
                auto Table = Model->property("hc.git.values").toHash();
                const auto& Root = Session->data_.at_;
                for (const auto& Date : Dates) for (bool Folder : {false, true}) {
                    const auto Key = git::Address({Root.repository_, Root.commit_, Date.path_, Folder});
                    auto Values = Table.value(Key).toHash();
                    Values["2"] = Date.date_.toLocalTime();
                    Table[Key] = Values;
                }
                PublishValues(Model, Table, git::DateColumn);
            });
        }
        if (Result.failed_ && Owner->session() == Session) Owner->notice(tr("비교할 버전의 차이를 읽을 수 없습니다."));
        if (Changed && Result.listing_) {
            // 이미 보던 목록을 바꿔 끼울 때는 커서와 선택, 스크롤 자리를 지킨다.
            if (Model->GetRoot() && Model->GetRoot()->property("hc.git.changed").toBool()) {
                for (const auto& Tab : Owner->panel_->vecTabStates) if (Tab->Model == Model) {
                    Tab->workspace_.selection_ = Grid->CaptureSelection();
                    Tab->workspace_.focus_ = Grid->CaptureFocus();
                    Tab->searchScroll_ = Grid->CaptureScrollState();
                    Tab->restoreSelection_ = true;
                    break;
                }
            }
            Session->publishing_ = true;
            auto Root = Session->data_.at_;
            Root.path_.clear();
            auto Provider = nsHC::TySpFileSystem(new nsHC::CFSPlugin(git::ToLocator(Root), Result.listing_, {}));
            Provider->setProperty("hc.git.changed", true);
            Model->SetRoot(Provider);
            Model->Refresh();
        }
        const auto Pending = std::exchange(Session->pendingPreview_, QPersistentModelIndex{});
        if (Pending.isValid() && Owner->session() == Session && Owner->panel_->activePanel_ && !Session->comparing_) {
            const auto Index = Grid->ViewIndex(Pending);
            if (Index.isValid() && !Owner->Execute("hc.viewer.quick", Index)) {
                if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge())
                    Bridge->RunFrom(Owner, [&](CommandWindow*) { (void)Bridge->Dispatch("hc.viewer.quick", {}, "git-view", Index); });
            }
        }
        if (Owner->session() == Session) {
            Owner->panel_->syncPanelChrome();
            emit Owner->panel_->sigTerminalChanged();
        }
    });
}
