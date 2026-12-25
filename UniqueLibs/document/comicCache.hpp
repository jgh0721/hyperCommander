#pragma once

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/contentCacheDirectory.hpp"
#include "commonLibs/storage/storage.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

/// Copies of comic books read from a file server. The limit is a setting of the
/// document viewer; the program that owns the archive worker reads it.
namespace hc::document
{
inline constexpr auto ComicCacheKey = "imageView/comic/cacheMegabytes";

inline std::wstring ComicCacheFolder()
{
    return QDir::toNativeSeparators(hc::defaults::edit::ComicCacheDirectory()).toStdWString();
}
/// Bytes of the copies kept on disk; zero keeps none.
inline std::uint64_t ComicCacheLimit()
{
    const auto Override = QCoreApplication::instance() ? QCoreApplication::instance()->property("documentViewsConfigDir") : QVariant();
    QFile File(hc::defaults::edit::SettingsFile(Override.isValid() ? Override.toString() : hc::settings::DocumentPaths().directory_));
    QJsonValue Value;
    if (File.open(QIODevice::ReadOnly))
        Value = QJsonDocument::fromJson(File.readAll()).object()["documentViews"].toObject()["imageView"].toObject()["comic"].toObject()["cacheMegabytes"];
    const auto Megabytes = Value.isDouble() ? Value.toInteger() : hc::defaults::edit::ViewValue(ComicCacheKey).toLongLong();
    return std::uint64_t(std::clamp<qint64>(Megabytes, 0, 1024 * 1024)) * 1024 * 1024;
}
/// For the archive worker of one book.
inline storage::ContentCachePolicy ComicCachePolicy()
{
    storage::ContentCachePolicy Policy;
    Policy.keepOpen_ = true;
    Policy.limitBytes_ = ComicCacheLimit();
    if (Policy.limitBytes_) Policy.directory_ = hc::defaults::edit::ComicCacheDirectory().toStdString();
    return Policy;
}
}
