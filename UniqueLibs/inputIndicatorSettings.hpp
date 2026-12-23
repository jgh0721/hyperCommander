#pragma once

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"

/// 외부 라이브러리
#include <fmwidgets/InputIndicator.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

namespace hc::ui {

/// 텍스트 편집기의 캐럿 설정(HyperEditor.json)에 있는 IME 조합 · 한영 표시를 이 프로그램의 입력 칸에도 적용한다.
/// 다른 프로그램이 설정을 저장하면 다시 시작하지 않아도 반영한다. QApplication보다 먼저 없어져야 한다.
class InputIndicatorSettings final : public QObject
{
public:
    // The suffix of textView/caretInput*.
    static constexpr auto Commander = "Commander";
    static constexpr auto Search = "Search";
    static constexpr auto Document = "Document";
    static constexpr auto Compare = "Compare";

    InputIndicatorSettings(const QString& Directory, const char* Program)
        : file_(QDir(Directory).absoluteFilePath(hc::defaults::edit::ConfigFileName)), program_(QLatin1String(Program))
    {
        reload_.setSingleShot(true);
        reload_.setInterval(80);
        connect(&reload_, &QTimer::timeout, this, &InputIndicatorSettings::Reload);
        connect(&watcher_, &QFileSystemWatcher::fileChanged, &reload_, qOverload<>(&QTimer::start));
        connect(&watcher_, &QFileSystemWatcher::directoryChanged, &reload_, qOverload<>(&QTimer::start));
        indicator_.setOptions(Options({}, program_));
        Reload();
    }

    static fm::ui::InputIndicatorOptions Options(const QJsonObject& Root, const QString& Program)
    {
        const auto Text = Root["documentViews"].toObject()["textView"].toObject();
        const auto Value = [&Text](const QString& Key) {
            const auto Stored = Text.value(Key);
            return Stored.isUndefined() || Stored.isNull() ? hc::defaults::edit::ViewValue("textView/" + Key) : Stored.toVariant();
        };
        fm::ui::InputIndicatorOptions Result;
        Result.enabled = Value("caretInput" + Program).toBool();
        Result.composition = qBound(1, Value("caretHangul").toInt(), 4);
        Result.language = qBound(1, Value("caretLanguage").toInt(), 4);
        return Result;
    }

    void Reload()
    {
        // QSaveFile이 파일을 바꿔 넣으면 파일 감시가 풀린다. 폴더 감시로 다시 만들어진 것을 알아챈다.
        const QFileInfo Info(file_);
        if (!watcher_.directories().contains(Info.absolutePath())) watcher_.addPath(Info.absolutePath());
        if (!Info.exists()) return;
        if (!watcher_.files().contains(file_)) watcher_.addPath(file_);
        // 설정 폴더에는 다른 파일도 자주 저장된다.
        if (Info.lastModified() == modified_ && Info.size() == size_) return;
        QFile File(file_);
        if (!File.open(QIODevice::ReadOnly)) { reload_.start(500); return; }
        const auto Document = QJsonDocument::fromJson(File.readAll());
        if (!Document.isObject()) return;
        modified_ = Info.lastModified();
        size_ = Info.size();
        indicator_.setOptions(Options(Document.object(), program_));
    }

    const fm::ui::InputIndicator& Indicator() const { return indicator_; }

private:
    QString file_, program_;
    QDateTime modified_;
    qint64 size_ = -1;
    QFileSystemWatcher watcher_;
    QTimer reload_;
    fm::ui::InputIndicator indicator_;
};

}
