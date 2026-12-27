#include "stdafx.h"
#include "model.hpp"

/// 모듈
#include "reach.hpp"
#include "elevation.hpp"
#include "HyperCommanderAdmin/service/install/rules.hpp"
#include "../archive/archive.hpp"
#include "../index/index.hpp"
#include "../view/view.hpp"
#include "../find/find.hpp"
#include "../edit/edit.hpp"
#include "../compare/compare.hpp"
#include "shell.hpp"
/// 고유 라이브러리
#include "UniqueLibs/fileContainerOpen.hpp"
#include "UniqueLibs/passwords/passwordUi.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/pair/identity.hpp"
#include "commonLibs/remote/storage/computers.hpp"
/// 외부 라이브러리
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <QEventLoop>
#include <QLockFile>
#include <QPointer>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QUdpSocket>
#include <QSettings>
#include <QTimer>
#include <QThread>
#include <QUuid>
#include <future>

namespace hc::remote::peer
{
namespace
{
QPointer<Model> Instance;

ArchiveCatalog catalog(settings::Repository& Repository)
{
    ArchiveCatalog C;
    C.creators_ = archive::CreatorCatalog(Repository);
    C.select_ = [Candidates = navigation::FileContainerCandidates()](const QString& Name, bool Update)
        -> std::optional<plugins::ApprovedWcxOptions> {
        auto Ext = QFileInfo(Name).suffix();
        for (const auto& Candidate : Candidates) {
            if (Candidate.dopus_ || !Candidate.extensions_.contains(Ext, Qt::CaseInsensitive)) continue;
            if (Update && !(Candidate.wcx_.PackerCaps & PK_CAPS_MODIFY)) continue;
            auto Options = Candidate.options_;
            Options.passwordPrompt_ = {};
            return Options;
        }
        if (!Update || QStringList{"zip", "7z"}.contains(Ext, Qt::CaseInsensitive))
            return plugins::BuiltinSevenZipOptions();
        return {};
    };
    C.saved_ = [](const std::string& Path, unsigned Attempt, const storage::OperationContext& Context)
        -> storage::Result<storage::Password> {
        // RuntimeStore and its session cache belong to the GUI thread.
        auto Answer = std::make_shared<std::promise<std::optional<storage::Password>>>();
        auto Future = Answer->get_future();
        if (QMetaObject::invokeMethod(qApp, [=] {
            Answer->set_value(passwords::TryAutomaticArchivePassword(Path, Attempt, Context));
        }, Qt::QueuedConnection)) {
            QDeadlineTimer Until(5000);
            while (!Until.hasExpired() && !Context.stopToken_.stop_requested()) {
                if (Future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) continue;
                if (auto P = Future.get()) return std::move(*P);
                break;
            }
        }
        return storage::Error{storage::ErrorCategory::AccessDenied, "password.unavailable"};
    };
    return C;
}

Access accessOf(const pair::Pending& P)
{
    auto Extra = QCborValue::fromCbor(P.settings_).toMap();
    return {P.peer_.id_, P.peer_.user_, P.local_.generation_, P.peer_.name_, P.local_.roots_,
        P.local_.manage_, Extra.value(1).toBool(), Extra.value(2).toBool(), Extra.value(3).toBool(), P.local_.terminal_};
}

Settings read(const QString& Config)
{
    QSettings S(Config + "/peer.ini", QSettings::IniFormat);
    auto Port = S.value("port", 42022).toUInt();
    return {S.value("enabled", false).toBool(), S.value("internet", false).toBool(),
        S.value("login", true).toBool(), quint16(Port && Port <= 65535 ? Port : 42022), S.value("address").toString()};
}

class Host final : public QObject
{
public:
    Host(Model* Ui, QString Config, std::shared_ptr<operations::FileJobService> Files, ArchiveCatalog Catalog)
        : ui_(Ui), config_(Config), files_(std::move(Files)), catalog_(std::move(Catalog)) {}

