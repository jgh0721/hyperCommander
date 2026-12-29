#include "stdafx.h"
#include "cmpPanel.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
#include "UniqueLibs/remote/peer/ui/questions.hpp"
#include "UniqueLibs/remote/peerDrives.hpp"
#include "UniqueLibs/solTCPluginMgr.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmwidgets/DriveButton.h>
#include <fmwidgets/StatusDot.h>

/// 플랫폼/프레임워크 헤더파일

#include <QtConcurrent>

// 다른 PC(hc://)를 고르고 보이는 부분. 연결 상태 표시는 cmpPanelRemote.cpp 가 맡는다(시안 PeerLocation · PeerPanel).

namespace {
namespace RemotePanel = hc::remote::panel;
using RemotePanel::State;

// 마지막으로 받은 드라이브. 메뉴를 다시 열면 먼저 보이고 새 값이 오면 제자리에서 바꾼다. UI 스레드에서만 쓴다.
QHash<QString, QList<RemotePanel::PeerDrive>>& KnownDrives()
{
    static QHash<QString, QList<RemotePanel::PeerDrive>> Value;
    return Value;
}

QString StateText(State Current)
{
    switch (Current) {
    case State::Ready: return CmpPanel::tr("연결됨");
    case State::Connecting: return CmpPanel::tr("연결 중");
    case State::Waiting: return CmpPanel::tr("응답 필요");
    case State::Retrying: return CmpPanel::tr("다시 연결 중");
    case State::Updating: return CmpPanel::tr("업데이트 중");
    default: return CmpPanel::tr("연결 안 됨 · 고르면 연결");
    }
}

QString DriveText(const RemotePanel::PeerDrive& Drive, const QString& Pc)
{
    auto Text = Drive.path_ + (Drive.label_.isEmpty() ? QString() : "  " + Drive.label_);
    if (Drive.Network()) Text += '\t' + CmpPanel::tr("%1에서 연결한 네트워크 드라이브").arg(Pc);
    else if (Drive.free_ >= 0 && Drive.total_ > 0) {
        const auto Style = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true));
        Text += '\t' + CmpPanel::tr("여유 %1 / %2").arg(GetFormattedSizeText(Drive.free_, Style), GetFormattedSizeText(Drive.total_, Style));
    }
    return Text.replace('&', "&&");
}

// 머리 줄이 좁으면 숫자 중간에서 잘린 용량 대신 여유 공간만 보인다. 전체는 도움말에 있다.
class CapacityFit final : public QObject {
public:
    explicit CapacityFit(QLabel* Owner) : QObject(Owner), owner_(Owner) { Owner->installEventFilter(this); }
    void SetText(const QString& Text)
    {
        full_ = Text;
        fit();
    }
    bool eventFilter(QObject*, QEvent* Event) override
    {
        if (Event->type() == QEvent::Resize && !shown_.isEmpty() && owner_->text() == shown_) fit();
        return false;
    }

private:
    void fit()
    {
        const bool Room = owner_->fontMetrics().horizontalAdvance(full_) <= owner_->contentsRect().width();
        shown_ = Room ? full_ : full_.section(" / ", 0, 0);
        owner_->setText(shown_);
        owner_->setToolTip(Room ? QString() : full_);
    }
    QLabel* owner_;
    QString full_, shown_;
};

QAction* Caption(QMenu* Menu, const QString& Text)
{
    auto* Item = new QAction(QString(Text).replace('&', "&&"), Menu);
    Item->setEnabled(false);
    Item->setObjectName("hc.location.header");
    Item->setProperty("fm.menuCaption", true);
    auto Font = QApplication::font("QMenu");
    Font.setPointSizeF(std::max(7.0, Font.pointSizeF() - 1.5));
    Item->setFont(Font);
    return Item;
}
}

void CmpPanel::setRemoteVolume(const QString& Text)
{
    if (!remoteVolume_) remoteVolume_ = new CapacityFit(ui.lblVolumeStatus);
    static_cast<CapacityFit*>(remoteVolume_)->SetText(Text);
}

