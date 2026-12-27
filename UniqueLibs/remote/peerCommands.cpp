#include "stdafx.h"
#include "peerCommands.hpp"

/// 고유 라이브러리
#include "panelSessions.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QAction>
#include <QCborArray>

namespace hc::remote::panel
{
    using namespace hc::operations;

    bool ChangesFiles(const QString &Command)
    {
        static const QSet<QString> Commands{"hc.file.move", "hc.file.rename", "hc.file.batchRename", "hc.file.mkdir", "hc.file.new", "hc.file.delete",
            "hc.file.attributes", "hc.archive.create", "hc.archive.extract", "hc.iso.create", "hc.clipboard.cut", "hc.clipboard.paste"};
        return Commands.contains(Command);
    }

    QString ReadOnlyReason(const QString &PathText)
    {
        const auto Key = IsPeer(PathText) ? PathText.section('/', 2, 2) : QString();
        return Key.isEmpty() || !Sessions::Shared().ReadOnly(Key) ? QString()
            : QObject::tr("%1에서 이 PC에 읽기만 허용했습니다. 바꾸려면 그 PC의 연결 설정에서 권한을 바꾸세요.").arg(PcLabel(Key));
    }

    QString ReadOnlyReason(const storage::Locator &At) { return ReadOnlyReason(QString::fromStdString(At.root_)); }

    QString BlockedReason(const storage::Locator &At, const QString &Command)
    {
        if (!IsPeer(At) || !ChangesFiles(Command))
            return {};
        if (Command == "hc.archive.extract" || ((Command == "hc.archive.create" || Command == "hc.iso.create") && At.kind_ != storage::LocatorKind::Archive))
            return {};
        if (const auto Denied = ReadOnlyReason(At); !Denied.isEmpty())
            return Denied;
        if (At.kind_ != storage::LocatorKind::Archive)
            return {};
        // 압축 파일 하나의 항목은 그 PC가 넣고 지운다. 압축 속 압축은 받아 온 사본이라 고쳐도 그 PC에 남지 않는다.
        return (Command == "hc.file.delete" || Command == "hc.file.move" || Command == "hc.clipboard.paste") && At.nesting_.size() == 1 ? QString()
            : QObject::tr("다른 PC의 압축 파일 안에서는 이 명령을 쓸 수 없습니다. 압축을 푼 뒤 바꾸세요.");
    }

    void EnableCommand(QAction *Command, const QString &Id, bool Enabled, const QString &Denied)
    {
        if (!Command)
            return;
        const bool Blocked = Enabled && !Denied.isEmpty() && ChangesFiles(Id);
        const auto Own = Command->property("hc.ownToolTip");
        if (Blocked && Command->toolTip() != Denied)
        {
            if (!Own.isValid())
                Command->setProperty("hc.ownToolTip", Command->toolTip());
            Command->setToolTip(Denied);
        }
        else if (!Blocked && Own.isValid())
        {
            Command->setToolTip(Own.toString());
            Command->setProperty("hc.ownToolTip", {});
        }
        Command->setEnabled(Enabled && !Blocked);
    }

    storage::Locator Outside(storage::Locator At)
    {
        if (At.kind_ != storage::LocatorKind::Archive)
            return At;
        At.nesting_.clear();
        At.kind_ = storage::LocatorKind::Plugin;
        return remote::Parent(At).value_or(At);
    }

    QString FolderOnPc(const storage::Locator &At) { return PcFolder(Outside(At)); }

    std::optional<storage::Locator> OnPc(const QString &Pc, const QString &Path)
    {
        if (Path.size() < 2 || Path[1] != ':')
            return {};
        const auto First = ParsePath("hc://" + Pc + '/');
        return First ? Within(*First, Path, {}) : std::nullopt;
    }

    namespace
    {
        QJsonObject connections() { return hc::settings::AppSettings().CommittedObject()["connections"].toObject(); }
        bool onServer(const storage::Locator &At) { return IsRemote(At) && !IsPeer(At); }