    void Begin(Settings Value)
    {
        state_.settings_ = Value;
        state_.firewall_ = admin::RulesPresent(Value.enabled_ ? Value.port_ : 0, Value.internet_).value_or(false);
        state_.service_ = elevation::Running() != 0;
        store_ = std::make_unique<pair::Registry>(config_ + "/peer.allow");
        client_ = std::make_shared<Client>(config_);
        for (const auto& Pc : Computers(config_)) if (Pc.automatic_) client_->Submit({"peer.status", Pc.id_});
        formats();
        auto Find = [this](const Principal& Who) { return lookup(Who); };
        tasks_ = std::make_unique<Jobs>(*files_, *store_, config_ + "/peer-results", Find);
        auto Recovery = files_->Recovered();
        if (Recovery.isValid()) {
            Recovery.waitForFinished();
            if (!Recovery.isCanceled() && Recovery.resultCount() && Recovery.result().HasValue())
                tasks_->Reconcile(Recovery.result().Value());
        }
        bool UpdateService = state_.service_ && elevation::NeedsUpdate();
        for (const auto& P : store_->Registrations()) {
            if (UpdateService && accessOf(P).admin_ && elevation::Call(P.peer_.id_, admin::Verb::Update).Ok())
                UpdateService = false;
            auto Last = QSettings(config_ + "/peer.ini", QSettings::IniFormat).value("last/" + P.peer_.id_.toHex()).toDateTime();
            if (Last.isValid()) state_.last_.insert(P.peer_.id_, Last);
        }
        progress_ = new QTimer(this);
        connect(progress_, &QTimer::timeout, this, [this] { publish(); });
        network_ = new QTimer(this);
        connect(network_, &QTimer::timeout, this, [this] { refreshAddress(); });
        listen();
    }

    void CheckRules()
    {
        const auto& S = state_.settings_;
        auto Present = admin::RulesPresent(S.enabled_ ? S.port_ : 0, S.internet_);
        if (Present) state_.firewall_ = *Present;
        else state_.message_ = tr("방화벽 규칙을 확인할 수 없습니다.");
        state_.service_ = elevation::Running() != 0;
        publish();
    }
    void Plugins(ArchiveCatalog Value)
    {
        if (updating_) return;
        close();
        catalog_ = std::move(Value);
        formats();
        authorities_.clear();
        listen();
    }
    void Apply(Settings Value, QList<Access> Edits, std::optional<ArchiveCatalog> Catalog)
    {
        if (updating_) return;
        auto Previous = state_.settings_;
        if (Catalog) { catalog_ = std::move(*Catalog); formats(); }
        state_.message_.clear();
        for (auto& Edit : Edits) {
            auto P = store_->Active(Edit.id_);
            if (!P || P->peer_.user_ != Edit.key_ || P->local_.generation_ != Edit.generation_) continue;
            if (Edit == accessOf(*P)) continue;
            QCborArray Roots;
            if (Edit.roots_ != QStringList{"*"}) {
                for (const auto& Name : Edit.roots_) {
                    auto Root = policy::Root::Capture(Name);
                    if (!Root) return fail(tr("드라이브와 폴더를 확인하세요."));
                    Roots.append(QCborArray{Root->path_, Root->final_, Root->device_, Root->id_});
                }
            }
            if (accessOf(*P).admin_ && !elevation::Call(Edit.id_, admin::Verb::Revoke).Ok())
                state_.message_ = tr("서비스의 관리자 작업 등록을 확인하세요.");
            // Any new permission generation needs a fresh service policy.
            auto Extra = QCborMap{{1, Edit.permanent_ && Edit.manage_}, {2, Edit.password_}, {3, false}, {4, Roots}};
            if (!store_->Configure(*P, {Edit.generation_ + 1, Edit.roots_, Edit.manage_, Edit.terminal_},
                QCborValue(Extra).toCbor())) return fail(tr("접속 권한을 저장하지 못했습니다."));
        }
        if (Value == Previous) return publish();
        const bool Change = Value.enabled_ != Previous.enabled_ || (Value.enabled_ &&
            (Value.port_ != Previous.port_ || Value.internet_ != Previous.internet_));
        if (Change) {
            close();
            const bool Approved = Firewall(Value.enabled_ ? Value.port_ : 0, Value.internet_);
            auto Present = admin::RulesPresent(Value.enabled_ ? Value.port_ : 0, Value.internet_);
            state_.firewall_ = Present.value_or(state_.firewall_);
            if (!Value.enabled_) {
                if (!Present) state_.message_ = tr("접속 허용은 껐습니다. 방화벽 규칙을 확인할 수 없습니다.");
                else if (*Present) state_.message_ = tr("접속 허용은 껐습니다. 방화벽 규칙은 남아 있습니다.");
            } else if (!Approved || !Present.value_or(false)) {
                Value.enabled_ = false;
                state_.message_ = tr("방화벽 규칙을 변경하지 못했습니다.");
            }
        }
        {
            QLockFile Guard(config_ + "/pc.identity.lock");
            if (Guard.tryLock(2000)) pair::SetAsideForeign(config_);
        }
        QSettings S(config_ + "/peer.ini", QSettings::IniFormat);
        S.setValue("enabled", Value.enabled_);
        S.setValue("internet", Value.internet_);
        S.setValue("port", Value.port_);
        S.setValue("login", Value.login_);
        S.setValue("address", Value.address_);
        S.sync();
        if (S.status() != QSettings::NoError) return fail(tr("접속 설정을 저장하지 못했습니다."));
        state_.settings_ = Value;
        if (Change) listen();
        else { if (Value.enabled_ && Value.internet_) refreshAddress(); else publish(); }
    }

