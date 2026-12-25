#include "stdafx.h"
#include "cmpPanel.hpp"

/// 모듈

/// UIs
#include "UIs/panelPathBar.hpp"
#include "UIs/recycleBar.hpp"
#include "UIs/Components/cmpView.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/cmnHCUtils.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/recycle/recycleProvider.hpp"
#include "UniqueLibs/recycle/recycleView.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractProxyModel>
#include <QApplication>
#include <QFutureWatcher>
#include <QMenu>
#include <QSignalBlocker>
#include <QTabBar>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <fmstyle/MenuIcons.h>

DECLARE_CMNLIBSV2_NAMESPACE

using hc::recycle::PanelView;
using hc::ui::RecycleNotice;

namespace {
QString driveOf(const PanelView& View) { return View.volume_.endsWith(u'\\') ? View.volume_.chopped(1) : View.volume_; }

std::vector<RecycleNotice> standingNotices(const PanelView& View, const hc::recycle::ViewSummary& Summary)
{
    using Tone = RecycleNotice::Tone;
    std::vector<RecycleNotice> Notices;
    switch (View.kind_) {
    case PanelView::Kind::Drive:
    case PanelView::Kind::Everywhere:
        if (Summary.unknown_)
            Notices.push_back({"unknown", Tone::Warning, QObject::tr("%1개는 원래 이름을 알 수 없습니다.").arg(Summary.unknown_),
                QObject::tr("정보 파일이 없거나 손상되어 실제 파일 이름으로 보입니다. 다른 위치로는 복원할 수 있습니다."),
                {{"hc.recycle.restoreUnknown", QObject::tr("다른 위치로 복원…"), 'P'}}});
        if (Summary.unreadable_ && Summary.items_)
            Notices.push_back({"unreadable", Tone::Warning, QObject::tr("드라이브 %1개의 휴지통을 읽지 못했습니다.").arg(Summary.unreadable_),
                QObject::tr("읽은 드라이브의 항목만 보입니다."), {}});
        break;
    case PanelView::Kind::Others:
        if (!Summary.items_) break;
        if (Summary.unreadable_)
            Notices.push_back({"others", Tone::Info, QObject::tr("사용자 폴더 %1개를 읽지 못했습니다.").arg(Summary.unreadable_),
                QObject::tr("관리자 권한으로 열면 나머지 항목도 볼 수 있습니다."),
                {{"hc.recycle.elevate", QObject::tr("관리자 권한으로 열기…"), 'A', false, true}, {"hc.recycle.open", QObject::tr("내 휴지통으로"), 'B'}}});
        else
            Notices.push_back({"others", Tone::Info, QObject::tr("다른 사용자가 이 드라이브에서 지운 항목입니다."),
                Summary.elevated_ ? QObject::tr("관리자 권한으로 읽었습니다. 볼 수 있고 영구 삭제할 수 있습니다.") : QObject::tr("볼 수 있고 영구 삭제할 수 있습니다."),
                {{"hc.recycle.open", QObject::tr("내 휴지통으로"), 'B'}}});
        break;
    case PanelView::Kind::Inside:
        Notices.push_back({"inside", Tone::Info, QObject::tr("삭제한 폴더의 내용입니다."),
            View.original_.isEmpty() ? QObject::tr("원래 위치는 알 수 없습니다.") : QObject::tr("원래 위치: %1").arg(View.original_),
            View.original_.isEmpty() || !View.own_ ? std::vector<RecycleNotice::Action>{} : std::vector<RecycleNotice::Action>{{"hc.recycle.restoreFolder", QObject::tr("폴더 전체 복원"), 'R'}}});
        break;
    case PanelView::Kind::Raw:
        Notices.push_back({"raw", Tone::Warning, QObject::tr("실제 파일 구조로 보고 있습니다."),
            QObject::tr("여기서 바꾸거나 지우면 복원하지 못할 수 있습니다."), {{"hc.recycle.open", QObject::tr("휴지통으로 보기"), 'B'}}});
        break;
    case PanelView::Kind::None: break;
    }
    return Notices;
}

std::optional<hc::ui::RecyclePage::Content> emptyPage(const PanelView& View, const hc::recycle::ViewSummary& Summary)
{
    if (Summary.items_) return {};
    const auto Drive = driveOf(View);
    if (View.kind_ == PanelView::Kind::Others) {
        if (Summary.unreadable_)
            return hc::ui::RecyclePage::Content{"denied", QObject::tr("다른 사용자의 휴지통은 관리자 권한이 필요합니다"),
                QObject::tr("Windows는 사용자마다 휴지통 폴더를 따로 두고 서로 볼 수 없게 막습니다. 관리자 권한으로 열면 이 패널에서 이름과 삭제한 날짜를 볼 수 있습니다."),
                QObject::tr("내 휴지통은 권한 없이 그대로 쓸 수 있습니다."),
                {{"hc.recycle.elevate", QObject::tr("관리자 권한으로 열기…"), 'A', true, true}, {"hc.recycle.open", QObject::tr("내 휴지통으로"), 'B'}}, true};
        return hc::ui::RecyclePage::Content{"others", QObject::tr("다른 사용자가 %1에서 지운 항목이 없습니다").arg(Drive), {}, {},
            {{"hc.recycle.open", QObject::tr("내 휴지통으로"), 'B', true}}};
    }
    if (View.kind_ == PanelView::Kind::Everywhere) {
        if (Summary.unreadable_)
            return hc::ui::RecyclePage::Content{"unreadable", QObject::tr("휴지통을 읽지 못했습니다"), QObject::tr("드라이브 %1개의 휴지통을 열 수 없습니다.").arg(Summary.unreadable_)};
        return hc::ui::RecyclePage::Content{"empty", QObject::tr("휴지통이 비어 있습니다"), QObject::tr("휴지통으로 보낸 파일과 폴더가 여기에 원래 이름으로 보입니다.")};
    }
    if (View.kind_ == PanelView::Kind::Drive)
        return hc::ui::RecyclePage::Content{"empty", QObject::tr("%1 휴지통이 비어 있습니다").arg(Drive),
            QObject::tr("%1에서 휴지통으로 보낸 파일과 폴더가 여기에 원래 이름으로 보입니다.").arg(Drive), {},
            {{"hc.recycle.openAll", QObject::tr("모든 드라이브의 휴지통 보기"), 'N'}}};
    return {};
}
}

