#include "stdafx.h"
#include "hcBridge.hpp"

/// 고유 라이브러리
#include "UniqueLibs/ui/childProcess.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::search
{
    HcBridge::HcBridge(QString Config, QObject* Parent)
        : HcBridge(Target{QCoreApplication::applicationDirPath(), std::move(Config), FirstWindow, ui::StartChildProcess}, Parent)
    {}

    HcBridge::HcBridge(Target To, QObject* Parent) : QObject(Parent), target_(std::move(To))
    {
        // 첫 실행 중 쌓인 후속 명령도 생성된 HC로 보낸다.
        sender_.setMaxThreadCount(1);
    }

    void HcBridge::OpenLocation(const QString& File)
    {
        SendToPanel(File, false);
    }

    void HcBridge::SendToPanel(const QString& Path, bool Directory, bool NewTab, std::function<void()> Opened)
    {
        if (Path.startsWith("hc:",Qt::CaseInsensitive)) {
            const auto At = remote::Parse(Path);
            const auto Folder = At && !Directory ? remote::Parent(*At) : At;
            const auto Name = Directory ? QString{} : QString::fromUtf8(QByteArray::fromPercentEncoding(Path.section('/',-1).toLatin1()));
            if (!Folder || !settings::PeerFolder(Path) || (!Directory && !settings::ChildName(Name))) {
                emit completed(Result::Rejected);
                return;
            }
            submit({remote::Uri(*Folder),Name,{},NewTab},std::move(Opened));
            return;
        }
        // QFileInfo가 상대 경로를 현재 폴더 기준으로 바꾸기 전에 검사한다.
        if (!settings::AbsoluteFolder(Path)) { emit completed(Result::Rejected); return; }
        const QFileInfo Info(Path);
        if (!Directory && !settings::ChildName(Info.fileName())) { emit completed(Result::Rejected); return; }
        submit({Directory ? Path : Info.absolutePath(), Directory ? QString{} : Info.fileName(), {}, NewTab},std::move(Opened));
    }

    void HcBridge::OpenCommander() { submit({}); }

    void HcBridge::OpenSettings(Page Target)
    {
        submit({{}, {}, Target == Page::FileIndex ? "fileIndex" : Target == Page::Theme ? "theme" : "addPc"});
    }

    void HcBridge::submit(const settings::OpenRequest& Request, std::function<void()> Opened)
    {
        const auto To = target_;
        auto* Watcher = new QFutureWatcher<Result>(this);
        connect(Watcher, &QFutureWatcher<Result>::finished, this, [this, Watcher, Opened = std::move(Opened)] {
            Watcher->deleteLater();
            const auto Status = Watcher->result();
            if (Opened && (Status == Result::Accepted || Status == Result::AlreadyAccepted)) Opened();
            emit completed(Status);
        });
        Watcher->setFuture(QtConcurrent::run(&sender_, [To, Request] { return Deliver(To, Request); }));
    }
}
