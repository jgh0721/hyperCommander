#include "stdafx.h"
#include "bookService.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>

namespace hc::books
{
    namespace
    {
        QPointer<BookService> Shared;
        const QStringList Kinds{"comic","webtoon","epub","pdf"};
        const QStringList Views{"cover","spine","list"};
        const QStringList Directions{"automatic","rtl","ltr"};
    }

    BookService* BookService::Existing() { return Shared; }

    void BookService::UseForTests(BookService* Value)
    {
        if (QStandardPaths::isTestModeEnabled()) Shared = Value;
    }

    BookService& BookService::Instance()
    {
        if (!Shared) {
            Paths Locations{settings::Paths().directory_, defaults::edit::BookCoversDirectory(), !QStandardPaths::isTestModeEnabled(),
                QCoreApplication::instance()->property("privateReading").toBool()};
            Shared = new BookService(Locations, Read(), QCoreApplication::instance());
        }
        return *Shared;
    }

    Settings BookService::Decode(const QJsonObject& Root)
    {
        Settings Result;
        for (const auto& Entry : Root["folders"].toArray()) {
            const auto Data = Entry.toObject();
            Folder F;
            F.path_ = Data["path"].toString();
            if (!QDir::isAbsolutePath(F.path_)) continue;
            if (Data["kinds"].isArray()) {
                F.kinds_.clear();
                for (const auto& Name : settings::Strings(Data["kinds"])) {
                    const int I = Kinds.indexOf(Name);
                    if (I >= 0 && !F.kinds_.contains(Kind(I))) F.kinds_.append(Kind(I));
                }
            }
            F.exclusions_ = settings::Strings(Data["exclusions"]);
            F.recursive_ = Data["recursive"].toBool(true);
            F.automatic_ = Data["automatic"].toBool(true);
            Result.folders_.append(F);
        }
        Result.initialView_ = View(qMax(0, int(Views.indexOf(Root["initialView"].toString()))));
        Result.grouped_ = Root["grouped"].toBool(true);
        Result.resume_ = Root["resume"].toBool(true);
        Result.newDays_ = Root["newDays"].toInt(14);
        Result.direction_ = Direction(qMax(0, int(Directions.indexOf(Root["direction"].toString()))));
        Result.finishOnLastPage_ = Root["finishOnLastPage"].toBool(true);
        Result.askNext_ = Root["askNext"].toBool(true);
        return Result;
    }

    QJsonObject BookService::Encode(const Settings& Value, QJsonObject Root)
    {
        QJsonArray Folders;
        for (const auto& F : Value.folders_) {
            QJsonObject Data;
            for (const auto& Old : Root["folders"].toArray())
                if (Old.toObject()["path"] == F.path_) { Data = Old.toObject(); break; }
            QJsonArray Types;
            for (const auto Type : F.kinds_) Types.append(Kinds.value(int(Type)));
            Data["path"] = F.path_;
            Data["kinds"] = Types;
            Data["exclusions"] = QJsonArray::fromStringList(F.exclusions_);
            Data["recursive"] = F.recursive_;
            Data["automatic"] = F.automatic_;
            Folders.append(Data);
        }
        Root["version"] = 1;
        Root["folders"] = Folders;
        Root["initialView"] = Views.value(int(Value.initialView_));
        Root["grouped"] = Value.grouped_;
        Root["resume"] = Value.resume_;
        Root["newDays"] = Value.newDays_;
        Root["direction"] = Directions.value(int(Value.direction_));
        Root["finishOnLastPage"] = Value.finishOnLastPage_;
        Root["askNext"] = Value.askNext_;
        return Root;
    }

    Settings BookService::Read()
    {
        return Decode(settings::AppSettings().CommittedObject()["books"].toObject());
    }

    bool BookService::Stage(const Settings& Value, QString& Error)
    {
        auto& Repo = settings::AppSettings();
        const auto Root = Repo.Read(settings::Section::Books).toObject();
        if (Root["version"].toInt(1) != 1) { Error = tr("지원하지 않는 서적 설정 버전입니다."); return false; }
        for (const auto& F : Value.folders_) if (!QDir::isAbsolutePath(F.path_) || F.kinds_.isEmpty()) {
            Error = tr("책 폴더와 종류를 확인해 주세요."); return false;
        }
        if (Repo.Put(settings::Section::Books, Encode(Value,Root))) return true;
        Error = tr("서적 설정을 저장하지 못했습니다. %1").arg(Repo.Error());
        return false;
    }

    void BookService::Applied()
    {
        if (!Shared) return;
        const auto Next = Read();
        if (Encode(Next) != Encode(Shared->settings_)) Shared->configure(Next);
    }

    bool BookService::Save(const Settings& Value, QString& Error)
    {
        auto& Repo = settings::AppSettings();
        if (Repo.Editing()) { Error = tr("환경 설정을 닫은 뒤 다시 시도하세요."); return false; }
        if (!Stage(Value, Error)) { Repo.Reload(); return false; }
        Applied();
        return true;
    }

