#include "stdafx.h"

/// 모듈
#include "runtime/backgroundController.hpp"
#include "runtime/hcBridge.hpp"
#include "runtime/fontBinding.hpp"
#include "runtime/hcSettingsReader.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexEngine.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "UniqueLibs/meta/metaService.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QIcon>
#include <windows.h>

namespace
{
    // indexCatalog와 같은 로컬 볼륨·GUID 정책. 이름 색인 데이터베이스를 열지 않는다.
    QJsonArray configuredVolumes(const QString& Dir)
    {
        QFile File(QDir(Dir).filePath("HyperIndexer.json"));
        if (!File.open(QIODevice::ReadOnly) || File.size() > 131072) return {};
        const auto Policy = QJsonDocument::fromJson(File.readAll()).object()["volumes"].toObject();
        if (Policy.isEmpty()) return {};
        const auto Include = Policy["include"].toArray(), Exclude = Policy["exclude"].toArray();
        QJsonArray Volumes;
        const auto Drives = GetLogicalDrives();
        for (int I = 0; I < 26; ++I) {
            if (!(Drives & (1u << I))) continue;
            const wchar_t Path[]{wchar_t(L'A'+I),L':',L'\\',0};
            const auto Type = GetDriveTypeW(Path);
            if (Type != DRIVE_FIXED && !(Type == DRIVE_REMOVABLE && Policy["removable"].toBool(true))) continue;
            wchar_t Name[MAX_PATH+1]{};
            GetVolumeNameForVolumeMountPointW(Path,Name,DWORD(std::size(Name)));
            const auto Id = QString::fromWCharArray(Name).section('{',1).prepend('{').left(38);
            if (Exclude.contains(Id) || (!Policy["auto"].toBool(true) && !Include.contains(Id))) continue;
            Volumes.append(QJsonObject{{"root",QDir::fromNativeSeparators(QString::fromWCharArray(Path))}});
        }
        return Volumes;
    }
}

int main(int argc, char** argv)
{
    using namespace hc::search;
    QApplication App(argc, argv);
    App.setApplicationName(tray::App);
    App.setQuitOnLastWindowClosed(false);
    const auto Args = App.arguments();
    const auto Request = Launch::Parse(Args);
    const auto Root = App.applicationDirPath();
    const auto File = SearchSettings::FileName(Args, Root);
    if (!Request || File.isEmpty()) return 2;
    const auto Dir = QFileInfo(File).absolutePath();
    const auto Scope = InstanceScope::Current(Root, Dir);
    if (!Scope) return 3;

    SearchSettings Settings(File);
    std::unique_ptr<Hotkeys> Keys;
    std::unique_ptr<BackgroundController> Controller;
    SearchInstance Instance;
    const auto Result = Instance.Start(*Scope, *Request, [&](const Launch& Next) {
        if (Controller) Controller->Handle(Next);
    });
    if (Result == SearchInstance::Result::Failed) return 4;
    if (Result != SearchInstance::Result::Primary) return 0;
    if (!Instance.PublishForUpdate(*Scope)) return 4;

    // 첫 인스턴스만 HC 설정을 읽고 자동 시작과 단축키를 동기화한다.
    HcSettingsReader Reader(Dir);
    hc::ui::InputIndicatorSettings Indicator(Dir, hc::ui::InputIndicatorSettings::Search);
    const auto Product = Reader.Product();
    const auto Search = Product["general"].toObject()["search"].toObject();
    const auto Loaded = Settings.Load({{"search", Search},{"font",FontBinding::Initial(Product)}});
    if (Loaded == SearchSettings::LoadResult::Failed) return 5;
    InstallSearchTheme(Product, Settings.Current().pages_["font"].toObject());
    App.setWindowIcon(QIcon(tray::Icon));
    Keys = NativeHotkeys();
    HcBridge Bridge(Dir, &App);
    Controller = std::make_unique<BackgroundController>(Settings, *Keys, LoginEntry{App.applicationFilePath(), Dir});
    QObject::connect(Controller.get(), &BackgroundController::quitRequested, &App, &QCoreApplication::quit, Qt::QueuedConnection);
    QObject::connect(&App, &QCoreApplication::aboutToQuit, Controller.get(), &BackgroundController::Stop);
    QObject::connect(&App, &QCoreApplication::aboutToQuit, &hc::meta::Service::Shutdown);
    WindowServices Services;
    Services.open_ = [Dir, Tags = Product["general"].toObject()["tags"].toObject(), Open = OpenIndex{}]() mutable {
        if (!Open) Open = NativeIndex({}, Dir, Tags);
        return Open();
    };
    Services.automatic_ = hc::index::SearchEngine(Search) == "auto";
    Services.bridge_ = &Bridge;
    Services.volumes_ = configuredVolumes(Dir);
    Services.product_ = Product;
    Services.reader_ = &Reader;
    QObject::connect(&Reader,&HcSettingsReader::changed,&App,[&] {
        InstallSearchTheme(Reader.Product(),Settings.Current().pages_["font"].toObject());
    });
    Services.viewerConfig_ = Dir;
    for (const auto& Item : Product["favorites"].toObject()["items"].toArray()) {
        const auto Path = QDir::fromNativeSeparators(Item.toObject()["path"].toString());
        // 다른 PC의 폴더는 hc 주소 그대로 넣는다.
        if ((QDir::isAbsolutePath(Path) || hc::settings::PeerFolder(Path)) && !Services.folders_.contains(Path)) Services.folders_.append(Path);
    }
    Services.peers_ = MakePeerAccess(Dir,Product["general"].toObject()["tags"].toObject());
    Services.openPeer_ = [Dir](const QString& Uri) { return OpenPeerDocument(Dir,Uri); };
    Controller->ConfigureWindow(std::move(Services));
    Controller->Start(*Request);
    return App.exec();
}
