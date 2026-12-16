#include "stdafx.h"
#include "ruleRunner.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "ruleScope.hpp"
#include "UniqueLibs/meta/companionPlanner.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagEdits.hpp"
/// 공통 라이브러리
#include "commonLibs/scripting/luaRuntime.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDirListing>
#include <QElapsedTimer>
#include <QMimeDatabase>
#include <QScopeGuard>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcRule,"hc.rule")

namespace hc::rules
{
    using namespace script;
    using Value = ScriptValue;
    using Object = Value::Object;
    using Array = Value::Array;
    using ResultValue = Result<Value>;

    namespace
    {
        const Error Denied{ErrorCategory::AccessDenied,"rule-out-of-scope"};
        const Error Stale{ErrorCategory::StaleRevision,"rule-stale"};
        const Error Sequence{ErrorCategory::InvalidRequest,"rule-sequence"};
        const Error Limit{ErrorCategory::BudgetExceeded,"script-value-limit"};
        const Error Cancelled{ErrorCategory::Cancelled,"runtime-interrupted"};

        template<class T> const T* get(const Object& Args, const char* Name)
        {
            const auto It = Args.find(Name);
            return It==Args.end() ? nullptr : std::get_if<T>(&It->second.data_);
        }
        std::string text(const Object& Args, const char* Name)
        {
            const auto* V = get<std::string>(Args,Name);
            return V ? *V : std::string{};
        }
        QString string(const Object& Args, const char* Name) { return QString::fromStdString(text(Args,Name)); }
        bool below(const QString& Root,const QString& Path);
        QByteArray ruleHash(const Rule& Spec, qint64 Expires)
        {
            Scope Guard;
            const auto Source = Guard.Directory(Spec.source_), Destination = Guard.Directory(Spec.destination_);
            QJsonArray Roots,Routes;
            if (Spec.roots_.size()>64 || Spec.routes_.size()>64) return {};
            for (const auto& Root : Spec.Roots()) {
                const auto Id=Guard.Directory(Root);
                if (Id.isEmpty()) return {};
                for (const auto V : Roots) {
                    const auto Other=V.toArray().first().toString();
                    if (!Other.compare(Root,Qt::CaseInsensitive) || below(Other,Root) || below(Root,Other)) return {};
                }
                Roots.append(QJsonArray{Root,QString::fromLatin1(Id.toHex())});
            }
            for (const auto V : Spec.routes_) {
                auto Route=V.toObject();
                if (Route["enabled"].toBool()) {
                    const auto Id=Guard.Directory(Route["destination"].toString());
                    if (Id.isEmpty() || !QStringList{"skip","number","replace","recycleIdentical"}.contains(Route["conflict"].toString())) return {};
                    Route["id"]=QString::fromLatin1(Id.toHex());
                }
                Routes.append(Route);
            }
            if (Source.isEmpty() || Destination.isEmpty() || Spec.imported_ || Spec.version_<1 ||
                Spec.script_.size()>65536 || !QStringList{"skip","number","replace","recycleIdentical"}.contains(Spec.conflict_)) return {};
            return fingerprint({{"script",QString::fromLatin1(QCryptographicHash::hash(Spec.script_,QCryptographicHash::Sha256).toHex())},
                {"roots",Roots},{"routes",Routes},{"reportScope",Spec.reportScope_},{"definition",QString::fromLatin1(Spec.definition_.toHex())},{"version",Spec.version_},
                {"source",Spec.source_},{"sourceId",QString::fromLatin1(Source.toHex())},
                {"destination",Spec.destination_},{"destinationId",QString::fromLatin1(Destination.toHex())},
                {"actions",QJsonArray::fromStringList(Spec.actions_)},{"conflict",Spec.conflict_},
                {"companions",Spec.companions_},{"expires",Expires}});
        }
        QString verify(const Rule& Spec, const Approval& Ticket)
        {
            if (Ticket.expires_<=QDateTime::currentSecsSinceEpoch()) return "rule-expired";
            if (Ticket.hash_.isEmpty() || Ticket.hash_!=ruleHash(Spec,Ticket.expires_)) return "rule-approval";
            return {};
        }
        QJsonArray values(const tag::Values& Input)
        {
            QJsonArray Out;
            for (const auto& V : Input) Out.append(meta::ValueJson(V));
            return Out;
        }
        bool below(const QString& Root, const QString& Path)
        {
            const auto Tail = QDir(Root).relativeFilePath(Path);
            return relative(Tail) && QDir(Root).filePath(Tail)==Path;
        }
        Value scalar(const meta::TagValue& V)
        {
            if (auto* N=std::get_if<qint64>(&V.value_)) return std::int64_t(*N);
            if (auto* D=std::get_if<double>(&V.value_)) return *D;
            return tag::DisplayValue(V).toStdString();
        }
        Object fileInfo(const meta::FileKey& Key)
        {
            const QFileInfo Info(Key.path_);
            return {{"name",Info.fileName().toStdString()},{"ext",Info.suffix().toStdString()},
                {"size",std::int64_t(Key.rev_.size_)}};
        }
        Value convert(const meta::ReadResult& Read, const meta::FileKey& Key, bool Raw)
        {
            Object Tag, Photo, Video;
            Array Keys;
            for (auto It=Read.fields_.cbegin(); It!=Read.fields_.cend(); ++It) {
                if (It.key().startsWith("tag.raw.")!=Raw || It.value().isEmpty()) continue;
                Array List;
                for (const auto& V : It.value()) List.push_back(scalar(V));
                if (Raw) {
                    Keys.emplace_back(Object{{"key",It.key().toStdString()},{"values",std::move(List)}});
                    continue;
                }
                auto Name = It.key();
                if (Name.startsWith("tag.")) Name.remove(0,4);
                auto& Group = Name.startsWith("photo.") ? Photo : Name.startsWith("video.") ? Video : Tag;
                if (&Group!=&Tag) Name.remove(0,6);
                const auto* Field = tag::Definition(It.key());
                Group[Name.toStdString()] = List.size()==1 && (!Field || !Field->multiple_) ? List.front() : Value(std::move(List));
            }
            if (Raw) return Keys;
            const auto Kind = QMimeDatabase().mimeTypeForFile(Key.path_,QMimeDatabase::MatchExtension).name().section('/',0,0);
            return Object{{"kind",Kind.toStdString()},{"tag",std::move(Tag)},{"photo",std::move(Photo)},
                {"video",std::move(Video)},{"file",fileInfo(Key)},{"error",Read.errorCode_.toStdString()}};
        }