    BookService::BookService(Paths Locations, Settings Initial, QObject* Parent, Library* Store)
        : QObject(Parent), paths_(std::move(Locations)), store_(Store ? Store : CreateLibrary(paths_,this))
    {
        // 작업 스레드를 멈추기 전에 마지막 읽기 위치까지 넘기고 저장 응답을 잠깐 기다린다.
        connect(qApp,&QCoreApplication::aboutToQuit,this,&BookService::FinishWrites);
        connect(store_,&Library::scanChanged,this,[this](RequestId Id,const ScanStatus& Status) {
            const auto& Path = Status.folder_;
            if (std::none_of(settings_.folders_.cbegin(),settings_.folders_.cend(),[&](const auto& F) { return F.path_ == Path; })) return;
            if (Status.running_) running_.insert(Path,Id);
            else {
                if (running_.value(Path) == Id) running_.remove(Path);
                folders_.insert(Path,Status);
            }
            emit scansChanged();
        });
        refresh_.setSingleShot(true);
        connect(&refresh_, &QTimer::timeout, this, [this] {
            if (query_) store_->Cancel(query_);
            query_ = store_->Submit(Query{});
        });
        connect(store_, &Library::changed, this, [this] { Refresh(); });
        connect(store_, &Library::listed, this, [this](RequestId Id, const Listing& Items) {
            if (Id != query_ || Items.revision_ < catalog_.revision_) return;
            catalog_ = Items;
            counts_.clear();
            for (const auto& F : settings_.folders_) counts_[F.path_] = Items.categories_.value("dir:" + F.path_);
            emit catalogChanged();
        });
        connect(store_, &Library::suggested, this, [this](RequestId Id, const QList<FolderSuggestion>& Items) {
            if (Id != suggest_) return;
            suggestions_ = Items;
            emit suggestionsChanged();
        });
        connect(store_, &Library::finished, this, [this](RequestId Id, const QString& Error) {
            if (Id && running_.removeIf([Id](auto It) { return It.value() == Id; })) emit scansChanged();
            if (writing_.remove(Id)) {
                if (!Error.isEmpty()) {
                    emit failed(tr("책 정보를 저장하지 못했습니다. %1").arg(Error));
                    Refresh();
                }
                return;
            }
            if (!Id || (Id != query_ && Id != suggest_ && Id != configure_)) return;
            if (Id == query_) query_ = 0;
            if (Id == suggest_) suggest_ = 0;
            if (Id == configure_) configure_ = 0;
            if (!Error.isEmpty() && Error != "cancelled") emit failed(Error);
        });
        configure(std::move(Initial));
    }

    void BookService::FinishWrites()
    {
        emit flushing();
        refresh_.stop();
        if (writing_.isEmpty()) return;
        QEventLoop Loop;
        connect(store_,&Library::finished,&Loop,[this,&Loop] { if (writing_.isEmpty()) Loop.quit(); });
        // Front 소멸자가 작업 스레드를 최대 800ms 기다린다.
        QTimer::singleShot(120,&Loop,&QEventLoop::quit);
        Loop.exec(QEventLoop::ExcludeUserInputEvents);
    }

    QString BookService::FolderStatus() const
    {
        const auto Count = settings_.folders_.size();
        if (!running_.isEmpty()) return tr("책 폴더 %1곳 · 새 책 읽는 중").arg(Count);
        int Offline = 0;
        bool Watching = false, Indexed = false;
        for (const auto& F : settings_.folders_) {
            Watching |= F.automatic_;
            const auto Last = folders_.value(F.path_);
            if (Last.offline_) ++Offline;
            Indexed |= Last.indexed_ && Last.error_.isEmpty();
        }
        if (Offline) return tr("책 폴더 %1곳 가운데 %2곳 연결 안 됨").arg(Count).arg(Offline);
        return tr("책 폴더 %1곳").arg(Count) + (Watching ? tr(" 지켜보는 중") : QString())
            + (Indexed ? tr(" · 색인 정상") : QString());
    }

    void BookService::configure(Settings Value)
    {
        settings_ = std::move(Value);
        const auto Removed = [this](const QString& Path) {
            return std::none_of(settings_.folders_.cbegin(),settings_.folders_.cend(),[&](const auto& F) { return F.path_ == Path; });
        };
        folders_.removeIf([&](auto It) { return Removed(It.key()); });
        running_.removeIf([&](auto It) { return Removed(It.key()); });
        configure_ = store_->Submit(settings_);
        if (suggest_) store_->Cancel(suggest_);
        suggest_ = settings_.folders_.isEmpty() && paths_.useIndexer_ ? store_->Submit(SuggestFolders{}) : 0;
        emit settingsChanged();
        Refresh();
    }
    RequestId BookService::Write(Change Value)
    {
        const auto Id = store_->Submit(std::move(Value));
        if (Id) writing_.insert(Id);
        return Id;
    }

    void BookService::Refresh()
    {
        if (!refresh_.isActive()) refresh_.start(35);
    }
}