    void Issue(bool Manage)
    {
        if (updating_ || !state_.listening_ || !identity_) return;
        auto& S = state_.settings_;
        Cancel();
        auto Network = DefaultNetwork();
        QString Address = S.internet_ ? S.address_ : Network.local_.toString();
        if (S.internet_ && Address.isEmpty()) Address = External(Network.gateway_, stop_.get_token()).toString();
        state_.address_ = Address;
        state_.message_ = S.internet_ ? Guidance(Address) : QString();
        publish();
        if (S.internet_ && QHostAddress(Address).toIPv4Address() && state_.message_.isEmpty()) {
            discovery_ = std::make_unique<QUdpSocket>();
            if (discovery_->bind(QHostAddress::AnyIPv4, S.port_)) {
                auto Until = GetTickCount64() + 600000;
                connect(discovery_.get(), &QUdpSocket::readyRead, this, [this, Address, Until] {
                    while (discovery_->hasPendingDatagrams()) {
                        auto Question = discovery_->receiveDatagram(64);
                        auto Packet = Question.data();
                        if (GetTickCount64() >= Until || Packet.size() != 24 || !Packet.startsWith("HC-LAN-1")) continue;
                        auto Net = QNetworkInterface::interfaceFromIndex(int(Question.interfaceIndex()));
                        for (auto E : Net.addressEntries()) {
                            if (E.prefixLength() <= 0 || !Question.senderAddress().isInSubnet(E.ip(), E.prefixLength())) continue;
                            discovery_->writeDatagram(Packet + Address.toLatin1(), Question.senderAddress(), Question.senderPort());
                            break;
                        }
                    }
                });
            }
        }
        auto Value = pair::Code::Generate(QHostAddress(Address).toIPv4Address(), S.port_);
        auto Text = QString::fromLatin1(Value.Display().View());
        auto Now = GetTickCount64();
        pairing_.Open(std::move(Value), identity_->public_, {QDateTime::currentMSecsSinceEpoch(), {"*"}, Manage, false}, Now);
        QMetaObject::invokeMethod(ui_, [Ui = ui_, Text, Address, Now] { emit Ui->Code(Text, Address, Now + 600000); });
    }