        struct Walk
        {
            QDirListing listing_;
            QDirListing::const_iterator next_;
            std::int64_t seq_ = 0;
            Walk(const QString& Root, bool Recursive)
                : listing_(Root,QDirListing::IteratorFlag::FilesOnly |
                    (Recursive ? QDirListing::IteratorFlag::Recursive : QDirListing::IteratorFlag{})), next_(listing_.begin()) {}
        };
        struct Scan {
            QStringList remaining_;
            std::unique_ptr<Walk> current_;
            bool recursive_;
            std::int64_t seq_=0;
            Scan(QStringList Roots,bool Recursive) : remaining_(std::move(Roots)),recursive_(Recursive) {}
            bool available() {
                while (!current_ || current_->next_==current_->listing_.end()) {
                    if (remaining_.isEmpty()) return false;
                    current_=std::make_unique<Walk>(remaining_.takeFirst(),recursive_);
                }
                return true;
            }
            QString take() {
                const auto Path=(*current_->next_).filePath();
                ++current_->next_;
                return Path;
            }
        };
        struct Cursor { Array ids_; size_t index_ = 0; };
    }

    QString Rule::SourceFor(const QString& Path) const
    {
        for (const auto& Root : Roots()) if (below(Root,Path)) return Root;
        return {};
    }
    QString Rule::Destination(int Index) const
    {
        return Index>0 && Index<=routes_.size() ? routes_[Index-1].toObject()["destination"].toString() : destination_;
    }
    QString Rule::Conflict(int Index) const
    {
        return Index>0 && Index<=routes_.size() ? routes_[Index-1].toObject()["conflict"].toString() : conflict_;
    }