void CmpPanel::initializeRecycle()
{
    recycleBar_ = new hc::ui::RecycleBar(this);
    ui.verticalLayout->insertWidget(3, recycleBar_);
    recyclePage_ = new hc::ui::RecyclePage(ui.tabWidget);
    const auto Run = [this](const QString& Id) {
        emit sig_NotifyPanelActivated();
        SetFocusView(CurrentTabIndex());
        emit sigRecycleCommandRequested(Id);
        // 취소했거나 시작하지 못했으면 범위 조각이 눌린 채로 남지 않게 실제 상태로 되돌린다.
        syncRecycle();
    };
    connect(recycleBar_, &hc::ui::RecycleBar::commandRequested, this, Run);
    connect(recyclePage_, &hc::ui::RecyclePage::commandRequested, this, Run);
}

PanelView CmpPanel::RecycleView(int TabIndex) const
{
    const auto State = vecTabStates.value(TabIndex < 0 ? ui.tabWidget->currentIndex() : TabIndex);
    if (!State || !State->Model || State->tool_ || State->SystemView) return {};
    return hc::recycle::ViewOf(static_cast<const CFSModel*>(State->Model));
}

void CmpPanel::ShowRecycleNotice(hc::ui::RecycleNotice Notice)
{
    if (!recycleBar_) return;
    const auto State = vecTabStates.value(ui.tabWidget->currentIndex());
    if (!State) return;
    recycleResultKey_ = State->workspace_.id_ + u'|' + CurrentPath();
    recycleBar_->ShowResult(std::move(Notice));
}

void CmpPanel::ClearRecycleNotice() { if (recycleBar_) recycleBar_->ClearResult(); }

void CmpPanel::syncRecycle()
{
    if (!recycleBar_ || !recyclePage_) return;
    const auto State = vecTabStates.value(ui.tabWidget->currentIndex());
    const auto View = RecycleView();
    // 빠른 보기가 목록을 덮는 동안에는 보이지 않는 목록의 명령을 두지 않는다.
    const bool Covered = !State || State->QuickView;
    auto* Model = State ? static_cast<CFSModel*>(State->Model) : nullptr;
    auto* Grid = State ? qobject_cast<CGridView*>(State->View) : nullptr;
    if (recycleBar_->Result() && (!State || recycleResultKey_ != State->workspace_.id_ + u'|' + CurrentPath())) recycleBar_->ClearResult();
    const bool Loaded = View && Model && !Model->IsLoading() && !Model->LastNavigationError() && !Model->HasPlaceholder();
    const auto Summary = View.IsList() && Loaded && Model->IsRecycleView() ? std::optional(hc::recycle::LastSummary(Model->WorkspaceLocation(), Model->RecycleOthers())) : std::nullopt;
    hc::ui::RecycleBar::State Bar;
    if (View && !Covered) {
        Bar.kind_ = View.kind_; Bar.active_ = activePanel_; Bar.items_ = Summary ? Summary->items_ : 0;
        Bar.selected_ = Bar.items_ ? State->SelectedFileCount + State->SelectedDirectoryCount : 0;
        if (Bar.items_ && !Bar.selected_ && Grid) {
            // 표시한 항목이 없으면 다른 명령처럼 커서가 있는 항목이 대상이다.
            auto Cursor = Grid->CursorIndexForMenu();
            while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Cursor.model())) Cursor = Proxy->mapToSource(Cursor);
            const auto Item = Cursor.isValid() ? Model->GetFileInfo(Cursor) : nullptr;
            Bar.selected_ = Item && Item->storageEntry_ && Item->Name_ != ".." ? 1 : 0;
        }
    } else Bar.active_ = activePanel_;
    recycleBar_->SetState(Bar);
    if (!View || Covered) recycleBar_->SetStanding({});
    else if (Summary || !View.IsList()) recycleBar_->SetStanding(standingNotices(View, Summary.value_or(hc::recycle::ViewSummary{})));
    const auto Page = Summary && !Covered ? emptyPage(View, *Summary) : std::nullopt;
    if (Page) {
        recyclePage_->SetContent(*Page, activePanel_);
        recyclePage_->setGeometry(ui.tabWidget->rect()); recyclePage_->raise();
    }
    if (recyclePage_->isVisibleTo(ui.tabWidget) != bool(Page)) recyclePage_->setVisible(bool(Page));
}