    void Cancel() { discovery_.reset(); pairing_.Cancel(); }
    void Install(QList<Access> Selection)
    {
        if (updating_ || Selection.isEmpty()) return;
        if (!identity_) {
            client_->Wait(client_->Submit({"peer.initialize"}), stop_.get_token());
            identity_ = pair::Identity::Load(config_);
        }
        if (!identity_) return fail(tr("이 PC의 등록 정보를 열지 못했습니다."));
        QList<pair::Pending> Old, Next;
        for (auto& Pc : Selection) {
            auto P = store_->Active(Pc.id_);
            if (!P || Pc != accessOf(*P) || !Pc.manage_ || Pc.admin_) return fail(tr("PC의 접속 권한을 다시 확인하세요."));
            Old << *P;
            auto Extra = QCborValue::fromCbor(P->settings_).toMap();
            Extra.insert(3, true);
            Extra.insert(5, QCborArray::fromStringList(elevation::Paths(Pc)));
            ++P->local_.generation_;
            P->settings_ = QCborValue(Extra).toCbor();
            Next << *P;
        }
        if (!elevation::Enroll(Next, identity_->public_.id_, config_)) {
            state_.service_ = elevation::Running() != 0;
            return fail(tr("관리자 작업을 등록하지 못했습니다. Windows 승인과 허용한 폴더를 확인하세요."));
        }
        state_.service_ = true;
        for (int I = 0; I < Next.size(); ++I) {
            if (!store_->Configure(Old[I], Next[I].local_, Next[I].settings_)) {
                for (const auto& Entry : Next) elevation::Call(Entry.peer_.id_, admin::Verb::Revoke);
                for (int J = 0; J < I; ++J) {
                    auto Before = Old[J].local_;
                    Before.generation_ = Next[J].local_.generation_ + 1;
                    store_->Configure(Next[J], Before, Old[J].settings_);
                }
                return fail(tr("접속 권한이 바뀌어 관리자 작업을 등록하지 못했습니다."));
            }
        }
        state_.message_.clear();
        publish();
    }
    void RemoveService()
    {
        if (!Elevate("--admin-remove")) return fail(tr("관리자 서비스를 제거하지 못했습니다."));
        state_.service_ = false;
        for (auto& P : store_->Registrations()) {
            if (!accessOf(P).admin_) continue;
            auto Local = P.local_;
            ++Local.generation_;
            auto Extra = QCborValue::fromCbor(P.settings_).toMap();
            Extra.insert(3, false);
            Extra.remove(5);
            if (!store_->Configure(P, Local, QCborValue(Extra).toCbor())) return fail(tr("접속 권한을 저장하지 못했습니다."));
        }
        publish();
    }
    void Revoke(QByteArray Id)
    {
        auto P = store_->Active(Id);
        if (P && accessOf(*P).admin_ && !elevation::Call(Id, admin::Verb::Revoke).Ok())
            state_.message_ = tr("서비스에서 등록 해제를 확인하지 못했습니다.");
        if (!store_->Revoke(Id)) return fail(tr("등록을 해제하지 못했습니다."));
        Disconnect(Id);
        publish();
    }
    void Disconnect(QByteArray Id) { if (server_) server_->Disconnect(Id); }
    void StopJob(QString Id)
    {
        for (auto& Pair : tasks_->Active())
            if (Pair.second.id_ == Id.toStdString()) files_->Scheduler().Cancel(Pair.second.id_);
    }
    void Update(bool On)
    {
        if (!On) {
            if (!updating_) return;
            updating_ = false;
            if (server_) server_->Drain({});
            else listen();
            return;
        }
        updating_ = true;
        Cancel();
        if (server_) server_->Drain(QUuid::createUuid().toRfc4122());
        // Give the listener's control channel time to deliver the notice.
        // Jobs continue in the scheduler after the client has gone away.
        QTimer::singleShot(server_ ? 750 : 0, this, &Host::finishUpdate);
    }
    void Interrupt() { stop_.request_stop(); }
    ~Host() override { close(); }

private:
    void finishUpdate()
    {
        if (!updating_) return;
        if (!tasks_->Active().isEmpty()) {
            QTimer::singleShot(250, this, &Host::finishUpdate);
            return;
        }
        close();
        publish();
        QMetaObject::invokeMethod(ui_, &Model::Drained);
    }