    Result<Approval> Approve(Rule& Spec, qint64 Expires)
    {
        Spec.imported_ = false;
        Spec.source_ = QDir::fromNativeSeparators(Spec.source_);
        Spec.destination_ = QDir::fromNativeSeparators(Spec.destination_);
        const auto Hash = ruleHash(Spec,Expires);
        if (Hash.isEmpty() || Expires<=QDateTime::currentSecsSinceEpoch()) return Denied;
        return Approval{Hash,Expires};
    }

    QByteArray Plan::digest() const
    {
        return fingerprint({{"run",run_},{"approval",QString::fromLatin1(approval_.hash_.toHex())},{"rows",QString::fromLatin1(rowDigest().toHex())}});
    }

    bool Plan::SameRows(const Plan& Other) const { return rowDigest()==Other.rowDigest(); }

    QByteArray Plan::rowDigest() const
    {
        QJsonArray Rows;
        for (const auto& I : items_) {
            QJsonArray Changes;
            for (const auto& C : I.changes_)
                Changes.append(QJsonArray{C.key_,int(C.type_),values(C.before_),values(C.values_)});
            Rows.append(QJsonArray{I.action_,I.target_,I.note_,meta::FileJson(I.source_),
                I.existing_ ? meta::FileJson(*I.existing_) : QJsonObject{},Changes,I.group_,I.companion_,I.rule_,I.outside_,I.numbered_,
                QString::fromLatin1(I.parent_.toHex())});
        }
        return fingerprint({{"rows",Rows}});
    }

    QString Plan::Check() const
    {
        if (seal_.isEmpty() || seal_!=digest()) return "rule-unsealed";
        return verify(rule_,approval_);
    }

    bool Plan::Current(const Item& Entry) const
    {
        if (!verify(rule_,approval_).isEmpty()) return false;
        Scope Guard;
        if (Entry.action_=="note") return true;
        if (rule_.SourceFor(Entry.source_.path_).isEmpty() || !Guard.Matches(Entry.source_)) return false;
        if (Entry.target_.isEmpty()) return true;
        std::optional<meta::FileKey> Now;
        QByteArray Chain;
        return below(rule_.Destination(Entry.rule_),Entry.target_) && Guard.Inspect(Entry.target_,Now,&Chain) &&
            Chain.startsWith(Entry.parent_) && Now==Entry.existing_;
    }

    class Session
    {
    public:
        Session(Rule Spec, Approval Ticket, Options Run)
            : options_(std::move(Run))
        {
            plan_.rule_ = std::move(Spec);
            plan_.approval_ = std::move(Ticket);
            plan_.run_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
            root_ = handles_.Insert(HandleKind::Root,plan_.rule_.source_).Value();
        }

        ResultValue Call(std::string_view Method, const Object& Args)
        {
            if (options_.stop_.stop_requested()) return Cancelled;
            if (Method=="log") {
                if (options_.output_) options_.output_(string(Args,"text").left(4096));
                return Value(true);
            }
            if (Method=="path.sanitize") {
                auto Name = string(Args,"text").trimmed().left(240);
                Name.replace(QRegularExpression(R"([\x00-\x1F<>:"/\\|?*])"),"_");
                while (Name.endsWith('.') || Name.endsWith(' ')) Name.chop(1);
                if (!relative(Name)) Name.prepend('_');
                return Value(Name.toStdString());
            }
            const auto Issue = verify(plan_.rule_,plan_.approval_);
            if (!Issue.isEmpty()) return Error{ErrorCategory::AccessDenied,Issue.toStdString()};
            if (Method.starts_with("plan.")) return plan(Method,Args);
            if (Method.starts_with("fs.walk.")) return walk(Method,Args);
            if (Method=="meta.readMany") return many(Args);
            auto F = handles_.Resolve<meta::FileKey>(text(Args,"handle"),HandleKind::Item);
            if (!F.HasValue()) return F.Failure();
            const auto& Key = *F.Value();
            Scope Guard;
            if (!Guard.Matches(Key)) return Stale;
            if (Method=="fs.companions") {
                Array Out;
                auto Options = plan_.rule_.companions_;
                Options["copy"] = true;
                const auto Scan = meta::CompanionPlanner::Plan({{Key.path_,{}}},operations::FileOperation::Copy,Options);
                for (const auto& G : Scan.groups_) for (const auto& M : G.members_) {
                    auto File = item(M.path_);
                    if (!File.HasValue()) return File.Failure();
                    Out.push_back(File.Value());
                }
                return Value(std::move(Out));
            }
            if (Method=="wdx.get" && options_.wdx_)
                return options_.wdx_(Key.path_,string(Args,"name"),string(Args,"field"));
            if (Method=="meta.read" || Method=="meta.raw") {
                const auto Reply = read({Key}).front();
                if (!Guard.Matches(Key)) return Stale;
                return convert(Reply.result_,Key,Method=="meta.raw");
            }
            return Denied;
        }

