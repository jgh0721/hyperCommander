#pragma once
#include "comicFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicSession.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImage>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>
#include <QtTest>
#include <fmstyle/ThemeManager.h>
#include <map>

DECLARE_CMNLIBSV2_NAMESPACE

namespace comicFixture
{
    // Runs the jobs like the program does and answers on the thread of the forms.
    class Host final : public ComicHost, public QObject
    {
    public:
        explicit Host(const QString& History) : history_(History), scheduler_(std::make_shared<hc::commands::EventHub>())
        {
            connect(&timer_, &QTimer::timeout, this, [this] {
                for (auto At = jobs_.begin(); At != jobs_.end();) {
                    if (At->second.first.completion_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++At; continue; }
                    const auto Result = At->second.first.completion_.get(); const auto Done = At->second.second;
                    At = jobs_.erase(At); Done(Result);
                }
            });
            timer_.start(5);
        }
        Result<std::string> Submit(PreparedJob Job, const QString& Label, const QStringList& Paths, std::function<void(const JobResult&)> Done, bool) override
        {
            labels_ << Label; paths_ = Paths;
            auto Started = scheduler_.Submit(std::move(Job.request_), std::move(Job.task_));
            if (!Started.HasValue()) return Started.Failure();
            const auto Id = Started.Value().id_;
            jobs_.emplace(Id, std::pair{Started.Value(), std::move(Done)});
            return Id;
        }
        std::optional<JobSnapshot> Snapshot(const std::string& Id) const override { const auto Now = scheduler_.Snapshot(Id); return Now.HasValue() ? std::optional(Now.Value()) : std::nullopt; }
        void Cancel(const std::string& Id) override { (void)scheduler_.Cancel(Id); }
        QString History() const override { return history_; }
        LookupPort* Lookup() override { return port_; }
        LookupPort* port_ = nullptr;
        void RememberRar(ComicSettings::RarPolicy Policy) override { rar_ = Policy; }
        std::optional<ComicSettings::RarPolicy> rar_;
        QStringList labels_, paths_;
    private:
        QString history_;
        JobScheduler scheduler_;
        std::map<std::string, std::pair<JobHandle, std::function<void(const JobResult&)>>> jobs_;
        QTimer timer_;
    };
    inline bool waitReady(const ComicSession& Session) { return QTest::qWaitFor([&] { return !Session.Reading(); }, 20000); }
    // Pages which are real pictures. The one named by Wide holds two pages.
    inline QString makePictures(const QString& Folder, const QString& Name, QSize Page, int Count = 6, const QByteArray& Info = {}, int Wide = -1)
    {
        QTemporaryDir Input; ArchiveUpdate Create;
        for (int I = 0; I < Count; ++I) {
            QImage Image(I == Wide ? QSize(Page.width() * 3, Page.height()) : Page, QImage::Format_RGB32); Image.fill(QColor::fromHsv(I * 40 % 360, 80, 220));
            const auto Entry = QString("%1.png").arg(I + 1, 3, 10, QChar('0')); Image.save(Input.filePath(Entry)); Create.add_.push_back(Entry.toStdString());
        }
        if (!Info.isEmpty()) { put(Input.filePath(InfoFileName), Info); Create.add_.push_back(InfoFileName); }
        const auto Made = QDir(Folder).filePath("make.zip"), Path = QDir(Folder).filePath(Name);
        Create.archive_ = Made.toStdString(); Create.inputDirectory_ = Input.path().toStdString(); Create.creation_ = hc::plugins::ArchiveCreationOptions{5, false};
        if (const auto Done = MakeBookBackend()->Update(Create, {}); !Done.HasValue()) { qWarning() << Done.Failure().code_.c_str(); return {}; }
        return QFile::rename(Made, Path) ? Path : QString{};
    }
    // Pictures are taken with the look of the program. HC_COMIC_DARK takes the dark one.
    inline void dress()
    {
        if (!qEnvironmentVariableIsSet("HC_COMIC_SHOTS")) return;
        auto& Theme = fm::style::ThemeManager::instance(); Theme.setDesign(fm::style::Design::PaperFluent);
        Theme.setScheme(qEnvironmentVariableIsSet("HC_COMIC_DARK") ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light); Theme.install(*qApp);
    }
    // A picture of the form for a look at it, only when a folder is named.
    inline void shoot(QWidget& Screen, const QString& Name)
    {
        const auto Folder = qEnvironmentVariable("HC_COMIC_SHOTS"); if (Folder.isEmpty()) return;
        QTest::qWait(150); QVERIFY(Screen.grab().save(QDir(Folder).filePath(Name + ".png")));
    }
}
