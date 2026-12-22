#include "stdafx.h"
#include "searchSettings.hpp"

/// 모듈
#include "querySyntax.hpp"

namespace hc::search
{
    namespace
    {
        Q_LOGGING_CATEGORY(SettingsLog, "hc.search.settings")

        bool validShape(const QJsonObject& Value, const QJsonObject& Defaults)
        {
            for (auto It = Defaults.begin(); It != Defaults.end(); ++It) {
                const auto V = Value[It.key()];
                if (V.type() != It.value().type()) return false;
                if (V.isObject() && !validShape(V.toObject(), It.value().toObject())) return false;
                if (V.isDouble() && V.toInt(-1) < 0) return false;
                if (V.isArray()) {
                    const auto A = V.toArray(), B = It.value().toArray();
                    if (A.size() != B.size()) return false;
                    for (qsizetype I = 0; I < A.size(); ++I)
                        if (A[I].type() != B[I].type() || (A[I].isDouble() && A[I].toInt() <= 0)) return false;
                }
            }
            return true;
        }

        bool validPages(const QJsonObject& Pages)
        {
            if (!validShape(Pages, defaults::search::Settings())) return false;
            const auto General = Pages["general"].toObject(), Search = Pages["search"].toObject();
            if (!General["resident"].toBool() && (General["logon"].toBool() || General["globalEnabled"].toBool())) return false;
            const auto List = Pages["list"].toObject(), Font = Pages["font"].toObject();
            if (Search["pageSize"].toInt() < 1 || Search["pageSize"].toInt() > 1000
                || (Search["options"].toInt() & ~index::SdkOptions)
                || (Pages["layout"].toObject()["lastOptions"].toInt() & ~index::QueryOptions)
                || !QStringList{"name","path","size","modified"}.contains(Search["sort"].toString())
                || !List["visible"].toArray().first().toBool() || List["lines"].toInt() < 1 || List["lines"].toInt() > 3
                || !QStringList{"compact","normal","spacious"}.contains(List["density"].toString())
                || !QStringList{"hc","screen","custom"}.contains(Font["list"].toObject()["mode"].toString())) return false;
            for (const auto Key : {"screen","mono","list","header","preview"}) {
                const auto F = Font[Key].toObject();
                if (F["family"].toString().trimmed().isEmpty() || F["pixels"].toInt() < 1) return false;
            }
            return true;
        }

        std::optional<Preferences> decode(const QByteArray& Bytes)
        {
            return Preferences::Parse(QJsonDocument::fromJson(Bytes).object());
        }

        bool writeFile(const QString& Path, const QByteArray& Bytes)
        {
            QSaveFile File(Path);
            return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit();
        }
    }

    QJsonObject Preferences::ToJson() const
    {
        QJsonArray Groups;
        for (const auto& G : facets_) {
            QJsonArray Options;
            for (const auto& O : G.options_)
                Options.append(QJsonObject{{"id", O.id_}, {"label", O.label_}, {"expression", O.expression_}, {"enabled", O.enabled_}});
            Groups.append(QJsonObject{{"id", G.id_}, {"title", G.title_}, {"key", G.key_}, {"chip", G.chip_},
                {"multi", G.multi_}, {"enabled", G.enabled_}, {"options", Options}});
        }
        return {{"schema", defaults::search::Schema}, {"pages", pages_}, {"history", history_.ToJson()}, {"facets", Groups}};
    }

    std::optional<Preferences> Preferences::Parse(const QJsonObject& Object)
    {
        Preferences P;
        P.pages_ = Object["pages"].toObject();
        if (Object["schema"].toInt() != defaults::search::Schema || !validPages(P.pages_)
            || !Object["facets"].isArray()) return {};
        P.history_.SetLimit(P.pages_["complete"].toObject()["historyLimit"].toInt());
        if (!P.history_.Load(Object["history"].toObject())) return {};
        P.facets_.clear();
        QSet<QString> Groups;
        for (const auto& Value : Object["facets"].toArray()) {
            const auto G = Value.toObject();
            FacetGroup Group{G["id"].toString(), G["title"].toString(), G["key"].toString(), G["chip"].toString(),
                G["multi"].toBool(), {}, G["enabled"].toBool()};
            const auto* Key = index::FindQueryKey(Group.key_);
            if (!Key || Key->key_ == index::QueryKey::Tag || Group.id_.isEmpty() || Group.title_.isEmpty()
                || Group.chip_.isEmpty() || Groups.contains(Group.id_) || !G["options"].isArray()
                || !G["multi"].isBool() || !G["enabled"].isBool()) return {};
            Groups.insert(Group.id_);
            QSet<QString> Ids;
            for (const auto& Entry : G["options"].toArray()) {
                const auto O = Entry.toObject();
                FacetOption Option{O["id"].toString(), O["label"].toString(), O["expression"].toString(), O["enabled"].toBool()};
                const auto Q = ParseQuery(Option.expression_);
                if (!Q.Valid() || Q.Media() || Q.content_ || Q.expression_.isEmpty() || Ids.contains(Option.id_)
                    || Option.id_.isEmpty() || Option.label_.isEmpty() || !O["enabled"].isBool()) return {};
                Ids.insert(Option.id_);
                Group.options_.append(Option);
            }
            P.facets_.append(Group);
        }
        return P;
    }