        Result<Plan> Run();
    private:
        Options options_;
        Plan plan_;
        HandleTable handles_{100000};
        std::string root_, run_;
        std::int64_t sequence_ = 0;
        std::shared_ptr<meta::Service> service_;
        qint64 hits_ = 0, bytes_ = 0;
        Error failure_;
        bool policyOutside_=false;
        ResultValue plan(std::string_view Method, const Object& Args);
        ResultValue append(const Object& Row);
        ResultValue walk(std::string_view Method, const Object& Args);
        ResultValue item(const QString& Path);
        ResultValue many(const Object& Args);
        QList<meta::Reply> read(const QList<meta::FileKey>& Keys);
        bool prefetchTree();
        bool reserve();
    };

    ResultValue Session::item(const QString& Path)
    {
        std::optional<meta::FileKey> Key;
        if (plan_.rule_.SourceFor(Path).isEmpty() || !Scope{}.Inspect(Path,Key)) return Denied;
        const auto Id = handles_.Insert(HandleKind::Item,*Key);
        if (!Id.HasValue()) return Id.Failure();
        auto Out = fileInfo(*Key);
        Out["handle"] = Id.Value();
        Out["relative"] = QDir(plan_.rule_.SourceFor(Path)).relativeFilePath(Path).toStdString();
        return Value(std::move(Out));
    }

    ResultValue Session::walk(std::string_view Method, const Object& Args)
    {
        if (Method=="fs.walk.open") {
            const auto Root = handles_.Resolve<QString>(root_,HandleKind::Root);
            const auto Name = string(Args,"root");
            if (!Root.HasValue() || (Name!="source" && Name!=*Root.Value())) return Denied;
            const auto* Opt = get<Object>(Args,"opt");
            const auto* Recursive = Opt ? get<bool>(*Opt,"recurse") : nullptr;
            auto Id = handles_.Insert(HandleKind::Walk,std::make_shared<Scan>(plan_.rule_.Roots(),Recursive && *Recursive));
            if (!Id.HasValue()) return Id.Failure();
            return Value(Id.Value());
        }
        const auto Id = text(Args,"cursor");
        const auto It = handles_.Resolve<std::shared_ptr<Scan>>(Id,HandleKind::Walk);
        if (!It.HasValue()) return It.Failure();
        auto& State = **It.Value();
        const auto* Seq = get<std::int64_t>(Args,"seq");
        if (!Seq || *Seq!=State.seq_+1) return Sequence;
        ++State.seq_;
        Array Rows;
        while (State.available() && Rows.size()<64) {
            if (options_.stop_.stop_requested()) return Cancelled;
            auto Row = item(State.take());

            if (!Row.HasValue()) return Row.Failure();
            Rows.emplace_back(std::move(Row.Value()));
        }
        Object Reply{{"items",std::move(Rows)}};
        if (State.available()) Reply["next"] = Id;
        else handles_.Release(Id);
        return Value(std::move(Reply));
    }