void CmpPanel::addPeerLocations(QMenu* Menu)
{
    // 이름과 용량이 떨어져 보이지 않는 범위에서 패널 머리 줄과 폭을 맞춘다.
    Menu->setMinimumWidth(std::min(ui.horizontalLayout->contentsRect().width(), 700));
    auto& Links = RemotePanel::Sessions::Shared();
    const auto Computers = RemotePanel::pcSource ? RemotePanel::pcSource(true) : QList<RemotePanel::Pc>();
    QList<RemotePanel::Pc> Others;
    for (const auto& Pc : Computers) {
        if (!Pc.visible_) continue;
        if (Links.Status(Pc.id_) != State::Ready) { Others.append(Pc); continue; }
        Menu->addSeparator();
        auto* Title = Caption(Menu, Pc.name_);
        Title->setProperty("fm.afterLabelIcon", RemotePanel::StatusIcon(Menu, State::Ready));
        Title->setProperty("fm.afterLabelText", StateText(State::Ready));
        Title->setData(Pc.id_);
        Menu->addAction(Title);
        // 늦게 온 드라이브가 이 묶음 안에 들어가도록 끝을 표시해 둔다.
        auto* End = Menu->addAction(QString());
        End->setVisible(false);
        fillPeerDrives(Menu, End, Pc.id_, Pc.name_);
    }
    Menu->addSeparator();
    Menu->addAction(Caption(Menu, tr("다른 PC")));
    const auto Ink = fm::style::themeColorsFor(Menu)[fm::style::Token::Fg];
    for (const auto& Pc : std::as_const(Others)) {
        const auto Status = Links.Status(Pc.id_);
        auto* Choice = Menu->addAction(fm::style::glyphIcon(fm::style::Glyph::Computer, Ink, 16),
            QString(Pc.name_).replace('&', "&&") + '\t' + StateText(Status));
        // 실패한 연결도 고르면 다시 연결하므로 '연결 안 됨'으로 같다.
        Choice->setProperty("fm.afterLabelIcon", RemotePanel::StatusIcon(Menu, Status == State::Failed ? State::Offline : Status));
        Choice->setObjectName("hc.location.pc");
        Choice->setData(Pc.id_);
        connect(Choice, &QAction::triggered, this, [this, Id = Pc.id_] { ChangeCurrentPath("hc://" + Id + '/', {}); });
    }
    auto* Add = Menu->addAction(fm::style::glyphIcon(fm::style::Glyph::PlusSmall, Ink, 12), tr("PC 추가…"));
    Add->setObjectName("hc.location.pc.add");
    connect(Add, &QAction::triggered, this, &CmpPanel::AddPeerComputer);
}

void CmpPanel::AddPeerComputer()
{
    auto* Dialog = hc::remote::peer::ui::AddComputer(window(),
        RemotePanel::Sessions::Shared().Ensure(hc::settings::Paths().directory_),
        [Guard = QPointer<CmpPanel>(this)](const QString& Id) { if (Guard) Guard->ChangeCurrentPath("hc://" + Id + '/', {}); });
    if (!Dialog) return;
    Dialog->setAttribute(Qt::WA_DeleteOnClose);
    Dialog->open();
}

