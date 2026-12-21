#include "stdafx.h"
#include "hcSettingsReader.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFile>
#include <QJsonDocument>

namespace hc::search
{
    HcSettingsReader::HcSettingsReader(QString Directory,QObject* Parent)
        : QObject(Parent), file_(QDir(Directory).absoluteFilePath("HyperCommander.json"))
    {
        timer_.setSingleShot(true);
        connect(&timer_,&QTimer::timeout,this,&HcSettingsReader::reload);
        const auto Later = [this]{ timer_.start(75); };
        connect(&watcher_,&QFileSystemWatcher::fileChanged,this,Later);
        connect(&watcher_,&QFileSystemWatcher::directoryChanged,this,Later);
        reload();
    }

    void HcSettingsReader::reload()
    {
        // QSaveFile 교체 뒤 파일 감시가 풀린다. 폴더에서 재생성도 감지한다.
        const auto Dir = QFileInfo(file_).absolutePath();
        if (!watcher_.directories().contains(Dir) && !watcher_.addPath(Dir)) timer_.start(1000);
        if (!QFile::exists(file_)) return;
        if (!watcher_.files().contains(file_) && !watcher_.addPath(file_)) timer_.start(1000);
        QFile File(file_);
        if (!File.open(QIODevice::ReadOnly)) { timer_.start(500); return; }
        const auto Document = QJsonDocument::fromJson(File.readAll());
        if (!Document.isObject() || File.error()!=QFileDevice::NoError) return;
        const auto New = Document.object();
        if ((New.contains("appearance") && !New["appearance"].isObject()) ||
            (New.contains("general") && !New["general"].isObject()) || New==product_) return;
        product_ = New;
        emit changed();
    }
}