    std::shared_ptr<policy::Authority> lookup(const Principal& Who)
    {
        std::lock_guard Guard(mutex_);
        auto& A = authorities_[Who.peer_];
        if (A && A->Allows(Who, policy::Right::Read)) return A;
        auto P = store_->Active(Who.peer_);
        if (!P || P->peer_.user_ != Who.key_ || P->local_.generation_ != Who.generation_) return {};
        auto V = accessOf(*P);
        policy::Grant G{V.id_, V.key_, V.generation_, {}, V.manage_, V.permanent_, V.password_, V.terminal_, formats_,
            V.roots_ == QStringList{"*"}};
        for (auto Item : QCborValue::fromCbor(P->settings_).toMap().value(4).toArray()) {
            auto R = Item.toArray();
            if (R.size() != 4) return {};
            G.roots_.append({R[0].toString(), R[1].toString(), R[2].toString(), R[3].toByteArray()});
        }
        if (!G.allDrives_ && G.roots_.size() != V.roots_.size()) return {};
        auto Policy = std::make_shared<policy::Authority>(*store_);
        if (!Policy->Install(std::move(G))) return {};
        return A = Policy;
    }
    void refreshAddress()
    {
        auto& S = state_.settings_;
        auto Ip = S.address_;
        if (Ip.isEmpty()) Ip = External(DefaultNetwork().gateway_, stop_.get_token()).toString();
        state_.address_ = Ip;
        state_.message_ = Guidance(Ip);
        QSettings Values(config_ + "/peer.ini", QSettings::IniFormat);
        if (!Ip.isEmpty() && state_.message_.isEmpty() && (Ip != Values.value("previousAddress").toString()
            || S.port_ != Values.value("previousPort").toUInt())) {
            if (Values.contains("previousAddress")) {
                for (const auto& P : store_->Registrations()) {
                    auto Source = Values.value("source/" + P.peer_.id_.toHex()).toString();
                    auto Port = Values.value("sourcePort/" + P.peer_.id_.toHex()).toUInt();
                    if (!Port || Port > 65535 || Source.isEmpty() || !Guidance(Source).isEmpty()) continue;
                    client_->Submit({"peer.notify", {}, 0, 10000, {{1, Source}, {2, int(Port)}, {3, P.peer_.host_}, {4, S.port_}}});
                }
            }
            Values.setValue("previousAddress", Ip);
            Values.setValue("previousPort", S.port_);
        }
        publish();
    }
    void close()
    {
        ++epoch_;
        if (network_) network_->stop();
        server_.reset();
        shells_.Stop();
        Cancel();
        sessions_.clear();
        state_.connected_.clear();
        state_.listening_ = false;
    }
    void listen()
    {
        const auto& S = state_.settings_;
        state_.address_ = S.address_;
        if (!S.enabled_) return publish();
        auto Init = client_->Wait(client_->Submit({"peer.initialize"}), stop_.get_token());
        identity_ = pair::Identity::Load(config_);
        if (!identity_ || Init.kind_ != Kind::Response) return fail(tr("이 PC의 등록 정보를 열지 못했습니다."));
        auto Find = [this](const Principal& Who) { return lookup(Who); };
        Browse Files(Find, ListArchives(catalog_));
        Options O;
        O.enabled_ = true;
        O.internet_ = S.internet_;
        O.port_ = S.port_;
        O.bind_ = "::";
        O.hostPrivate_ = identity_->host_;
        O.registry_ = store_.get();
        O.pairing_ = &pairing_;
        auto Epoch = ++epoch_;
        O.ready_ = [this, Epoch](quint16, quint32) {
            QMetaObject::invokeMethod(this, [=, this] {
                if (Epoch != epoch_) return;
                state_.listening_ = true;
                state_.message_.clear();
                if (state_.settings_.internet_) { network_->start(300000); refreshAddress(); } else publish();
            });
        };
        O.failed_ = [this, Epoch] {
            QMetaObject::invokeMethod(this, [=, this] {
                if (Epoch != epoch_) return;
                state_.listening_ = false;
                fail(tr("접속을 받을 수 없습니다. %1 포트를 다른 프로그램이 사용 중인지 확인하세요.").arg(state_.settings_.port_));
            });
        };
        O.notificationKey_ = [Config = config_](const QByteArray& Id, const QByteArray& Key) {
            if (Key.isEmpty()) return false;
            auto Name = QUuid::fromRfc4122(Id).toString(QUuid::WithoutBraces);
            for (const auto& Pc : Computers(Config)) if (Pc.id_ == Name) return Pc.notify_ == Key;
            return false;
        };
        O.address_ = [Config = config_](const Principal& Who, const QString& Source, quint16 Port, qint64) {
            return Who.address_ && UpdateComputerAddress(Config, QUuid::fromRfc4122(Who.peer_).toString(QUuid::WithoutBraces),
                Who.key_, Source, Port);
        };
        O.connected_ = [this, Epoch](const Principal& Who, const QString&, bool New) {
            QMetaObject::invokeMethod(this, [=, this] {
                if (Epoch != epoch_) return;
                auto P = store_->Active(Who.peer_);
                if (!P || P->peer_.user_ != Who.key_) return;
                if (New) {
                    Cancel();
                    if (state_.service_) elevation::Call(Who.peer_, admin::Verb::Revoke);
                }
                if (New) QSettings(config_ + "/peer.ini", QSettings::IniFormat).remove("sourcePort/" + Who.peer_.toHex());
                sessions_[Who.peer_].insert(Who.session_);
                auto Now = QDateTime::currentDateTime();
                state_.connected_.insert(Who.peer_, Now);
                state_.last_.insert(Who.peer_, Now);
                QSettings(config_ + "/peer.ini", QSettings::IniFormat).setValue("last/" + Who.peer_.toHex(), Now);
                publish();
                QMetaObject::invokeMethod(ui_, [Ui = ui_, New, Name = P->peer_.name_] {
                    if (New) emit Ui->Code({}, {}, 0);
                    if (Ui->notify_) Ui->notify_(QObject::tr("접속 허용"), New ?
                        QObject::tr("%1 등록").arg(Name) : QObject::tr("%1 접속").arg(Name));
                });
            });
        };
        O.returnPort_ = [this, Epoch](const Principal& Who, const QString& Source, quint16 Port) {
            QMetaObject::invokeMethod(this, [=, this] {
                if (Epoch != epoch_ || !sessions_.value(Who.peer_).contains(Who.session_)) return;
                auto P = store_->Active(Who.peer_);
                if (!P || P->peer_.user_ != Who.key_ || P->local_.generation_ != Who.generation_) return;
                QSettings Saved(config_ + "/peer.ini", QSettings::IniFormat);
                auto V4 = QHostAddress(Source).toIPv4Address();
                Saved.setValue("source/" + Who.peer_.toHex(), V4 ? QHostAddress(V4).toString() : Source);
                Saved.setValue("sourcePort/" + Who.peer_.toHex(), Port);
            });
        };
        O.closed_ = [this, Epoch](const Principal& Who) {
            QMetaObject::invokeMethod(this, [=, this] {
                if (Epoch != epoch_ || Who.address_) return;
                sessions_[Who.peer_].remove(Who.session_);
                if (sessions_[Who.peer_].isEmpty()) state_.connected_.remove(Who.peer_);
                publish();
            });
        };
        EnableArchives(*tasks_, Files, catalog_);
        Files.Bind(O);
        tasks_->Bind(O);
        EnableView(O, Find);
        EnableFind(O, Find);
        EnableEdit(O, Find);
        EnableCompare(O, Find);
        EnableIndex(O, Find);
        shells_.Bind(O, Find);
        elevation::Bind(O, *store_, identity_->public_.id_, ui_, notices_);
        O.execute_ = [this, Previous = O.execute_](const Principal& Who, const QString& Channel,
            const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
            auto Result = Previous(Who, Channel, F, Stop, Emit);
            if (F.kind_ == Kind::Request && Result.kind_ == Kind::Response) {
                auto R = Request::Parse(F.Fields());
                if (R && R->op_ == "job.submit") QMetaObject::invokeMethod(this, &Host::publish);
            }
            return Result;
        };
        server_ = std::make_unique<Receiver>(O);
        publish();
    }
    void fail(QString Message) { state_.message_ = Message; publish(); }
    void formats()
    {
        formats_.clear();
        for (auto& Creator : catalog_.creators_)
            if (Creator.available_) for (auto& F : Creator.descriptor_.formats_) formats_ << QString::fromStdString(F.format_).toLower();
    }
    void publish()
    {
        shells_.Prune();
        state_.peers_.clear();
        for (const auto& P : store_->Registrations()) state_.peers_.append(accessOf(P));
        state_.tasks_.clear();
        for (const auto& [Id, Job] : tasks_->Active()) {
            auto Total = Job.progress_.bytesTotal_.value_or(0);
            state_.tasks_[Id].append({QString::fromStdString(Job.id_), QString::fromStdString(Job.metadata_.label_),
                Total ? int(double(Job.progress_.bytesDone_) * 100 / Total) : 0});
        }
        if (state_.tasks_.isEmpty()) progress_->stop();
        else if (!progress_->isActive()) progress_->start(1000);
        if (last_ == state_) return;
        last_ = state_;
        QMetaObject::invokeMethod(ui_, [Ui = ui_, S = state_] { Ui->Publish(S); });
    }

