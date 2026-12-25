#include "stdafx.h"
#include "panelLocation.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/storage/computers.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <mutex>

// 등록 파일은 하나씩 DPAPI로 풀어야 한다. 탭 · 경로 · 작업 목록을 그릴 때마다 풀지 않도록
// 등록 파일이 바뀐 때에만 다시 읽는다.
namespace hc::remote::panel
{
    namespace
    {
        QList<Pc> registered(bool Fresh)
        {
            static std::mutex Guard;
            static QList<Pc> Known;
            static QString Seen;
            static QElapsedTimer Checked;
            std::lock_guard Lock(Guard);
            const auto Folder = settings::Paths().directory_;
            if (Folder.isEmpty() || (!Fresh && Checked.isValid() && Checked.elapsed() < 100 && Seen.startsWith(Folder)))
                return Known;
            Checked.start();
            auto Stamp = Folder;
            for (const auto &File : QDir(Folder).entryInfoList({"*.hc-peer"}, QDir::Files | QDir::Hidden, QDir::Name))
                Stamp += '|' + File.fileName() + ':' + QString::number(File.lastModified().toMSecsSinceEpoch()) + ':' + QString::number(File.size());
            if (Stamp == Seen)
                return Known;
            Seen = Stamp;
            Known.clear();
            for (const auto &One : peer::Computers(Folder))
                Known.append({One.id_, One.name_, One.visible_});
            return Known;
        }

        [[maybe_unused]] const bool installed = [] {
            pcSource = registered;
            return true;
        }();
    } // namespace
} // namespace hc::remote::panel
