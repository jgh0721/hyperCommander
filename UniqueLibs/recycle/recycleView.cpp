#include "stdafx.h"
#include "recycleView.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QSet>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::recycle
{
    using namespace hc::storage;
    namespace
    {
        QString everywhereTitle() { return QObject::tr("휴지통 (전체)"); }
        QString driveTitle(const QString& Volume) { return QObject::tr("휴지통 (%1)").arg(Volume.endsWith(u'\\') ? Volume.chopped(1) : Volume); }
    }

    QString StoredTitle(const Locator& At)
    {
        const bool Everywhere = IsShellBin(At);
        const auto Here = At.kind_ == LocatorKind::Local && At.nesting_.empty() ? Locate(QString::fromStdString(At.root_)) : Place{};
        if ((!Everywhere && !Here.IsView())
            || !hc::settings::AppSettings().CommittedObject()["options"].toObject()["recycleView"].toBool(hc::defaults::DefaultValue("options/recycleView").toBool())) return {};
        return Everywhere ? everywhereTitle() : driveTitle(Here.volume_);
    }

    PanelView ViewOf(const CFSModel* Model)
    {
        PanelView View;
        if (!Model || !Model->GetRoot() || Model->IsSearchResults()) return View;
        const auto At = Model->WorkspaceLocation();
        const auto Bin = QObject::tr("휴지통");
        if (IsShellBin(At)) {
            if (!Model->UsesRecycleView()) return View;
            View.kind_ = PanelView::Kind::Everywhere; View.title_ = everywhereTitle();
            View.crumbs_ = {{Bin, QString::fromLatin1(ShellLocation)}, {QObject::tr("모든 드라이브"), QString::fromLatin1(ShellLocation)}};
            return View;
        }
        if (At.kind_ != LocatorKind::Local || !At.nesting_.empty()) return View;
        const auto Here = Locate(QString::fromStdString(At.root_));
        if (Here.kind_ == Place::Kind::None) return View;
        View.volume_ = Here.volume_; View.own_ = Here.kind_ == Place::Kind::Root ? !Model->RecycleOthers() : Here.Own();
        const auto Drive = Here.volume_.endsWith(u'\\') ? Here.volume_.chopped(1) : Here.volume_;
        const auto Root = Here.RootPath();
        if (Here.kind_ == Place::Kind::Root || Here.kind_ == Place::Kind::User) {
            if (!Model->UsesRecycleView()) { View.kind_ = PanelView::Kind::Raw; return View; }
            View.crumbs_ = {{Drive, Here.volume_}, {Bin, Root}};
            if (Model->RecycleOthers()) {
                View.kind_ = PanelView::Kind::Others; View.own_ = false;
                View.title_ = QObject::tr("다른 사용자 (%1)").arg(Drive);
                View.crumbs_.push_back({QObject::tr("다른 사용자"), Root});
            } else {
                View.kind_ = PanelView::Kind::Drive; View.title_ = driveTitle(Here.volume_);
            }
            return View;
        }
        if (Model->RecycleRaw()) { View.kind_ = PanelView::Kind::Raw; return View; }
        View.kind_ = PanelView::Kind::Inside; View.item_ = Here.item_;
        if (const auto Info = KnownInfo(Here.item_)) View.original_ = Info->originalPath_;
        const auto Name = View.original_.isEmpty() ? LeafName(Here.item_) : LeafName(View.original_);
        if (Model->RecycleFromAllDrives())
            View.crumbs_ = {{Bin, QString::fromLatin1(ShellLocation)}, {QObject::tr("모든 드라이브"), QString::fromLatin1(ShellLocation)}};
        else {
            View.crumbs_ = {{Drive, Here.volume_}, {Bin, Root}};
            if (!View.own_) View.crumbs_.push_back({QObject::tr("다른 사용자"), Root});
        }
        View.crumbs_.push_back({Name, Here.item_});
        auto Path = Here.item_;
        for (const auto& Part : QDir::toNativeSeparators(Here.inner_).split(u'\\', Qt::SkipEmptyParts)) {
            Path += u'\\' + Part;
            View.crumbs_.push_back({Part, Path});
        }
        View.title_ = View.crumbs_.back().label_;
        return View;
    }

    bool IsBinPath(const QString& Path) { return Path.startsWith(QStringLiteral("::")) ? Path.startsWith(QLatin1String(ShellLocation), Qt::CaseInsensitive) : Locate(Path).kind_ != Place::Kind::None; }

    bool IsBlockedInside(const QString& CommandId)
    {
        static const QSet<QString> Exact{
            "hc.file.rename", "hc.file.batchRename", "hc.file.edit", "hc.file.mkdir", "hc.file.new", "hc.file.mklink", "hc.file.normalize",
            "hc.file.openWith", "hc.file.runAsAdmin", "hc.file.ads.allowInternetBlock", "hc.clipboard.paste",
            "hc.archive.create", "hc.archive.extract", "hc.iso.create", "hc.media.convert", "hc.media.convertSelection",
        };
        return Exact.contains(CommandId) || CommandId.startsWith(QStringLiteral("hc.tag.")) || CommandId.startsWith(QStringLiteral("hc.comic."));
    }
}