    QList<meta::Reply> Session::read(const QList<meta::FileKey>& Keys)
    {
        if (!service_) {
            if (options_.memoryOnly_) service_ = std::make_shared<meta::Service>(QString{},meta::ServiceOptions{.memoryOnly_=true});
            else service_ = meta::Service::Shared(options_.config_);
        }
        QList<meta::Request> Files;
        for (const auto& K : Keys) Files.append({.path_=K.path_,.revision_=K.rev_});
        QList<meta::Reply> Out;
        for (const auto& Ticket : service_->RequestBatch(Files,{.raw_=true},options_.stop_)) {
            Out.append(Ticket.get());
            hits_ += Out.last().cached_;
            plan_.reads_+=!Out.last().cached_;
        }
        return Out;
    }

    ResultValue Session::many(const Object& Args)
    {
        const auto* Ids = get<Array>(Args,"items");
        if (!Ids || Ids->empty()) return Sequence;
        size_t Index = 0;
        if (const auto Id = text(Args,"cursor"); !Id.empty()) {
            auto Next = handles_.Resolve<Cursor>(Id,HandleKind::Cursor);
            if (!Next.HasValue() || Next.Value()->ids_!=*Ids) return Sequence;
            Index = Next.Value()->index_;
            handles_.Release(Id);
        }
        QList<meta::FileKey> Keys;
        Scope Guard;
        for (size_t I=Index; I<Ids->size() && Keys.size()<meta::limits::Files; ++I) {
            const auto* Id = std::get_if<std::string>(&Ids->at(I).data_);
            if (!Id) return Denied;
            const auto File = handles_.Resolve<meta::FileKey>(*Id,HandleKind::Item);
            if (!File.HasValue() || !Guard.Matches(*File.Value())) return Stale;
            Keys.append(*File.Value());
        }
        Object Page{{"items",Array{}}};
        auto& Items = std::get<Array>(Page.at("items").data_);
        const auto Replies = read(Keys);
        for (int I=0; I<Replies.size(); ++I) {
            if (!Scope{}.Matches(Keys[I])) return Stale;
            Items.emplace_back(convert(Replies[I].result_,Keys[I],false));
            Page["next"] = std::string(100,'x');
            if (!Validate(Page).HasValue()) {
                Items.pop_back();
                if (Items.empty()) return Limit;
                break;
            }
            ++Index;
        }
        if (Index<Ids->size()) {
            const auto Token = handles_.Insert(HandleKind::Cursor,Cursor{*Ids,Index});
            if (!Token.HasValue()) return Token.Failure();
            Page["next"] = Token.Value();
        } else Page.erase("next");
        return Value(std::move(Page));
    }

    bool Session::prefetchTree()
    {
        Scan State(plan_.rule_.Roots(),true);
        int Count = 0;
        while (State.available()) {
            Scope Guard;
            QList<meta::FileKey> Keys;
            while (State.available() && Keys.size()<meta::limits::Files) {
                if (options_.stop_.stop_requested()) return false;
                std::optional<meta::FileKey> Key;
                const auto Path = State.take();
                if (plan_.rule_.SourceFor(Path).isEmpty() || !Guard.Inspect(Path,Key)) return false;
                Keys.append(*Key);

            }
            read(Keys);
            Count += int(Keys.size());
            if (options_.progress_) options_.progress_(Count);
        }
        return !options_.stop_.stop_requested();
    }

    // Resolve names once for the preview. A competitor creating one of the
    // sealed names later invalidates only that group, never the overwrite policy.
    bool Session::reserve()
    {
        meta::CompanionPlan Groups;
        for (int I=0; I<plan_.items_.size(); ++I) {
            const auto& Row = plan_.items_[I];
            if (Row.target_.isEmpty() || plan_.rule_.Conflict(Row.rule_)!="number") continue;
            if (!Row.companion_) {
                auto& Group = Groups.groups_.emplaceBack();
                Group.primary_ = {Row.source_.path_,Row.target_,false,I};
            } else {
                auto& G = Groups.groups_.last();
                const auto& Main = G.primary_.target_;
                const bool Appended = Row.target_.startsWith(Main+'.');
                const auto Cut = Appended ? Main.size() : Main.lastIndexOf('.');
                if (Cut<0 || !Row.target_.startsWith(Main.left(Cut))) return false;
                G.members_.append({Row.source_.path_,Row.target_,Row.target_.mid(Cut),Appended});
            }
        }
        if (!meta::CompanionPlanner::Reserve(Groups,meta::CompanionConflict::Number,false)) return false;
        for (const auto& Group : Groups.groups_) {
            int I = Group.primary_.index_;
            const auto Set = [&](const QString& Path) {
                auto& Item = plan_.items_[I++];
                if (Item.target_==Path) return !Item.existing_;
                Item.numbered_=true;
                Item.target_ = Path;
                return below(plan_.rule_.Destination(Item.rule_),Path) && Scope{}.Inspect(Path,Item.existing_,&Item.parent_) && !Item.existing_;
            };
            if (!Set(Group.primary_.target_)) return false;
            for (const auto& M : Group.members_) if (!Set(M.target_)) return false;
        }
        return true;
    }

