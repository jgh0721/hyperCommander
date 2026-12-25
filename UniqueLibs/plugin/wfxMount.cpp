#include "stdafx.h"
#include "wfxMount.hpp"

/// 고유 라이브러리
#include "pluginHost/hostedDataProviders.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "commonLibs/columns/builtInColumns.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextDocument>
#include <numeric>

namespace hc::wfx
{
    using namespace storage;
    using plugins::Turn;
    using plugins::WireKind;
    namespace
    {
        // 열 값과 그림은 급하지 않지만 무한정 기다리지는 않는다. 시간이 지나면 플러그인에 멈추라고 알린다.
        constexpr auto ValueLimit = std::chrono::seconds(60);
        QString bindingKey(const QString& Binary)
        {
            return QString::fromLatin1(QCryptographicHash::hash(QDir::fromNativeSeparators(Binary).toCaseFolded().toUtf8(), QCryptographicHash::Md5).toHex());
        }
        Error gone() { return {ErrorCategory::Unavailable, "wfx-connection-closed", {"wfx"}}; }
        QVector<columns::FieldDefinition> decodeFields(const QJsonArray& Items, const QString& Name, const QString& Binary,
            QHash<QString, std::pair<int, int>>& Queries)
        {
            QVector<columns::FieldDefinition> Fields;
            const auto Prefix = "wfx." + bindingKey(Binary) + '.';
            for (const auto& Item : Items) {
                const auto Field = plugins::DecodeMetadataField(Item.toObject());
                if (Field.type_ == plugins::MetadataType::FullText) continue;
                const auto Base = PlainText(QString::fromStdString(Field.name_));
                for (int Unit = 0; Unit < std::max(1, int(Field.units_.size())); ++Unit) {
                    const auto Id = Prefix + QString::number(Field.index_) + '.' + QString::number(Unit);
                    if (!columns::IsPluginField(Id)) continue;
                    auto Title = Name + " / " + Base;
                    if (Unit < int(Field.units_.size()) && !Field.units_[Unit].empty())
                        Title += " [" + PlainText(QString::fromStdString(Field.units_[Unit])) + ']';
                    columns::FieldDefinition Definition{Id, Title, columns::MetadataFieldType(Field.type_),
                        columns::ProviderKind::Wdx, columns::EvaluationCost::Background};
                    Definition.group_ = Name;
                    Definition.descending_ = Field.descending_;
                    for (const auto& Choice : Field.choices_) {
                        const auto Text = PlainText(QString::fromStdString(Choice));
                        Definition.choices_.append({Text, Text});
                    }
                    Fields.append(Definition);
                    Queries.insert(Id, {Field.index_, Unit});
                }
            }
            return Fields;
        }
        // 기본 보기의 표준 열. 속성 글자는 유닉스 권한 열이 대신한다.
        QString standardField(const QString& Name)
        {
            static const QHash<QString, QString> Fields{{"size", "file.size"}, {"writetime", "file.modified"}, {"writedate", "file.modified"},
                {"writedatetime", "file.modified"}, {"creationtime", "file.created"}, {"creationdate", "file.created"},
                {"accesstime", "file.accessed"}, {"accessdate", "file.accessed"}, {"attributes", "file.remote.permissions"},
                {"attributestr", "file.remote.permissions"}, {"ext", "file.extension"}, {"path", "file.parentPath"}};
            return Fields.value(Name.toLower());
        }
    }