    QString SearchSettings::FileName(const QStringList& Arguments, const QString& ExecutableDir)
    {
        // HC ConfigPaths와 같은 해석. appSettings.hpp는 GUI와 제품 전역 설정을 함께 불러온다.
        QString Directory = ExecutableDir;
        bool Seen = false;
        for (qsizetype I = 1; I < Arguments.size(); ++I) {
            const auto& Arg = Arguments[I];
            if (Arg == "--") break;
            if (Arg != "--config-dir" && !Arg.startsWith("--config-dir=")) continue;
            if (Seen) return {};
            Seen = true;
            if (Arg == "--config-dir") {
                if (++I == Arguments.size() || Arguments[I].startsWith("--")) return {};
                Directory = Arguments[I];
            } else Directory = Arg.mid(13);
        }
        if (Directory.trimmed().isEmpty()) return {};
        return QDir::cleanPath(QDir(Directory).absoluteFilePath(defaults::search::ConfigFileName));
    }

    SearchSettings::LoadResult SearchSettings::Load(const QJsonObject& HcValues)
    {
        if (path_.isEmpty()) return LoadResult::Failed;
        QFile File(path_), Backup(path_ + ".last-good");
        Preferences Next;
        auto Result = LoadResult::FirstRun;
        if (File.exists()) {
            if (!File.open(QIODevice::ReadOnly)) return LoadResult::Failed;
            const auto Bytes = File.readAll();
            if (File.error() != QFile::NoError) return LoadResult::Failed;
            File.close();
            if (const auto Parsed = decode(Bytes)) {
                Next = *Parsed;
                Result = LoadResult::Loaded;
            } else {
                // 새 버전의 설정을 손상본으로 간주해 덮어쓰지 않는다.
                if (QJsonDocument::fromJson(Bytes).object()["schema"].toInt() > defaults::search::Schema)
                    return LoadResult::Failed;
                if (loaded_) Next = current_;
                else if (Backup.open(QIODevice::ReadOnly)) {
                    if (const auto Previous = decode(Backup.readAll())) Next = *Previous;
                }
                preserved_ = path_ + ".corrupt-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
                if (!QFile::copy(path_, preserved_) || !writeFile(path_, QJsonDocument(Next.ToJson()).toJson()))
                    return LoadResult::Failed;
                Result = LoadResult::Recovered;
            }
        } else {
            for (const auto Name : {"font", "search"}) {
                auto Page = Next.pages_[Name].toObject();
                const auto Source = HcValues[Name].toObject();
                const QStringList Fields = QString(Name) == "font" ? QStringList{"screen","mono","roles"} : QStringList{"delayMs","hideInaccessible"};
                for (const auto& Field : Fields) if (Source.contains(Field)) Page[Field] = Source[Field];
                Next.pages_[Name] = Page;
            }
            if (!validPages(Next.pages_)) Next.pages_ = defaults::search::Settings();
        }
        current_ = draft_ = Next;
        loaded_ = true;
        return Result;
    }

    bool SearchSettings::Apply()
    {
        if (!loaded_) return false;
        const auto Next = Preferences::Parse(draft_.ToJson());
        if (!Next || !QDir().mkpath(QFileInfo(path_).absolutePath())) return false;
        const auto Bytes = QJsonDocument(Next->ToJson()).toJson();
        if (!writeFile(path_, Bytes)) return false;
        current_ = draft_ = *Next;
        // 원본 커밋 뒤 복구 사본을 갱신한다. 사본 실패가 이미 적용된 원본을 되돌리지는 않는다.
        if (!writeFile(path_ + ".last-good", Bytes))
            qCWarning(SettingsLog, "HyperSearch 설정 복구 사본을 저장하지 못했습니다.");
        return true;
    }
}