    ResultValue Session::plan(std::string_view Method, const Object& Args)
    {
        if (!plan_.seal_.isEmpty()) return Sequence;
        if (Method=="plan.new") {
            if (!run_.empty()) return Sequence;
            if (Args.contains("conflict") && string(Args,"conflict")!=plan_.rule_.conflict_) {
                if (!plan_.rule_.reportScope_) return Denied;
                policyOutside_=true;
            }
            const auto Token = handles_.Insert(HandleKind::Plan,plan_.run_);
            if (!Token.HasValue()) return Token.Failure();
            run_ = Token.Value();
            return Value(run_);
        }
        if (!handles_.Resolve<QString>(text(Args,"run"),HandleKind::Plan).HasValue()) return Sequence;
        const auto* Seq = get<std::int64_t>(Args,"seq");
        if (!Seq) return Sequence;
        if (Method=="plan.commit") {
            if (*Seq!=sequence_) return Sequence;
            // Recursive walks also yield companion files. Keep the attached row,
            // including its revision check, instead of counting it as unchanged too.
            if (!plan_.rule_.companions_.isEmpty()) {
                QSet<QString> Attached;
                for (const auto& E : std::as_const(plan_.items_))
                    if (E.companion_) Attached.insert(E.source_.path_);
                if (!Attached.isEmpty()) {
                    plan_.items_.removeIf([&](const Item& E) {
                        return E.action_=="skip" && E.note_=="unchanged" && Attached.contains(E.source_.path_);
                    });
                    int Group=0;
                    for (int I=0; I<plan_.items_.size(); ++I) {
                        auto& E=plan_.items_[I];
                        if (!E.companion_) Group=I;
                        E.group_=Group;
                    }
                }
            }
            if ((plan_.rule_.conflict_=="number" || !plan_.rule_.routes_.isEmpty()) && !reserve()) return Stale;
            plan_.seal_ = plan_.digest();
            return Value(run_);
        }
        const auto* Rows = get<Array>(Args,"items");
        if (*Seq!=sequence_+1 || !Rows || Rows->empty()) return Sequence;
        for (const auto& V : *Rows) {
            if (options_.stop_.stop_requested()) return Cancelled;
            const auto* Row = std::get_if<Object>(&V.data_);
            if (!Row) return Denied;
            const auto Added = append(*Row);
            if (!Added.HasValue()) return Added.Failure();
        }
        ++sequence_;
        return Value(true);
    }