    Model* ui_;
    QString config_;
    std::shared_ptr<operations::FileJobService> files_;
    ArchiveCatalog catalog_;
    QStringList formats_;
    std::stop_source stop_;
    State state_, last_;
    QTimer *progress_ = nullptr, *network_ = nullptr;
    int epoch_ = 0;
    bool updating_ = false;
    std::mutex mutex_;
    QHash<QByteArray, QSet<QByteArray>> sessions_;
    std::shared_ptr<Client> client_;
    std::shared_ptr<admin::Notices> notices_ = std::make_shared<admin::Notices>();
    std::optional<pair::Identity> identity_;
    std::unique_ptr<pair::Registry> store_;
    pair::Receiver pairing_;
    QHash<QByteArray, std::shared_ptr<policy::Authority>> authorities_;
    std::unique_ptr<Jobs> tasks_;
    Shells shells_;
    std::unique_ptr<QUdpSocket> discovery_;
    std::unique_ptr<Receiver> server_;
};
}

Model* Current() { return Instance; }

bool PrepareUpdate()
{
    auto* Ui = Current();
    if (!Ui || !Ui->update_) return true;
    QEventLoop Loop;
    QProgressDialog Wait(QObject::tr("다른 PC에서 맡긴 작업이 끝나면 업데이트합니다."), QObject::tr("취소"), 0, 0);
    Wait.setWindowModality(Qt::ApplicationModal);
    Wait.setMinimumDuration(1500);
    Wait.setValue(0);
    bool Finished = false;
    QObject::connect(Ui, &Model::Drained, &Loop, [&] { Finished = true; Loop.quit(); });
    QObject::connect(Ui, &QObject::destroyed, &Loop, &QEventLoop::quit);
    QObject::connect(&Wait, &QProgressDialog::canceled, &Loop, &QEventLoop::quit);
    Ui->update_(true);
    Loop.exec();
    if (!Finished) RestoreAfterUpdate();
    return Finished;
}

void RestoreAfterUpdate()
{
    if (Instance && Instance->update_) Instance->update_(false);
}

static void activate(Model* Ui, const QString& Directory, settings::Repository& Repository,
    std::shared_ptr<operations::FileJobService> Jobs, std::shared_ptr<QLockFile> Lock)
{
    auto* Worker = new QThread(Ui);
    auto* H = new Host(Ui, Directory, Jobs, Ui->state_.settings_.enabled_ ? catalog(Repository) : ArchiveCatalog{});
    H->moveToThread(Worker);
    QObject::connect(Worker, &QThread::finished, H, &QObject::deleteLater);
    auto Stop = [Worker, H, Lock] {
        if (Worker->isRunning()) {
            H->Interrupt();
            Worker->quit();
            Worker->wait();
        }
    };
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, Ui, Stop);
    QObject::connect(Ui, &QObject::destroyed, Stop);
    Worker->start();
    QMetaObject::invokeMethod(H, [H, S = Ui->state_.settings_] { H->Begin(S); });
    Ui->apply_ = [H, Ui, &Repository](Settings S, QList<Access> Edits) {
        std::optional<ArchiveCatalog> Catalog;
        if (S.enabled_ && !Ui->state_.settings_.enabled_) Catalog = catalog(Repository);
        QMetaObject::invokeMethod(H, [=] { H->Apply(S, Edits, Catalog); });
    };
    Ui->checkRules_ = [H] { QMetaObject::invokeMethod(H, &Host::CheckRules); };
    Ui->plugins_ = [Ui, H, &Repository, Last = Repository.CommittedObject().value("plugins")]() mutable {
        auto Next = Repository.CommittedObject().value("plugins");
        if (Next == Last) return;
        Last = Next;
        if (Ui->state_.settings_.enabled_)
            QMetaObject::invokeMethod(H, [H, Fresh = catalog(Repository)] { H->Plugins(Fresh); });
    };
    Ui->issue_ = [H](bool Manage) { QMetaObject::invokeMethod(H, [=] { H->Issue(Manage); }); };
    Ui->cancel_ = [H] { QMetaObject::invokeMethod(H, &Host::Cancel); };
    Ui->install_ = [H](QList<Access> Selection) { QMetaObject::invokeMethod(H, [=] { H->Install(Selection); }); };
    Ui->removeService_ = [H] { QMetaObject::invokeMethod(H, &Host::RemoveService); };
    Ui->revoke_ = [H](QByteArray Id) { QMetaObject::invokeMethod(H, [=] { H->Revoke(Id); }); };
    Ui->disconnect_ = [H](QByteArray Id) { QMetaObject::invokeMethod(H, [=] { H->Disconnect(Id); }); };
    Ui->stop_ = [H](QString Id) { QMetaObject::invokeMethod(H, [=] { H->StopJob(Id); }); };
    Ui->update_ = [H](bool On) { QMetaObject::invokeMethod(H, [=] { H->Update(On); }); };
}

void StartHost(QObject* Parent, const QString& Directory, settings::Repository& Repository,
    std::shared_ptr<operations::FileJobService> Jobs)
{
    auto* Ui = new Model(Parent);
    Instance = Ui;
    auto Lock = std::make_shared<QLockFile>(Directory + "/peer.owner");
    if (!Lock->tryLock(0)) return;
    Ui->state_.settings_ = read(Directory);
    // A folder copied from another PC must not open this one with that PC's settings.
    if (Ui->state_.settings_.enabled_ && pair::Foreign(Directory)) Ui->state_.settings_ = {};
    Ui->refresh_ = [Ui, Directory, &Repository, Jobs, Lock] {
        if (!Ui->apply_) activate(Ui, Directory, Repository, Jobs, Lock);
        else Ui->checkRules_();
    };
    if (Ui->state_.settings_.enabled_ || QFileInfo::exists(Directory + "/peer.allow")) return Ui->refresh_();
    for (const auto& Pc : Computers(Directory)) if (Pc.automatic_) return Ui->refresh_();
}
}