void CmpPanel::fillPeerDrives(QMenu* Menu, QAction* End, const QString& Id, const QString& Name)
{
    const auto Location = RemotePanel::ParsePath("hc://" + Id + '/');
    const auto Server = Location ? RemotePanel::Sessions::Shared().Server(*Location, {}) : std::nullopt;
    if (!Server) return;
    const auto Rows = std::make_shared<QList<QPointer<QAction>>>();
    const auto Show = [this, Menu, Id, Name, Rows, End = QPointer<QAction>(End)](const QList<RemotePanel::PeerDrive>& Drives) {
        if (!End) return;
        for (const auto& Old : std::as_const(*Rows)) delete Old.data();
        Rows->clear();
        for (const auto& Drive : Drives) {
            auto* Action = new QAction(fm::style::themedGlyphIcon(Drive.Network() ? fm::style::Glyph::Network : fm::style::Glyph::Drive, Menu),
                DriveText(Drive, Name), Menu);
            Action->setObjectName("hc.location.pc.drive");
            Action->setProperty("fm.labelColumn", 32);
            Action->setData(RemotePanel::Path(Drive.at_));
            connect(Action, &QAction::triggered, this, [this, Uri = RemotePanel::Path(Drive.at_)] { ChangeCurrentPath(Uri, {}); });
            Menu->insertAction(End, Action);
            Rows->append(Action);
        }
    };
    const auto Note = [Menu, Rows, End = QPointer<QAction>(End)](const QString& Text) {
        if (!End) return;
        auto* Action = new QAction(Text, Menu);
        Action->setEnabled(false);
        Action->setObjectName("hc.location.pc.note");
        Menu->insertAction(End, Action);
        Rows->append(Action);
    };
    if (const auto Known = KnownDrives().value(Id); !Known.isEmpty()) Show(Known);
    else Note(tr("드라이브를 읽는 중…"));

    using Answer = hc::storage::Result<QList<RemotePanel::PeerDrive>>;
    auto* Reading = new QFutureWatcher<Answer>(this);
    connect(Reading, &QFutureWatcherBase::finished, this, [this, Reading, Show, Note, Rows, Server, Id, Name] {
        const auto Result = Reading->result();
        Reading->deleteLater();
        auto& Known = KnownDrives()[Id];
        if (!Result.HasValue()) {
            if (Known.isEmpty()) { Show({}); Note(tr("드라이브 목록을 가져오지 못했습니다")); }
            return;
        }
        auto Drives = Result.Value();
        bool Same = Drives.size() == Known.size();
        for (qsizetype Index = 0; Index < Drives.size(); ++Index) {
            const auto Old = std::find_if(Known.cbegin(), Known.cend(), [&](const auto& One) { return One.at_ == Drives[Index].at_; });
            if (Old == Known.cend()) { Same = false; continue; }
            Same = Same && Old - Known.cbegin() == Index && Old->type_ == Drives[Index].type_;
            Drives[Index].label_ = Old->label_;
            Drives[Index].free_ = Old->free_;
            Drives[Index].total_ = Old->total_;
        }
        Known = Drives;
        auto& Roots = RemotePanel::pcRoots[Id];
        Roots.clear();
        for (const auto& One : std::as_const(Drives)) Roots.append(RemotePanel::Path(One.at_));
        // 메뉴가 열려 있는 동안 고르고 있는 줄을 지우지 않는다.
        if (!Same) Show(Drives);
        // 이름과 용량은 드라이브마다 따로 묻는다. 멈춘 네트워크 드라이브 하나가 나머지를 막지 않는다.
        for (qsizetype Index = 0; Index < Drives.size(); ++Index) {
            const auto At = Drives[Index].at_;
            auto* Reply = new QFutureWatcher<hc::remote::Frame>(this);
            connect(Reply, &QFutureWatcherBase::finished, this, [Reply, Server, Id, Name, At, Row = Rows->value(Index)] {
                Reply->deleteLater();
                if (Reply->future().resultCount() != 1 || Reply->result().kind_ != hc::remote::Kind::Response) return;
                const auto Item = Server->Snapshot(At, Reply->result().Fields().value(2).toMap());
                if (!Item.HasValue()) return;
                const auto Drive = RemotePanel::ReadDrive(Item.Value());
                for (auto& One : KnownDrives()[Id]) if (One.at_ == At) One = Drive;
                if (Row) Row->setText(DriveText(Drive, Name));
            });
            Reply->setFuture(Server->client_->Submit({"fs.stat", Id, 0, 15000, {{1, RemotePanel::Path(At)}, {7, true}}}).result_);
        }
    });
    Reading->setFuture(QtConcurrent::run([Server = *Server]() -> Answer {
        hc::storage::OperationContext Context;
        Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        return RemotePanel::PeerDrives(Server, Context);
    }));
}

// Enter나 두 번 누르기로 연 원격 파일. 압축 파일은 안으로 들어가고 나머지는 보기 창으로 연다.
// 원격 주소를 윈도우에 넘기면 엉뚱한 프로그램이 뜬다.
bool CmpPanel::openRemoteFile(const QModelIndex& Index)
{
    const auto State = retrieveFocusState();
    auto* Model = State ? static_cast<CFSModel*>(State->Model) : nullptr;
    const auto Item = Model ? Model->GetFileInfo(Index) : nsHC::TySpFileSource{};
    if (!Item || !Item->storageEntry_ || !RemotePanel::IsRemote(Item->storageEntry_->locator_)) return false;
    const auto& Hints = Item->storageEntry_->hints_;
    if (const auto Linked = Hints.find("linkDirectory"); Linked != Hints.end() && Linked->second == "1") {
        Model->ChangeDirectory(Index);
        return true;
    }
    if (TyStPlugInMgr::GetInstance()->RetrieveWCXByExts(Item->Ext_, Item->Name_).isEmpty()) {
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->ExecuteFrom(this, "hc.viewer.open");
        return true;
    }
    const auto Started = Model->EnterFile(Index);
    if (!Started.HasValue()) emit Model->sigNavigationFailed(QString::fromStdString(Started.Failure().code_));
    return true;
}

bool CmpPanel::syncPeerDrive(const hc::storage::Locator& Where)
{
    if (!RemotePanel::IsPeer(Where)) return false;
    // 위치 단추에는 PC 이름과 드라이브까지만 보인다. 나머지는 경로 막대에 있다.
    const auto Folder = RemotePanel::PcFolder(Where);
    drive_->setProperty("fm.remote", false);
    drive_->setText(RemotePanel::PcLabel(RemotePanel::Id(Where)) + (Folder.isEmpty() ? QString() : ' ' + Folder.left(2)));
    return true;
}

QString CmpPanel::peerStatusText(const hc::storage::Locator& Where) const
{
    if (!RemotePanel::IsPeer(Where)) return {};
    const auto Id = RemotePanel::Id(Where);
    const auto Name = RemotePanel::PcLabel(Id);
    return RemotePanel::Sessions::Shared().ReadOnly(Id) ? tr("%1에서는 읽기만 할 수 있습니다").arg(Name) : tr("작업은 %1에서 실행").arg(Name);
}