        // '이름:/폴더', 또는 서버의 폴더에서 시작한 작업이면 '/폴더'와 그 폴더 기준의 상대 경로.
        std::optional<PcDestination> serverFolder(const QString &Text, const storage::Locator &Source, const storage::Locator &Initial)
        {
            const auto Section = connections();
            const auto Matches = Aliases(Text, Section);
            const bool Here = onServer(Source);
            const bool Drive = Text.size() > 1 && Text[1] == ':';
            if (Matches.isEmpty() && (!Here || Text.trimmed().isEmpty() || Drive || Text.contains(":/") || Text.startsWith("//")))
                return {};
            PcDestination Result;
            Result.server_ = true;
            Result.id_ = Matches.isEmpty() ? Id(Source) : Matches.firstKey();
            // 이름이 같은 연결이 여럿이면 지금 보는 서버를 고른다.
            for (const auto &At : {Source, Initial})
                if (onServer(At) && Matches.contains(Id(At)))
                    Result.id_ = Id(At);
            Result.name_ = Profile(Section, Result.id_)["name"].toString();
            const auto Folder = Matches.isEmpty() ? Text : Text.mid(Text.indexOf(":/") + 1);
            const auto Base = Matches.isEmpty() ? std::optional(Outside(Source)) : ParsePath("sftp://" + Result.id_ + '/');
            const auto Target = Base ? Within(*Base, Folder, Section) : std::nullopt;
            if (!Target)
                Result.error_ = QObject::tr("서버의 폴더를 '%1:/폴더'처럼 입력하세요.").arg(Result.name_);
            else if (Sessions::Shared().Status(Result.id_) != State::Ready)
                Result.error_ = QObject::tr("%1에 연결되어 있지 않습니다. 먼저 연결하세요.").arg(Result.name_);
            if (Target)
                Result.path_ = Label(*Target, Section, true).mid(Result.name_.size() + 1);
            return Result;
        }
    } // namespace

    std::optional<storage::Locator> Chosen(const PcDestination &At)
    {
        if (At.id_.isEmpty())
            return {};
        if (!At.server_)
            return OnPc(At.id_, At.path_);
        const auto Top = ParsePath("sftp://" + At.id_ + '/');
        return Top ? Within(*Top, At.path_, connections()) : std::nullopt;
    }

    ResolvePc DestinationResolver(const storage::Locator &Source, const storage::Locator &Initial, bool Servers)
    {
        const auto From = IsPeer(Source) ? Id(Source) : QString();
        const auto Current = IsPeer(Initial) ? Id(Initial) : From;
        ResolvePc Resolver;
        Resolver.path_ = [From, Current, Source, Initial, Servers](const QString &Input, const QString &Native) {
            PcDestination Result;
            Result.path_ = Native;
            const auto Text = QDir::fromNativeSeparators(Input);
            // 서버의 맨 위 폴더를 기준으로 한 상대 경로는 이 PC의 네트워크 경로처럼 풀릴 수 있어 서버부터 본다.
            if (Servers && (Native.isEmpty() || (onServer(Source) && !QDir::isAbsolutePath(Text))))
                if (auto Server = serverFolder(Text, Source, Initial))
                    return *Server;
            std::optional<Location> Target;
            if (!Native.isEmpty()) {
                if (From.isEmpty() || QDir::isAbsolutePath(Text)) return Result;
                Target = OnPc(From, Native);
            } else if (Text.contains(":/")) {
                Target = PcPath(Text, Current);
            }
            if (!Target || Target->kind_ != storage::LocatorKind::Plugin || Path(*Target).section('/', 3, 3).isEmpty()) {
                Result.path_.clear();
                Result.error_ = Servers ? QObject::tr("내 PC는 D:\\폴더, 다른 PC는 '작업실 PC D:\\폴더', 서버는 '빌드 서버:/폴더'처럼 입력하세요.")
                    : QObject::tr("내 PC는 D:\\폴더, 다른 PC는 등록한 이름과 경로를 함께 입력하세요. 예: 작업실 PC D:\\폴더");
                return Result;
            }
            Result.id_ = Id(*Target);
            Result.same_ = From == Result.id_;
            Result.name_ = PcLabel(Result.id_);
            Result.path_ = QDir::fromNativeSeparators(PcFolder(*Target));
            Result.error_ = ReadOnlyReason(*Target);
            return Result;
        };
        // 패널을 열지 않고 입력한 PC는 권한을 처음 확인하는 동안 수락을 보류한다.
        Resolver.check_ = [Pending = std::make_shared<QMap<QString, bool>>()](const QString &Key, QObject *Owner, std::function<void()> Refresh) -> QString {
            auto &Connections = Sessions::Shared();
            if (Key.isEmpty() || !Connections.links_.value(Key).features_.isEmpty()
                || !Profile(connections(), Key).isEmpty()) return {};
            if (Pending->value(Key)) return QObject::tr("%1에 연결할 수 없습니다. 연결 상태를 확인하세요.").arg(PcLabel(Key));
            if (!Pending->contains(Key)) {
                Pending->insert(Key, false);
                Connections.links_[Key].peer_ = true;
                auto *Reply = new QFutureWatcher<Frame>(Owner);
                QObject::connect(Reply, &QFutureWatcherBase::finished, Owner, [Reply, Key, Refresh, Pending] {
                    Reply->deleteLater();
                    auto &Links = Sessions::Shared();
                    if (Reply->future().resultCount()) Links.Permit(Key, Reply->result());
                    if (Links.links_.value(Key).features_.isEmpty()) Pending->insert(Key, true);
                    else Pending->remove(Key);
                    Refresh();
                });
                Reply->setFuture(Connections.Ensure(hc::settings::Paths().directory_)->Submit({"peer.status", Key, 0, 10000}).result_);
            }
            return QObject::tr("%1에 파일을 저장할 수 있는지 확인하고 있습니다.").arg(PcLabel(Key));
        };
        return Resolver;
    }