    Mount::Mount(QString Key, QString Name, QString Binary, QString Manifest, QSet<QString> Exports, std::weak_ptr<plugins::PluginProcess> Process)
        : key_(std::move(Key)), name_(std::move(Name)), binary_(std::move(Binary)), manifest_(std::move(Manifest)),
          exports_(std::move(Exports)), process_(std::move(Process))
    {
        if (const auto Host = process_.lock()) asksBackground_ = (Host->WfxBackgroundFlags() & 4) && (Host->WfxBackgroundFlags() & 3);
    }
    std::shared_ptr<const Details> Mount::Info() const { std::lock_guard Lock(lock_); return info_; }
    Result<QJsonObject> Mount::Query(QJsonObject Request, OperationContext Context, Turn Order) const
    {
        const auto Host = process_.lock();
        return Host ? Host->DataCall(WireKind::MetadataQuery, std::move(Request), std::move(Context), Order) : Result<QJsonObject>(gone());
    }
    Result<Opened> Mount::Execute(const QString& Path, const QString& Verb, OperationContext Context) const
    {
        const auto Host = process_.lock(); if (!Host) return gone();
        const auto Reply = Host->DataCall(WireKind::StorageMutate, {{"action", "execute"}, {"path", Path}, {"verb", Verb}}, std::move(Context));
        if (!Reply.HasValue()) return Reply.Failure();
        const int Code = Reply.Value()["code"].toInt(1);
        if (Code > 0 || Code < -2) return Error{ErrorCategory::Internal, "host-wfx-execute-result", {"wfx"}};
        return Opened{Code, Reply.Value()["target"].toString()};
    }
    Result<QVector<Event>> Mount::Events(OperationContext Context) const
    {
        const auto Reply = Query({{"action", "events"}}, std::move(Context), Turn::Request);
        if (!Reply.HasValue()) return Reply.Failure();
        QVector<Event> Items;
        for (const auto& Item : Reply.Value()["events"].toArray()) {
            const auto Object = Item.toObject();
            const Event Value{Object["type"].toInt(), Object["utc"].toInteger()};
            if (Value.type_ >= 1 && Value.type_ <= 7 && Value.utcMs_ > 0) Items.append(Value);
        }
        return Items;
    }
    Result<QString> Mount::LocalPath(const QString& Path, OperationContext Context) const
    {
        const auto Reply = Query({{"action", "local"}, {"path", Path}}, std::move(Context), Turn::Request);
        if (!Reply.HasValue()) return Reply.Failure();
        const auto Native = QDir::cleanPath(Reply.Value()["path"].toString());
        const QFileInfo File(Native);
        if (!File.isAbsolute() || !File.isFile()) return Error{ErrorCategory::NotFound, "wfx-local-missing", {"wfx"}};
        return QDir::toNativeSeparators(Native);
    }
    columns::CellValue Mount::Value(const QString& Path, const QString& Field, std::stop_token Stop, bool Explicit) const
    {
        using columns::CellValue;
        using columns::ValueState;
        const auto Detail = Info();
        const auto At = Detail->queries_.constFind(Field);
        if (At == Detail->queries_.cend()) return CellValue::Missing(ValueState::Unsupported, "plugin-field-unavailable");
        OperationContext Context; Context.stopToken_ = Stop;
        Context.deadline_ = std::chrono::steady_clock::now() + ValueLimit;
        Context.workload_.intent_ = Explicit ? WorkloadIntent::Explicit : WorkloadIntent::Automatic;
        const auto Ask = [&](bool Defer) {
            return Query({{"action", "value"}, {"path", Path}, {"field", At->first}, {"unit", At->second}, {"defer", Defer}}, Context);
        };
        auto Reply = Ask(!Explicit);
        // 0은 오래 걸리는 값이다. 이미 뒤에서 부르고 있으므로 바로 계산하게 한다.
        if (Reply.HasValue() && Reply.Value()["type"].toInt(-99) == 0) Reply = Ask(false);
        if (!Reply.HasValue()) return CellValue::Missing(ValueState::Error, QString::fromStdString(Reply.Failure().code_));
        const auto Value = plugins::DecodeMetadataValue(Reply.Value());
        return Value.HasValue() ? columns::MetadataCell(Value.Value()) : CellValue::Missing(ValueState::Error, QString::fromStdString(Value.Failure().code_));
    }
    void Mount::SetBackgroundConsent(bool Allowed) const { if (const auto Host = process_.lock()) Host->SetWfxBackgroundConsent(Allowed); }
    void Mount::Load()
    {
        auto Next = std::make_shared<Details>();
        const auto Ask = [&](const char* Action) {
            OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            return Query({{"action", Action}}, Context);
        };
        if (Has("FsLinksToLocalFiles") && Has("FsGetLocalName"))
            if (const auto Links = Ask("links"); Links.HasValue()) Next->local_ = Links.Value()["local"].toBool();
        if (Has("FsContentGetSupportedField") && Has("FsContentGetValue"))
            if (const auto Fields = Ask("fields"); Fields.HasValue())
                Next->fields_ = decodeFields(Fields.Value()["fields"].toArray(), name_, binary_, Next->queries_);
        if (Has("FsContentGetDefaultView"))
            if (const auto View = Ask("view"); View.HasValue()) Next->view_ = ViewProfile(View.Value(), name_, binary_, Next->fields_);
        Next->ready_ = true;
        std::lock_guard Lock(lock_);
        info_ = std::move(Next);
    }

