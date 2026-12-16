#pragma once
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>

namespace hc::index
{
    class IndexConfig
    {
    public:
        // 이름 색인 데이터 폴더 안에서 본문 위치·제외 설정과 독립적인 세대를 유지한다.
        static QJsonObject Properties(const QString& Data)
        {
            return {{"location", Data}};
        }

        explicit IndexConfig(QString File) : path_(std::move(File)) {}
        bool Load()
        {
            QFile File(path_);
            if (!File.exists()) { value_ = DefaultIndexerConfig(); return true; }
            return File.open(QIODevice::ReadOnly) && File.size() <= 131072 && parse(File.readAll(), value_);
        }
        bool Save(const QByteArray& Bytes)
        {
            QJsonObject Next;
            if (!parse(Bytes, Next)) return false;
            if (Next == value_) return true;
            QSaveFile File(path_);
            const auto Json = QJsonDocument(Next).toJson();
            if (!File.open(QIODevice::WriteOnly) || File.write(Json) != Json.size() || !File.commit()) return false;
            value_ = Next;
            return true;
        }
        QString ApplyEdits(const QJsonObject& Before, const QJsonObject& Draft, bool UseRunningServiceConfig = false)
        {
            QJsonObject Base, Next;
            if (!parse(QJsonDocument(Before).toJson(), Base) || !parse(QJsonDocument(Draft).toJson(), Next)) return "invalid";
            QLockFile Lock(path_ + ".settings.lock");
            if (!Lock.tryLock(3000)) return Lock.error() == QLockFile::PermissionError ? "write" : "locked";
            IndexConfig Disk(path_);
            if (UseRunningServiceConfig) Disk.value_ = value_;
            else if (!Disk.Load()) return "read";
            QStringList Conflicts;
            const auto Merged = settings::UnifiedConfig::Changed(Base, Next, Disk.Value(), &Conflicts);
            if (!Conflicts.isEmpty()) return "conflict:" + Conflicts.join(", ");
            if (!Disk.Save(QJsonDocument(Merged).toJson())) return "write";
            value_ = Disk.Value();
            return {};
        }
        const QJsonObject& Value() const { return value_; }
        const QString& Path() const { return path_; }

    private:
        static bool valid(const QJsonObject& Values, const QJsonObject& Defaults)
        {
            for (auto It = Values.begin(); It != Values.end(); ++It) {
                const auto Expected = Defaults.value(It.key());
                const auto V = It.value();
                if (Expected.type() != V.type()) return false;
                if (V.isObject() && !valid(V.toObject(), Expected.toObject())) return false;
                if (V.isArray()) {
                    const auto Items = V.toArray();
                    if (Items.size() > 256) return false;
                    for (const auto& Item : Items)
                        if (!Item.isString() || Item.toString().isEmpty() || Item.toString().size() > 32767 || Item.toString().contains(QChar::Null)) return false;
                }
                if (V.isDouble() && (V.toInteger(-1) < 0 || V.toDouble() != double(V.toInteger()))) return false;
            }
            return true;
        }
        static QJsonObject merge(QJsonObject Base, const QJsonObject& Edits)
        {
            for (auto It = Edits.begin(); It != Edits.end(); ++It)
                Base.insert(It.key(), It.value().isObject() ? QJsonValue(merge(Base.value(It.key()).toObject(), It.value().toObject())) : It.value());
            return Base;
        }
        static bool parse(const QByteArray& Bytes, QJsonObject& Out)
        {
            const auto Doc = QJsonDocument::fromJson(Bytes);
            const auto Defaults = DefaultIndexerConfig();
            if (Bytes.size() > 131072 || !Doc.isObject() || Doc.object().value("schema").toInt() != 1 || !valid(Doc.object(), Defaults)) return false;
            const auto Next = merge(Defaults, Doc.object());
            static const QRegularExpression InstanceName(QStringLiteral("\\A[A-Za-z0-9_.-]{0,64}\\z"));
            if (!InstanceName.match(Next["compatibility"].toObject()["instance"].toString()).hasMatch()) return false;
            const auto Level = Next["log"].toObject()["level"].toString();
            if (Level != "normal" && Level != "error" && Level != "off") return false;
            const auto Priority = Next["initialPriority"].toString();
            if (Priority != "normal" && Priority != "low") return false;
            const auto Tracking = Next["tracking"].toObject();
            const int Active = Tracking["refsActiveMs"].toInt(), Idle = Tracking["refsIdleMs"].toInt();
            const int Threshold = Next["merge"].toObject()["deltaEntries"].toInt();
            const int DisplacedPercent = Next["merge"].toObject()["displacedPercent"].toInt();
            if (DisplacedPercent < 1 || DisplacedPercent > 100) return false;
            const int Threads = Next["threads"].toInt(-1);
            if (Active < 20 || Active > 60000 || Idle < Active || Idle > 300000 || Threshold < 1 || Threshold > 5000000 || Threads < 0 || Threads > 64) return false;
            const auto Content = Next["content"].toObject();
            if (Content["maxFileKb"].toInt() < 1 || Content["maxFileKb"].toInt() > 16384) return false;
            // hcko1은 v1(FTS5) 설정이다. 거부하면 기존 설정 파일 때문에 색인기가 뜨지 못하므로 받아들이고,
            // 본문 색인이 새 형식으로 다시 만든 뒤 hcko2로 바꿔 적는다(ContentIndex의 첫 실행 전환).
            const auto Tokenizer = Content["tokenizer"].toString();
            if (Tokenizer != "hcko1" && Tokenizer != "hcko2") return false;
            if (!ContentPostingLimitValid(Content["updatePostings"].toInteger(-1)) || !ContentPostingLimitValid(Content["buildPostings"].toInteger(-1)))
                return false;
            for (const auto& Item : Content["roots"].toArray()) {
                const auto Root = QDir::fromNativeSeparators(Item.toString());
                if (Root.size() < 3 || !Root[0].isLetter() || Root[1] != ':' || Root[2] != '/') return false;
            }
            const auto Location = QDir::fromNativeSeparators(Content["location"].toString());
            if (!Location.isEmpty() && (Location.size() < 3 || !Location[0].isLetter() || Location[1] != ':' || Location[2] != '/'
                || Location.size() > 32767 || Location.contains(QChar::Null))) return false;
            Out = Next;
            return true;
        }
        QString path_;
        QJsonObject value_ = DefaultIndexerConfig();
    };
}