    std::vector<storage::Locator> ChangedFolders(const JobMetadata &Meta)
    {
        std::vector<storage::Locator> Found;
        const auto Add = [&](const std::string &Text, bool Itself) {
            const auto At = IsPeer(QString::fromStdString(Text)) ? ParsePath(QString::fromStdString(Text)) : std::nullopt;
            if (!At)
                return;
            const auto Folder = Outside(*At);
            if (Itself && At->kind_ != storage::LocatorKind::Archive)
                Found.push_back(Folder);
            if (const auto Up = At->kind_ == storage::LocatorKind::Archive ? std::optional(Folder) : remote::Parent(Folder))
                Found.push_back(*Up);
        };
        if (Meta.kind_ != JobKind::Copy && Meta.kind_ != JobKind::Extract)
            Add(Meta.source_, false);
        Add(Meta.destination_, true);
        return Found;
    }

    PeerWork ExtractWork(const storage::Locator &From, std::vector<storage::EntrySnapshot> Sources,
                         std::shared_ptr<storage::ISelectionManifest> Selection, const ExtractChoice &Choice)
    {
        PeerWork Work;
        Work.pc_ = Id(From);
        Work.op_ = "extract";
        Work.sources_ = std::move(Sources);
        Work.selection_ = std::move(Selection);
        Work.destination_ = Choice.destination_;
        Work.createParents_ = true;
        Work.options_ = {{6, Choice.conflict_}, {8, true}, {11, Choice.paths_}, {12, Choice.separate_}, {13, Choice.pattern_}};
        return Work;
    }

    std::optional<PeerWork> ArchiveWork(const storage::Locator &From, const plugins::ArchiveCreateRequest &Request,
                                        std::shared_ptr<storage::ISelectionManifest> Selection, std::optional<storage::Password> Secret)
    {
        PeerWork Work;
        Work.pc_ = Id(From);
        Work.op_ = "createArchive";
        Work.sources_ = Request.sources_;
        Work.selection_ = std::move(Selection);
        Work.destination_ = OnPc(Work.pc_, QString::fromStdString(Request.output_.root_));
        if (!Work.destination_)
            return {};
        Work.createParents_ = true;
        const auto &Parts = Request.composition_;
        QCborMap Settings{{13, Parts.includeSubdirectories_}, {14, Parts.OmitSelectedFolderRoot()}};
        if (Request.volumeBytes_)
            Settings.insert(11, qint64(Request.volumeBytes_));
        if (Request.selfExtracting_)
            Settings.insert(12, true);
        const auto Number = [&](int Key, const auto &Value) { if (Value) Settings.insert(Key, qint64(*Value)); };
        if (const auto *Seven = std::get_if<plugins::SevenZipCreateSettings>(&Request.settings_))
        {
            Settings.insert(1, int(Seven->level_));
            Settings.insert(2, int(Seven->method_));
            Number(3, Seven->dictionaryBytes_);
            Number(4, Seven->wordSize_);
            Number(5, Seven->threads_);
            Settings.insert(6, int(Seven->solid_));
            Number(7, Seven->solidBlockBytes_);
            if (Seven->encrypt_)
                Settings.insert(8, true);
            if (Seven->encrypt_ && Seven->encryptHeaders_)
                Settings.insert(9, true);
            Settings.insert(10, Seven->verifyContents_);
        }
        else if (const auto *Iso = std::get_if<plugins::IsoCreateSettings>(&Request.settings_))
        {
            Settings.insert(10, Iso->verifyContents_);
            Settings.insert(15, int(Iso->profile_));
            Settings.insert(16, QString::fromStdString(Iso->volumeLabel_));
            Settings.insert(17, Iso->shareDuplicateContents_);
            Settings.insert(18, qint64(Iso->maxImageBytes_));
            Settings.insert(19, Iso->preserveEntryTimes_);
        }
        else
            return {};
        Work.options_ = {{6, "ask"}, {10, QString::fromStdString(Request.format_)}, {11, Parts.preservePaths_},
            {12, Parts.separateArchives_}, {14, Settings}};
        if (Secret)
            Work.password_ = std::make_shared<storage::Password>(std::move(*Secret));
        return Work;
    }
} // namespace hc::remote::panel