// 휴지통 탭의 이름. 실제 폴더 이름( $Recycle.Bin · $RABC123 )은 읽히지 않아 원래 이름으로 바꾼다.
void CmpPanel::applyRecycleTitles()
{
    for (int Index = 0; Index < vecTabStates.size(); ++Index) {
        const auto View = RecycleView(Index);
        if (View.title_.isEmpty()) continue;
        if (ui.tabWidget->tabText(Index) != View.title_) ui.tabWidget->setTabText(Index, View.title_);
    }
}

// 위치 메뉴의 휴지통 묶음. 항목 수는 작업 스레드에서 세고, 그동안 지난번 값을 보인다.
void CmpPanel::addRecycleLocations(QMenu* Menu)
{
    const auto Options = hc::settings::AppSettings().CommittedObject()["options"].toObject();
    const auto Enabled = [&Options](const char* Key) { return Options[QLatin1String(Key)].toBool(hc::defaults::DefaultValue(QStringLiteral("options/") + QLatin1String(Key)).toBool()); };
    if (!Enabled("recycleView") || !Enabled("recycleLocationMenu")) return;
    Menu->addSeparator();
    auto* Title = Menu->addAction(tr("휴지통")); Title->setEnabled(false); Title->setObjectName("hc.location.header");
    Title->setProperty("fm.menuCaption", true);
    auto Font = QApplication::font("QMenu"); Font.setPointSizeF(std::max(7.0, Font.pointSizeF() - 1.5)); Title->setFont(Font);

    const auto View = RecycleView();
    // 지금 드라이브: 휴지통 안이면 그 드라이브, 아니면 보고 있는 폴더의 드라이브다. 네트워크 위치에는 휴지통이 없다.
    auto Volume = View.volume_;
    if (Volume.isEmpty() && View.kind_ == PanelView::Kind::Everywhere) Volume = property("hc.recycle.volume").toString();
    const auto Volumes = hc::recycle::BinVolumes();
    if (Volume.isEmpty()) {
        const auto Path = QDir::toNativeSeparators(CurrentPath());
        for (const auto& Root : Volumes) if (Path.startsWith(Root, Qt::CaseInsensitive) && Root.size() > Volume.size()) Volume = Root;
    }
    const auto Add = [&](const QString& Label, const QString& Location, const QStringList& Counted, const QString& Id, bool Here) {
        auto* Action = Menu->addAction(fm::style::menuIcon(u"delete", Menu), Label);
        Action->setObjectName(Id); Action->setCheckable(true); Action->setChecked(Here);
        connect(Action, &QAction::triggered, this, [this, Location, Volume] {
            if (!Volume.isEmpty()) setProperty("hc.recycle.volume", Volume);
            ChangeCurrentPath(Location, {});
        });
        if (const auto Known = recycleText_.value(Location); !Known.isEmpty()) Action->setText(Label + u'\t' + Known);
        auto* Watcher = new QFutureWatcher<QString>(Action);
        connect(Watcher, &QFutureWatcherBase::finished, Action, [this, Watcher, Action, Label, Location] {
            const auto Text = Watcher->result(); Watcher->deleteLater();
            recycleText_.insert(Location, Text);
            Action->setText(Text.isEmpty() ? Label : Label + u'\t' + Text);
        });
        Watcher->setFuture(QtConcurrent::run([Counted, Style = static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(true))]() -> QString {
            const auto Totals = hc::recycle::CountOwn(Counted);
            if (!Totals) return {};
            return Totals->items_ ? QObject::tr("%1개 · %2").arg(Totals->items_).arg(GetFormattedSizeText(qint64(Totals->bytes_), Style)) : QObject::tr("비어 있음");
        }));
    };
    if (!Volume.isEmpty() && Volumes.contains(Volume, Qt::CaseInsensitive)) {
        Add(tr("%1 휴지통").arg(Volume.endsWith(u'\\') ? Volume.chopped(1) : Volume), hc::recycle::BinRoot(Volume), {Volume}, "hc.location.recycleHere", View.kind_ == PanelView::Kind::Drive);
    }
    Add(tr("모든 드라이브의 휴지통"), QString::fromLatin1(hc::recycle::ShellLocation), Volumes, "hc.location.recycleAll", View.kind_ == PanelView::Kind::Everywhere);
}