    Mounts& Mounts::Shared() { static auto* Value = new Mounts; return *Value; }
    void Mounts::Register(const std::string& Key, const std::shared_ptr<plugins::PluginProcess>& Process, const QString& Binary, const QString& Manifest)
    {
        QSet<QString> Exports;
        if (const auto Probe = Process->Probe(); Probe.HasValue())
            for (const auto& Item : Probe.Value()["exports"].toArray()) Exports.insert(Item.toString());
        auto Name = QFileInfo(Binary).completeBaseName();
        if (Exports.contains("FsGetDefRootName")) {
            OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            const auto Reply = Process->DataCall(WireKind::MetadataQuery, {{"action", "root"}}, Context);
            // 이름은 위치 글자(이름:\폴더)에 들어간다. 구분 문자는 뺀다.
            const auto Text = Reply.HasValue() ? PlainText(Reply.Value()["name"].toString().remove(QRegularExpression("[:\\\\/<>]")), 64) : QString{};
            if (!Text.isEmpty()) Name = Text;
        }
        const auto Id = QString::fromStdString(Key);
        const auto Value = std::make_shared<Mount>(Id, Name, Binary, Manifest, std::move(Exports), Process);
        {
            std::lock_guard Lock(lock_);
            mounts_.removeIf([](const auto& Item) { return !Item.value()->Alive(); });
            mounts_.insert(Id, Value);
        }
        Pool()->start([this, Value] {
            Value->Load();
            QMetaObject::invokeMethod(this, [this, Id = Value->Key()] { emit Changed(Id); }, Qt::QueuedConnection);
        });
    }
    std::shared_ptr<Mount> Mounts::Find(const QString& Locator) const
    {
        if (!Locator.startsWith("wfx:")) return {};
        std::lock_guard Lock(lock_);
        return mounts_.value(Locator.section(':', 1, 1));
    }
    std::shared_ptr<Mount> Mounts::Find(const storage::Locator& At) const
    {
        return IsWfx(At) ? Find(QString::fromStdString(At.root_)) : nullptr;
    }
    QList<std::shared_ptr<Mount>> Mounts::OfBinary(const QString& Binary) const
    {
        std::lock_guard Lock(lock_);
        QList<std::shared_ptr<Mount>> Items;
        for (const auto& Value : mounts_)
            if (Value->Alive() && (Binary.isEmpty() || Value->Binary().compare(Binary, Qt::CaseInsensitive) == 0)) Items.append(Value);
        return Items;
    }