    ResultValue Session::append(const Object& Row)
    {
        Item Entry;
        if (const auto* Number=get<std::int64_t>(Row,"rule");Number && *Number>0 && *Number<=64) Entry.rule_=int(*Number);
        Entry.group_ = int(plan_.items_.size());
        Entry.action_ = string(Row,"action");
        const auto& Spec = plan_.rule_;
        const auto* Opt = get<Object>(Row,"opt");
        const auto Destination=Spec.Destination(Entry.rule_);
        const bool WrongPolicy=policyOutside_ || (Row.contains("opt") && (!Opt || (!Opt->empty() &&
            (Opt->size()!=1 || string(*Opt,"conflict")!=Spec.Conflict(Entry.rule_)))));
        if (WrongPolicy && !Spec.reportScope_) return Denied;
        if (Entry.action_!="note") {
            const auto F = handles_.Resolve<meta::FileKey>(text(Row,"handle"),HandleKind::Item);
            if (!F.HasValue()) return F.Failure();
            Entry.source_ = *F.Value();
        }
        if (Entry.action_=="note" || Entry.action_=="skip") {
            Entry.note_ = string(Row,"value").left(4096);
            bytes_ += Entry.note_.size()*2;
            plan_.items_.append(Entry);
        } else if ((Spec.reportScope_ && (Entry.action_=="move" || Entry.action_=="copy" || Entry.action_=="rename") &&
                    !relative(QDir::fromNativeSeparators(string(Row,"value")))) ||
                   WrongPolicy || !Spec.actions_.contains(Entry.action_) || (!Spec.routes_.isEmpty() &&
            (Entry.rule_<1 || Entry.rule_>Spec.routes_.size() || !Spec.routes_[Entry.rule_-1].toObject()["enabled"].toBool() ||
             Spec.routes_[Entry.rule_-1].toObject()["action"].toString()!=Entry.action_))) {
            if (!Spec.reportScope_) return Denied;
            Entry.outside_=true;
            Entry.note_="rule-scope";
            plan_.items_.append(Entry);
        }
        else if (Entry.action_=="setTags") {
            const auto* Tags = get<Object>(Row,"value");
            Scope Guard;
            if (!Tags || Tags->empty() || !Guard.Matches(Entry.source_)) return Denied;
            const auto Before = read({Entry.source_}).first().result_;
            if (Before.state_!=meta::ReadState::Hit || !Guard.Matches(Entry.source_)) return Stale;
            for (const auto& [Key,V] : *Tags) {
                auto Name = QString::fromStdString(Key);
                if (!Name.startsWith("tag.")) Name.prepend("tag.");
                const auto* Field = tag::Definition(Name);
                if (!Field || Field->technical_ || Field->type_==meta::Type::Binary || Name.startsWith("tag.raw.")) return Denied;
                meta::Change Change{Name,Field->type_,Before.fields_.value(Name)};
                const auto* List = std::get_if<Array>(&V.data_);
                if (const auto* Empty = std::get_if<Object>(&V.data_); !Empty || !Empty->empty()) {
                    for (const auto& Part : List ? *List : Array{V}) {
                        if (auto* Str=std::get_if<std::string>(&Part.data_)) {
                            const auto S = QString::fromStdString(*Str);
                            if (Field->type_==meta::Type::DateTime) Change.values_.append({QDateTime::fromString(S,Qt::ISODateWithMs)});
                            else Change.values_.append({S});
                        } else if (auto* N=std::get_if<std::int64_t>(&Part.data_)) Change.values_.append({qint64(*N)});
                        else if (auto* D=std::get_if<double>(&Part.data_)) Change.values_.append({*D});
                        else return Denied;
                    }
                }
                if (!tag::ValidValues(Name,Change.values_) || !tag::ValidValues(Name,Change.before_)) return Denied;
                if (Change.before_!=Change.values_) Entry.changes_.append(Change);
                bytes_ += QJsonDocument(QJsonArray{values(Change.before_),values(Change.values_)}).toJson(QJsonDocument::Compact).size();
            }
            if (!Entry.changes_.isEmpty()) plan_.items_.append(Entry);
        } else {
            using operations::FileOperation;
            if (Entry.action_!="move" && Entry.action_!="copy" && Entry.action_!="rename") return Denied;
            const auto Op = Entry.action_=="copy" ? FileOperation::Copy : Entry.action_=="rename" ? FileOperation::Rename : FileOperation::Move;
            const auto Path = QDir::fromNativeSeparators(string(Row,"value"));
            if (!relative(Path)) return Denied;
            Entry.target_ = QDir(Destination).filePath(Path);
            if (Op==FileOperation::Rename && QFileInfo(Entry.target_).absolutePath()!=QFileInfo(Entry.source_.path_).absolutePath()) return Denied;
            Scope Guard;
            if (!Guard.Matches(Entry.source_) || Entry.source_.path_.compare(Entry.target_,Qt::CaseInsensitive)==0 ||
                !Guard.Inspect(Entry.target_,Entry.existing_,&Entry.parent_)) return Denied;
            plan_.items_.append(Entry);
            bytes_ += 2*Entry.target_.size()+Entry.parent_.size();
            if (!Spec.companions_.isEmpty()) {
                const auto Scan = meta::CompanionPlanner::Plan({{Entry.source_.path_,Entry.target_}},Op,Spec.companions_);
                if (!Scan.warnings_.isEmpty()) return Denied;
                for (const auto& G : Scan.groups_) for (const auto& M : G.members_) {
                    Item Extra = Entry;
                    std::optional<meta::FileKey> Key;
                    if (Spec.SourceFor(M.path_).isEmpty() || !below(Destination,M.target_) ||
                        !Guard.Inspect(M.path_,Key) || !Guard.Inspect(M.target_,Extra.existing_,&Extra.parent_)) return Denied;
                    Extra.source_ = *Key;
                    Extra.target_ = M.target_;
                    Extra.companion_ = true;
                    plan_.items_.append(Extra);
                    bytes_ += 2*(M.path_.size()+M.target_.size())+Extra.parent_.size();
                }
            }
        }
        bytes_ += 512+2*Entry.source_.path_.size();
        if (bytes_>64*1024*1024 || plan_.items_.size()>100000) return Limit;
        return Value(true);
    }

