#pragma once

/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/remote/peer/jobs/jobs.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace hc::remote::test
{
// The other PC of the panel tests. Every line on stdin is a command and gets
// one line of output. Drives are folders of the test shown under a letter, so
// nothing outside the test folder is ever shared.
class PanelServer final
{
public:
    int Run()
    {
        QTextStream Input(stdin);
        const auto Config = QJsonDocument::fromJson(Input.readLine().toUtf8()).object();
        const auto Settings = Config["settings"].toString();
        CHECK(peer::Engine() && work_.isValid() && host_.Make() && user_.Make() && QDir(Settings).exists());
        id_ = Config["id"].toString();
        fakes_ = Config["jobs"].toArray();
        full_ = Config["full"].toBool();
        readDelay_ = Config["readDelay"].toInt();
        QList<peer::policy::Root> Roots;
        QStringList Folders;
        for (const auto& Value : Config["drives"].toArray()) {
            const auto Drive = Value.toObject();
            const auto Folder = QDir::cleanPath(Drive["folder"].toString());
            auto Root = peer::policy::Root::Capture(Folder);
            CHECK(Root);
            Roots << *Root;
            Folders << Folder;
            drives_ << Drive;
        }
        const auto A = QUuid::createUuid().toRfc4122();
        const bool Manage = Config["manage"].toBool(true), Terminal = Config["terminal"].toBool();
        store_ = std::make_unique<pair::Registry>(work_.filePath("allow"));
        pair::Pending Entry{{A, Config["client"].toString("내 PC"), "host", user_.pub_, "notify", "admin"},
            {7, Folders, Manage, Terminal}, QByteArray(32, 'X'), 60000};
        CHECK(store_->Stage(Entry, 0) && store_->Authenticate(A, user_.pub_, QByteArray(32, 'Y'), true, 1));
        auto Auth = std::make_shared<peer::policy::Authority>(*store_);
        CHECK(Auth->Install({A, user_.pub_, 7, Roots, Manage, Manage && Config["permanent"].toBool(true), false, Terminal, {"7z", "zip"}}));
        const auto Find = [Auth](const peer::Principal&) { return Auth; };
        hc::settings::Repository Creators(work_.filePath("settings"));
        const peer::ArchiveCatalog Catalog{hc::archive::CreatorCatalog(Creators),
            [](const QString&, bool) { return hc::plugins::BuiltinSevenZipOptions(); }};
        peer::Browse Files(Find, peer::ListArchives(Catalog));
        peer::Jobs Tasks(scheduler_, *store_, work_.filePath("history"), Find);
        peer::EnableArchives(Tasks, Files, Catalog);
        QSemaphore Ready;
        quint16 Port = 0;
        options_.enabled_ = true;
        options_.bind_ = "127.0.0.1";
        options_.port_ = 0;
        options_.registry_ = store_.get();
        options_.hostPrivate_ = host_.priv_;
        options_.ready_ = [&](quint16 Value, quint32) { Port = Value; Ready.release(); };
        peer::Shells Consoles;
        Files.Bind(options_);
        Tasks.Bind(options_);
        Consoles.Bind(options_, Find);
        options_.connected_ = [this, Previous = options_.connected_](const peer::Principal& Who, const QString& Address, bool First) {
            { std::lock_guard Guard(mutex_); ++counts_["connect"]; }
            if (Previous) Previous(Who, Address, First);
        };
        attach();
        auto Instance = std::make_unique<peer::Receiver>(options_);
        CHECK(Ready.tryAcquire(1, 8000));
        options_.port_ = Port;
        CHECK(peer::SaveComputer(Settings, {id_, Config["name"].toString(), "127.0.0.1", Port, host_.pub_, A}, user_.priv_));
        // Registered PCs that are switched off. Nothing listens on port 1.
        for (const auto& Value : Config["others"].toArray()) {
            const auto Other = Value.toObject();
            CHECK(peer::SaveComputer(Settings, {Other["id"].toString(), Other["name"].toString(), "127.0.0.1", 1, host_.pub_, A}, user_.priv_));
        }
        QTextStream Output(stdout);
        Output << "ready " << Port << Qt::endl;
        for (;;) {
            const auto Line = Input.readLine();
            const auto Command = Line.section(' ', 0, 0), Value = Line.section(' ', 1);
            if (Line.isNull() || Command == "quit") break;
            if (Command == "cut") Instance.reset();
            else if (Command == "up") {
                Instance = std::make_unique<peer::Receiver>(options_);
                CHECK(Ready.tryAcquire(1, 8000));
            } else if (Command == "drain") {
                Instance->Drain(QUuid::createUuid().toRfc4122());
                Sleep(750);
                Instance.reset();
            } else if (Command == "hold") hold(Value);
            else if (Command == "release") held_ = false;
            else if (Command == "count") {
                std::lock_guard Guard(mutex_);
                Output << counts_.value(Value) << Qt::endl;
                continue;
            } else if (Command == "counts") {
                std::lock_guard Guard(mutex_);
                QStringList All;
                for (auto It = counts_.cbegin(); It != counts_.cend(); ++It) All << It.key() + '=' + QString::number(It.value());
                Output << All.join(' ') << Qt::endl;
                continue;
            } else if (Command == "jobs") {
                QStringList States;
                for (const auto& Job : scheduler_.Snapshots())
                    if (Job.correlationId_.starts_with("hc-peer-")) States << hc::operations::StateName(Job.state_);
                Output << States.join(' ') << Qt::endl;
                continue;
            } else if (Command == "fakes") {
                std::lock_guard Guard(mutex_);
                fakes_ = QJsonDocument::fromJson(Value.toUtf8()).array();
                ++revision_;
            }
            Output << "ok" << Qt::endl;
        }
        held_ = false;
        Instance.reset();
        return 0;
    }

private:
    // Keep a folder busy, so a job of the other PC waits for its path until 'release'.
    struct Holder final : hc::operations::IJobTask
    {
        std::atomic_bool& held_;
        explicit Holder(std::atomic_bool& Held) : held_(Held) {}
        hc::operations::JobStep Advance(hc::operations::JobStepContext) override
        {
            hc::operations::JobStep Step{held_ ? hc::operations::JobState::Running : hc::operations::JobState::Completed};
            Step.deferFor_ = std::chrono::milliseconds(20);
            return Step;
        }
        std::vector<hc::storage::Error> Finalize(hc::operations::JobState) override { return {}; }
    };
    void hold(const QString& Letter)
    {
        held_ = true;
        for (const auto& Drive : std::as_const(drives_)) if (Drive["letter"] == Letter.left(2)) {
            hc::operations::JobRequest Request;
            Request.resourceLanes_ = {hc::operations::FileOperationLane({hc::storage::LocatorKind::Local,
                QDir::toNativeSeparators(Drive["folder"].toString() + Letter.mid(2)).toStdString()})};
            auto Job = scheduler_.Submit(std::move(Request), std::make_unique<Holder>(held_));
            for (int I = 0; Job.HasValue() && I < 200; ++I) {
                const auto Now = scheduler_.Snapshot(Job.Value().id_);
                if (Now.HasValue() && Now.Value().state_ == hc::operations::JobState::Running) return;
                Sleep(10);
            }
        }
    }
    QString real(QString Text) const
    {
        const auto Root = "hc://" + id_ + "/";
        if (!Text.startsWith(Root)) return Text;
        for (const auto& Drive : drives_) {
            const auto Letter = Drive["letter"].toString();
            const auto Rest = Text.mid(Root.size());
            if (Letter.isEmpty() || !Rest.startsWith(Letter) || (Rest.size() > Letter.size() && Rest[Letter.size()] != '/')) continue;
            const auto Folder = Parse(Root + QDir::cleanPath(Drive["folder"].toString()));
            return Folder ? Uri(*Folder) + (Rest.size() > Letter.size() + 1 ? Rest.mid(Letter.size()) : QString()) : Text;
        }
        return Text;
    }
    std::optional<Frame> renamed(const Frame& Message) const
    {
        auto R = Request::Parse(Message.Fields());
        if (!R) return {};
        for (const auto& Key : R->args_.keys()) if (R->args_.value(Key).isString())
            R->args_.insert(Key, real(R->args_.value(Key).toString()));
        // A shell gets its folder as this PC writes it.
        if (const auto Folder = R->args_.value(4).toString(); R->op_ == "shell" && !Folder.isEmpty())
            for (const auto& Drive : drives_)
                if (const auto Letter = Drive["letter"].toString() + '/'; Folder.startsWith(Letter))
                    R->args_.insert(4, QDir::cleanPath(Drive["folder"].toString() + '/' + Folder.mid(Letter.size())));
        auto Changed = Message;
        Changed.body_ = Encode(R->Fields());
        return Changed;
    }
    static void show(QCborMap& Row, const QJsonObject& Drive, bool Space)
    {
        // Without a letter the shared folder keeps its own address.
        const auto Letter = Drive["letter"].toString();
        if (Letter.isEmpty()) return;
        Row.insert(1, Letter.toUtf8());
        Row.insert(12, Letter + "/");
        Row.insert(14, Drive["type"].toInt(3));
        if (!Space) return;
        Row.insert(13, Drive["label"].toString());
        Row.insert(15, qint64(Drive["free"].toDouble(-1)));
        Row.insert(16, qint64(Drive["total"].toDouble(-1)));
    }
    std::optional<Frame> script(const Request& R, quint64 Id, std::stop_token Stop)
    {
        const auto Answer = [&](QCborMap Fields) { return Frame{Kind::Response, Id, 0, 0, Encode(Fields)}; };
        if (R.op_ == "job.submit" && R.args_.contains(1)) {
            // A long selection arrives in parts. The last request has the hash of all parts.
            std::lock_guard Guard(mutex_);
            const bool Whole = R.args_.size() == 1, Part = R.args_.size() == 2;
            auto& Parts = parts_[R.operationId_];
            if (Part && !Parts) Parts = std::make_shared<peer::Batches>();
            if (Part) Parts->Append(int(R.args_.value(2).toInteger()), R.args_.value(1).toByteArray());
            const auto Spec = Whole ? peer::JobSpec::Parse(R.args_.value(1).toByteArray()) : Part || !Parts ? std::nullopt
                : Parts->Finish(R.args_.value(1).toByteArray(), int(R.args_.value(3).toInteger()), R.args_.value(4).toByteArray());
            if (!Part) parts_.remove(R.operationId_);
            for (const auto& Value : std::as_const(fakes_)) {
                const auto Name = Value.toObject()["name"].toString();
                if (Spec && std::ranges::any_of(Spec->sources_, [&](const auto& At) { return !At.segments_.isEmpty() && At.segments_.last() == Name; }))
                    return Answer({{1, "fake-" + Name}, {2, 0}, {3, 0}});
            }
            return {};
        }
        const auto Job = R.args_.value(1).toString();
        if (R.op_ != "job.follow" || !Job.startsWith("fake-")) return {};
        for (int I = 0; I < 50 && !Stop.stop_requested(); ++I) {
            {
                std::lock_guard Guard(mutex_);
                if (R.args_.value(2) != "wait" || R.args_.value(3).toInteger(-1) != revision_)
                    for (const auto& Value : std::as_const(fakes_)) if (const auto V = Value.toObject(); "fake-" + V["name"].toString() == Job) {
                        QCborMap Fields{{1, Job}, {2, revision_}, {3, V["state"].toInt()}, {4, V["phase"].toInt()},
                            {5, qint64(V["done"].toDouble())}, {6, qint64(V["total"].toDouble(-1))}, {7, qint64(V["speed"].toDouble())},
                            {8, 0}, {9, V["item"].toString()}, {11, 0}, {12, 0}, {13, 0}};
                        if (const auto Q = V["question"].toObject(); !Q.isEmpty())
                            Fields.insert(10, QCborMap{{1, "question"}, {2, Q["kind"].toInt()}, {3, QCborArray::fromJsonArray(Q["choices"].toArray())},
                                {4, Q["source"].toString()}, {5, Q["target"].toString()}});
                        return Answer(Fields);
                    }
            }
            Sleep(100);
        }
        return Answer({{1, Job}, {2, revision_}});
    }
    void attach()
    {
        options_.defer_ = [this, Previous = options_.defer_](const peer::Principal& Who, const Frame& F, std::stop_token Stop,
            peer::Options::Publish Emit, peer::Options::Finish Finish) {
            const auto R = Request::Parse(F.Fields());
            if (R && R->args_.value(1).toString().startsWith("fake-")) return false;
            const auto Changed = renamed(F);
            if (R && R->op_ == "fs.watch") { std::lock_guard Guard(mutex_); ++counts_[R->op_]; }
            return Previous && Previous(Who, Changed.value_or(F), Stop, Emit, Finish);
        };
        options_.execute_ = [this, Previous = options_.execute_](const peer::Principal& Who, const QString& Channel, const Frame& F,
            std::stop_token Stop, const peer::Options::Publish& Emit) {
            const auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
            if (!R) return Previous(Who, Channel, F, Stop, Emit);
            { std::lock_guard Guard(mutex_); ++counts_[R->op_]; }
            if (full_ && R->op_ == "fs.write")
                return Frame{Kind::Error, F.request_, 0, 0, Encode(peer::policy::FileError(ERROR_DISK_FULL).Fields())};
            if (readDelay_ && R->op_ == "fs.read") Sleep(DWORD(readDelay_));
            if (auto Reply = script(*R, F.request_, Stop)) return *Reply;
            const bool Drives = R->op_ == "fs.list" && R->args_.value(1) == "hc://" + id_ + "/";
            auto Answer = Previous(Who, Channel, renamed(F).value_or(F), Stop, !Drives ? Emit : peer::Options::Publish([&](QCborMap Event) {
                const bool Packed = Event.value(2).isByteArray();
                auto Rows = Packed ? Decode(Event.value(2).toByteArray())->value(1).toArray() : Event.value(2).toArray();
                for (qsizetype I = 0; I < Rows.size() && I < drives_.size(); ++I) {
                    auto Row = Rows[I].toMap();
                    show(Row, drives_[int(Row.value(7).toInteger())], false);
                    Rows[I] = Row;
                }
                Event.insert(2, Packed ? QCborValue(Encode({{1, Rows}})) : QCborValue(Rows));
                return Emit(Event);
            }));
            if (R->op_ == "fs.stat" && R->args_.value(7).toBool() && Answer.kind_ == Kind::Response) {
                auto Fields = Answer.Fields();
                auto Row = Fields.value(2).toMap();
                const auto& Drive = drives_[int(Row.value(7).toInteger())];
                Sleep(DWORD(Drive["delay"].toInt()));
                show(Row, Drive, true);
                Fields.insert(2, Row);
                Answer.body_ = Encode(Fields);
            }
            return Answer;
        };
    }

    QTemporaryDir work_;
    Key host_, user_;
    QString id_;
    QList<QJsonObject> drives_;
    std::unique_ptr<pair::Registry> store_;
    bool full_ = false;
    int readDelay_ = 0;
    std::atomic_bool held_{false};
    hc::operations::JobScheduler scheduler_{std::make_shared<hc::commands::EventHub>(), 4};
    peer::Options options_;
    std::mutex mutex_;
    QMap<QString, int> counts_;
    QJsonArray fakes_;
    QHash<QString, std::shared_ptr<hc::remote::peer::Batches>> parts_;
    qint64 revision_ = 1;
};
}