    bool IsWfx(const storage::Locator& At) { return At.kind_ == LocatorKind::Plugin && At.root_.starts_with("wfx:"); }
    QString RemotePath(const QString& Locator)
    {
        const auto Cut = Locator.startsWith("wfx:") ? Locator.indexOf(':', 4) : -1;
        return Cut < 0 ? QString{} : Locator.mid(Cut + 1);
    }
    QString Locator(const Mount& At, const QString& Path) { return "wfx:" + At.Key() + ':' + (Path.startsWith('\\') ? Path : '\\' + Path); }
    QString DisplayPath(const QString& Locator)
    {
        const auto At = Mounts::Shared().Find(Locator);
        return At ? At->Name() + ':' + RemotePath(Locator) : QString{};
    }
    QString Shown(const QString& Path)
    {
        const auto Text = DisplayPath(Path);
        return Text.isEmpty() ? Path : Text;
    }
    QString ParseDisplay(const Mount& At, const QString& Text)
    {
        const auto Native = QString(Text).replace('/', '\\');
        const auto Prefix = At.Name() + ":\\";
        if (!Native.startsWith(Prefix, Qt::CaseInsensitive) || Native.contains(QChar::Null)) return {};
        QStringList Parts;
        for (const auto& Part : Native.mid(Prefix.size()).split('\\', Qt::SkipEmptyParts)) {
            if (Part == "..") { if (!Parts.isEmpty()) Parts.removeLast(); }
            else if (Part != ".") Parts.append(Part);
        }
        return Locator(At, '\\' + Parts.join('\\'));
    }
    QString Target(const Mount& At, const QString& Text)
    {
        if (Text.isEmpty() || Text.size() > 32000 || std::any_of(Text.begin(), Text.end(), [](QChar Ch) { return Ch.category() == QChar::Other_Control; })) return {};
        const auto Native = QString(Text).replace('/', '\\');
        // 장치 이름(\\?\ · \\.\)은 폴더가 아니다.
        static const QRegularExpression Drive(R"(^[A-Za-z]:\\)"), Share(R"(^\\\\[^\\?.][^\\]*\\[^\\]+)");
        if (Drive.match(Native).hasMatch() || Share.match(Native).hasMatch()) {
            // '..'를 정리한 뒤에 공유 밖이나 장치(NUL · COM1)를 가리킬 수 있어 결과를 다시 본다.
            static const QRegularExpression Device(R"((^|\\)(CON|PRN|AUX|NUL|COM\d|LPT\d)(\.[^\\]*)?(\\|$))", QRegularExpression::CaseInsensitiveOption);
            const auto Clean = QDir::toNativeSeparators(QDir::cleanPath(Native));
            const bool Inside = Drive.match(Clean).hasMatch() ? !Clean.mid(2).contains(':') : Share.match(Clean).hasMatch() && !Clean.contains(':');
            return Inside && !Clean.contains("\\..") && !Device.match(Clean).hasMatch() ? Clean : QString{};
        }
        return Native.startsWith('\\') && !Native.startsWith("\\\\") ? ParseDisplay(At, At.Name() + ':' + Native) : QString{};
    }
    QString Explain(const Error& Failure)
    {
        const auto Code = QString::fromStdString(Failure.code_);
        if (Code == "deadline-exceeded") return QObject::tr("플러그인이 다른 작업을 하고 있거나 응답하지 않습니다. 잠시 뒤 다시 시도하세요.");
        if (Failure.category_ == ErrorCategory::Cancelled) return QObject::tr("요청을 취소했습니다.");
        if (Failure.category_ == ErrorCategory::Unsupported) return QObject::tr("이 플러그인은 이 동작을 지원하지 않습니다.");
        if (Code == "host-wfx-write-denied" || Code == "host-wfx-ui-denied")
            return QObject::tr("이 플러그인에 허용하지 않은 동작입니다. 설정의 플러그인 관리에서 권한을 확인하세요.");
        if (Code == "host-wfx-link") return QObject::tr("플러그인이 알려 준 위치가 올바르지 않습니다.");
        if (Code == "wfx-local-missing") return QObject::tr("원래 파일이 없거나 옮겨졌습니다.");
        if (Code == "wfx-connection-closed" || Code == "host-closed" || Code == "host-exited" || Code == "host-pipe-closed") return QObject::tr("플러그인이 끝났습니다. 탭을 다시 여세요.");
        if (Code == "host-wfx-execute-failed") return QObject::tr("플러그인이 요청을 처리하지 못했다고 알렸습니다.");
        return QObject::tr("플러그인이 요청을 처리하지 못했습니다. (%1)").arg(Code);
    }
    QString ToolTip(const QString& Text) { return Qt::mightBeRichText(Text) ? "<qt>" + Text.toHtmlEscaped() + "</qt>" : Text; }
    std::shared_ptr<IStorageProvider> LinkedReader(std::shared_ptr<IStorageProvider> Reader, const storage::Locator& At)
    {
        const auto Connection = Mounts::Shared().Find(At);
        if (!Reader || !Connection || !Connection->Info()->local_) return Reader;
        // 목록에서 본 항목인지는 플러그인에 묻고, 내용만 원래 파일에서 읽는다.
        class Linked final : public IStorageProvider
        {
        public:
            Linked(std::shared_ptr<IStorageProvider> Reader, std::shared_ptr<Mount> At) : reader_(std::move(Reader)), at_(std::move(At)) {}
            ProviderId Id() const override { return reader_->Id(); }
            ProviderCapabilities Capabilities() const override { return reader_->Capabilities(); }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override { return reader_->Supports(Request, Context); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(storage::Locator Where, OperationContext Context) override { return reader_->Enumerate(std::move(Where), Context); }
            Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) override { return reader_->Stat(std::move(Resource), Context); }
            Task<EntrySnapshot> Resolve(storage::Locator Where, OperationContext Context) override { return reader_->Resolve(std::move(Where), Context); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override
            {
                const auto Fresh = reader_->Stat(std::move(Resource), Context).get();
                if (!Fresh.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Fresh.Failure());
                const auto Local = at_->LocalPath(RemotePath(QString::fromStdString(Fresh.Value().locator_.root_)), Context);
                if (!Local.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Local.Failure());
                const auto Kind = Local.Value().startsWith("\\\\") ? LocatorKind::Smb : LocatorKind::Local;
                const auto Native = MakeNativeReadProvider(Kind);
                const auto File = Native->Resolve({Kind, Local.Value().toStdString()}, Context).get();
                return File.HasValue() ? Native->OpenRead(File.Value().id_, Context) : Ready<std::shared_ptr<IReadStream>>(File.Failure());
            }
        private:
            std::shared_ptr<IStorageProvider> reader_; std::shared_ptr<Mount> at_;
        };
        return std::make_shared<Linked>(std::move(Reader), Connection);
    }
    QString Connection(const QString& Path) { return Path.section('\\', 1, 1); }
    QString PlainText(QString Text, int Limit)
    {
        Text.removeIf([](QChar Ch) { return Ch.category() == QChar::Other_Control || Ch.category() == QChar::Other_Format; });
        Text = Text.trimmed();
        return Text.size() > Limit ? Text.left(Limit - 1) + QChar(0x2026) : Text;
    }
    QString PlainLabel(const QString& Text, int Limit) { return PlainText(Text, Limit).replace('&', "&&"); }

    std::optional<columns::ColumnProfile> ViewProfile(const QJsonObject& View, const QString& Name, const QString& Binary,
        const QVector<columns::FieldDefinition>& Fields)
    {
        // 규격의 줄바꿈은 역슬래시와 n 두 글자다. 실제 줄바꿈을 주는 플러그인도 받는다.
        const auto Lines = [&](const char* Key) { return View[Key].toString().replace("\\n", "\n").split('\n'); };
        const auto Bodies = Lines("body"), Headers = Lines("headers");
        QVector<double> Widths;
        for (const auto& Text : View["widths"].toString().split(',')) Widths.append(Text.trimmed().toDouble());
        const auto Seed = QUuid::createUuidV5(QUuid("5c0e6a34-0b0f-4f6e-9a0b-7d1b5f0e8c21"), bindingKey(Binary));
        auto Profile = columns::DefaultProfile();
        const auto Defaults = Profile.columns_;
        const auto Base = [&](const QString& Field) {
            for (const auto& Column : Defaults) if (Column.fieldId_ == Field) return Column;
            auto Column = Defaults.back(); Column.fieldId_ = Field; Column.format_ = {}; Column.alignment_ = Qt::AlignLeft; return Column;
        };
        Profile.id_ = Seed;
        Profile.title_ = QObject::tr("%1 플러그인").arg(Name);
        Profile.columns_ = {Base("file.name")};
        Profile.primaryNameId_ = Profile.columns_.front().id_;
        Profile.sorts_.removeIf([&](const auto& Sort) { return Sort.columnId_ != Profile.primaryNameId_; });
        // 앞의 두 너비는 이름과 확장자다. HC는 둘을 한 열로 보이고 남는 너비를 모두 준다.
        QVector<double> Shares{1}, Least{20};
        const QString Minutes = "yyyy-MM-dd HH:mm";
        static const QRegularExpression Pattern(R"(^\s*\[=([^.\]]+)\.([^\]]+)\]\s*$)");
        for (int At = 0; At < Bodies.size() && Profile.columns_.size() < 32; ++At) {
            const auto Match = Pattern.match(Bodies[At]);
            if (!Match.hasMatch()) continue;
            const auto Rest = Match.captured(2);
            QString Id;
            const bool Own = Match.captured(1) == "<fs>" || Match.captured(1).compare(Name, Qt::CaseInsensitive) == 0;
            if (Own) for (const auto& Field : Fields) {
                // 필드 이름에도 점이 들어갈 수 있으므로 전체 이름을 먼저 맞춰 본다.
                const auto Title = Field.title_.mid(Field.title_.indexOf(" / ") + 3);
                const auto Unit = Title.endsWith(']') ? Title.section(" [", -1).chopped(1) : QString{};
                const auto Bare = Unit.isEmpty() ? Title : Title.left(Title.lastIndexOf(" ["));
                if ((!Rest.compare(Bare, Qt::CaseInsensitive) && Id.isEmpty()) || (!Unit.isEmpty() && !Rest.compare(Bare + '.' + Unit, Qt::CaseInsensitive))) Id = Field.id_;
            }
            if (Id.isEmpty()) Id = standardField(Rest.section('.', 0, 0));
            if (Id.isEmpty()) continue;
            auto Column = Base(Id);
            Column.id_ = QUuid::createUuidV5(Seed, QString::number(At) + Id);
            Column.fieldId_ = Id;
            Column.template_.clear();
            Column.sortField_.clear();
            const auto Title = PlainText(Headers.value(At), 64);
            if (!Title.isEmpty()) Column.title_ = Title;
            else if (Own) Column.title_ = PlainText(Rest, 64);
            // 서버의 시각은 초까지 맞지 않는 일이 많다. 이름에 자리를 더 준다.
            if (Id == "file.modified" || Id == "file.created" || Id == "file.accessed") Column.format_.datePattern_ = Minutes;
            const auto Share = Widths.value(At + 2, 80);
            Column.alignment_ = Share < 0 ? Qt::AlignRight : Qt::AlignLeft;
            // 플러그인의 너비는 Total Commander의 작은 글자에 맞춘 값이다. HC 목록에서 값이 잘리지 않는 너비를 아래로 둔다.
            Least.append(Id == "file.size" ? 104 : Id == "file.remote.permissions" ? 120 : Column.format_.datePattern_ == Minutes ? 176 : 88);
            Shares.append(std::clamp(std::abs(Share), Least.back(), 600.0));
            Profile.columns_.append(Column);
        }
        if (Profile.columns_.size() < 2) return {};
        const auto Total = std::accumulate(Shares.begin(), Shares.end(), 0.0);
        for (int At = 0; At < Profile.columns_.size(); ++At) {
            auto& Width = Profile.columns_[At].widths_;
            if (At == 0) Width[0] = {hc::view::WidthUnit::Percent, hc::view::WidthMode::Flexible, 100, Least[At]};
            else Width[0] = {hc::view::WidthUnit::Pixels, hc::view::WidthMode::Flexible, Shares[At], Least[At]};
            Width[1] = Width[2] = {hc::view::WidthUnit::Percent, hc::view::WidthMode::Flexible, 100};
            Width[1].value_ = Width[2].value_ = At == 0 ? 100 : Shares[At] * 100 / (Total - Shares[0]);
        }
        return columns::Validate(Profile).isEmpty() ? std::optional(Profile) : std::nullopt;
    }

    columns::QueryEngine::Loader WithFields(columns::QueryEngine::Loader Next, bool Explicit)
    {
        return [Next = std::move(Next), Explicit](const QString& Path, const QString& Family, std::stop_token Stop) -> columns::FieldValues {
            if (!columns::IsWfxField(Family)) return Next(Path, Family, Stop);
            const auto At = Mounts::Shared().Find(Path);
            return {{Family, At ? At->Value(RemotePath(Path), Family, Stop, Explicit)
                : columns::CellValue::Missing(columns::ValueState::Unsupported, "wfx-connection-closed")}};
        };
    }
    QThreadPool* Pool()
    {
        static auto* Value = [] { auto* Workers = new QThreadPool; Workers->setMaxThreadCount(16); return Workers; }();
        return Value;
    }
}