    Result<Plan> Session::Run()
    {
        QElapsedTimer Clock;
        Clock.start();
        const auto Id = plan_.run_;
        bool Failed = true;
        const auto Log = qScopeGuard([&] {
            qCInfo(lcRule) << Id << "ms" << Clock.elapsed() << "hits" << hits_ << "error" << Failed;
        });
        const auto Issue = verify(plan_.rule_,plan_.approval_);
        if (!Issue.isEmpty()) return Error{ErrorCategory::AccessDenied,Issue.toStdString()};
        if (options_.stop_.stop_requested()) return Cancelled;
        if (options_.prefetch_ && !prefetchTree()) return options_.stop_.stop_requested() ? Cancelled : Denied;

        auto Api = std::make_shared<CommandScriptApi>(automation::Host{},std::set<std::string>{},ScriptMode::Rule,
            [this](std::string_view Method,const Object& Args) {
                auto Reply = Call(Method,Args);
                if (!Reply.HasValue()) failure_ = Reply.Failure();
                return Reply;
            });
        auto Runtime = MakeLuaRuntime();
        const auto Loaded = Runtime->Load(Api,Profile(ScriptMode::Rule));
        if (!Loaded.HasValue()) return Loaded.Failure();
        std::stop_callback Interrupt(options_.stop_,[&] { Runtime->RequestInterrupt(); });
        auto Result = Runtime->Evaluate(plan_.rule_.script_.toStdString());
        Runtime->Unload();
        handles_.Close();
        if (options_.stop_.stop_requested()) return Cancelled;
        if (!failure_.code_.empty()) return failure_;
        if (!Result.HasValue()) return Result.Failure();
        const auto ErrorCode = plan_.Check();
        if (!ErrorCode.isEmpty()) return Error{ErrorCategory::InvalidRequest,ErrorCode.toStdString()};
        plan_.hits_=hits_;
        Failed = false;
        return std::move(plan_);
    }

    Result<Plan> Simulate(const Rule& Spec, const Approval& Ticket, Options Run)
    {
        return Session(Spec,Ticket,std::move(Run)).Run();
    }

    RuleCall ManualReads(const QString& Root, Options Run)
    {
        Rule Spec{Root,Root};
        auto Ticket = Approve(Spec,QDateTime::currentSecsSinceEpoch()+30);
        auto State = std::make_shared<Session>(Spec,Ticket.HasValue() ? Ticket.Value() : Approval{},std::move(Run));
        return [State](std::string_view Method,const Object& Args) -> ResultValue {
            if (!RuleMethod(Method,ScriptMode::Manual)) return Denied;
            return State->Call(Method,Args);
        };
    }
}
