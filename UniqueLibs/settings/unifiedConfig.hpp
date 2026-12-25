#pragma once
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMutex>
#include <QSaveFile>
#include <QSettings>
#include <QThread>
#include <chrono>
#include <filesystem>
#include <optional>

namespace hc::settings {
// 연결 중개자 같은 다른 프로세스가 설정 파일을 읽는 순간에는 저장이 거절된다. 읽기는 금방 끝나므로 잠깐 기다린다.
inline constexpr int SaveWaitMs = 300;
inline bool WriteAtomically(const QString& Path, const QByteArray& Bytes)
{
    constexpr int StepMs = 30;
    for (int Waited = 0;; Waited += StepMs) {
        QSaveFile File(Path); File.setDirectWriteFallback(false);
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size()) return false;
        if (File.commit()) return true;
        if (Waited >= SaveWaitMs) return false;
        QThread::msleep(StepMs);
    }
}

// All product writers share this lock and merge only their changed leaves.
// Arrays are atomic: concurrent edits to the same list require explicit resolution.
class UnifiedConfig {
public:
    static constexpr qint64 MaxBytes = 16 * 1024 * 1024;
    static QString FileName(const QString& Directory) { return hc::defaults::edit::SettingsFile(Directory); }
    static QJsonValue Encode(const QVariant& Value)
    {
        if (Value.metaType().id() == QMetaType::QByteArray)
            return QJsonObject{{"$type", "QByteArray"}, {"base64", QString::fromLatin1(Value.toByteArray().toBase64())}};
        switch (Value.metaType().id()) {
        case QMetaType::Bool: case QMetaType::Int: case QMetaType::UInt: case QMetaType::Double:
        case QMetaType::QString: case QMetaType::QStringList:
            return QJsonValue::fromVariant(Value);
        default: break;
        }
        if (!Value.isValid()) return QJsonValue::Null;
        QByteArray Bytes; QDataStream Stream(&Bytes, QIODevice::WriteOnly); Stream.setVersion(QDataStream::Qt_6_0); Stream << Value;
        return QJsonObject{{"$type", "QVariant"}, {"base64", QString::fromLatin1(Bytes.toBase64())}};
    }
    static QVariant Decode(const QJsonValue& Value)
    {
        if (Value.isObject() && Value.toObject().contains("$type")) {
            const auto Record = Value.toObject(); const auto Bytes = QByteArray::fromBase64(Record["base64"].toString().toLatin1());
            if (Record["$type"] == "QByteArray") return Bytes;
            if (Record["$type"] == "QVariant") { QDataStream Stream(Bytes); Stream.setVersion(QDataStream::Qt_6_0); QVariant Result; Stream >> Result; return Result; }
        }
        return Value.toVariant();
    }
    static QJsonValue Value(const QJsonObject& Object, const QStringList& Path)
    {
        QJsonValue Result(Object);
        for (const auto& Key : Path) Result = Result.toObject().value(Key);
        return Result;
    }
    static void Set(QJsonObject& Object, const QStringList& Path, const QJsonValue& Value)
    {
        if (Path.isEmpty()) return;
        if (Path.size() == 1) { if (Value.isUndefined()) Object.remove(Path.first()); else Object[Path.first()] = Value; return; }
        auto Child = Object[Path.first()].toObject(); Set(Child, Path.mid(1), Value); Object[Path.first()] = Child;
    }
    static bool Load(const QString& Path, QJsonObject& Object, QString& Error, bool PersistMigration = true)
    {
        Error.clear();
        if (QFileInfo::exists(Path)) return read(Path, 2, Object, Error);
        const QDir Directory(QFileInfo(Path).absolutePath());
        bool Legacy = false;
        for (const auto* Name : {hc::defaults::edit::LegacySettingsFileName, hc::defaults::edit::LegacyWorkspaceFileName, hc::defaults::edit::LegacyViewsFileName}) Legacy |= QFileInfo::exists(Directory.filePath(Name));
        Object = hc::defaults::edit::DefaultDocument();
        if (!Legacy) return true;
        QLockFile Lock(Path + ".lock"); Lock.setStaleLockTime(0);
        if (PersistMigration && !Lock.tryLock(0)) { Error = "file-locked"; return false; }
        if (QFileInfo::exists(Path)) return read(Path, 2, Object, Error);
        QJsonObject Sources;
        for (const auto* Name : {hc::defaults::edit::LegacySettingsFileName, hc::defaults::edit::LegacyWorkspaceFileName, hc::defaults::edit::LegacyViewsFileName}) {
            const auto Source = Directory.filePath(Name); if (!QFileInfo::exists(Source)) continue;
            QFile File(Source);
            if (!File.open(QIODevice::ReadOnly) || File.size() > MaxBytes) { Error = Source + ": read-failed"; return false; }
            const auto Bytes = File.readAll();
            if (File.error() != QFileDevice::NoError) { Error = Source + ": read-failed"; return false; }
            Sources[Name] = QJsonObject{{"path", Source}, {"sha256", QString::fromLatin1(hc::crypto::Sha256::Hash(Bytes).toHex())}};
            if (QString(Name) == hc::defaults::edit::LegacyViewsFileName) {
                QSettings Ini(Source, QSettings::IniFormat); QJsonObject Views;
                for (const auto& Key : Ini.allKeys()) Set(Views, Key.split('/'), Encode(Ini.value(Key)));
                if (Ini.status() != QSettings::NoError) { Error = Source + ": invalid-ini"; return false; }
                Object["documentViews"] = Views;
            } else {
                QJsonObject Old; if (!read(Source, 1, Old, Error)) return false;
                if (QString(Name) == hc::defaults::edit::LegacySettingsFileName) {
                    for (auto It = Old.begin(); It != Old.end(); ++It) if (It.key() != "schemaVersion") Object[It.key()] = It.value();
                } else {
                    if (Old.contains("workspace")) Object["workspace"] = Old["workspace"];
                    Old.remove("workspace"); Old.remove("schemaVersion");
                    if (!Old.isEmpty()) Object["legacyWorkspace"] = Old;
                }
            }
        }
        Object["schemaVersion"] = 2;
        Object["migration"] = QJsonObject{{"completed", true}, {"sources", Sources}};
        return !PersistMigration || write(Path, Object, Error);
    }
    static bool Save(const QString& Path, const QJsonObject& Base, const QJsonObject& Desired,
        QJsonObject& Result, QString& Error, bool ResolveConflicts = false)
    {
        QJsonObject Initial; if (!Load(Path, Initial, Error)) return false;
        if (!QDir().mkpath(QFileInfo(Path).absolutePath())) { Error = "create-directory-failed"; return false; }
        QLockFile Lock(Path + ".lock"); Lock.setStaleLockTime(0);
        if (!Lock.tryLock(SaveWaitMs)) { Error = "file-locked"; return false; }
        QJsonObject Disk = hc::defaults::edit::DefaultDocument();
        if (QFileInfo::exists(Path) && !read(Path, 2, Disk, Error)) return false;
        QStringList Conflicts;
        Result = merge(Base, Desired, Disk, {}, Conflicts, ResolveConflicts).toObject();
        if (!Conflicts.isEmpty()) { Error = "conflict: " + Conflicts.join(", "); return false; }
        Result["schemaVersion"] = 2;
        return write(Path, Result, Error);
    }
    static QJsonObject Changed(const QJsonObject& Base, const QJsonObject& Desired, const QJsonObject& Target, QStringList* Conflicts = nullptr)
    {
        QStringList Unused;
        return merge(Base, Desired, Target, {}, Conflicts ? *Conflicts : Unused, !Conflicts).toObject();
    }
private:
    static QJsonValue merge(const QJsonValue& Base, const QJsonValue& Desired, const QJsonValue& Disk,
        const QString& Path, QStringList& Conflicts, bool Force)
    {
        if (Base == Desired) return Disk;
        if (Desired.isObject() && (Base.isObject() || Base.isUndefined()) && (Disk.isObject() || Disk.isUndefined())) {
            const auto Before = Base.toObject(), After = Desired.toObject(); auto Result = Disk.toObject();
            auto Keys = Before.keys(); for (const auto& Key : After.keys()) if (!Keys.contains(Key)) Keys.append(Key);
            for (const auto& Key : Keys) {
                const auto Value = merge(Before.value(Key), After.value(Key), Result.value(Key), Path.isEmpty() ? Key : Path + '.' + Key, Conflicts, Force);
                if (Value.isUndefined()) Result.remove(Key); else Result[Key] = Value;
            }
            return Result;
        }
        if (!Force && Disk != Base && Disk != Desired) { Conflicts.append(Path); return Disk; }
        return Desired;
    }
    // Opening one document asks for the settings more than ten times. The parsed document is kept while the
    // file on disk stays the same; every writer replaces the file, which changes its time.
    struct Stamp
    {
        std::uintmax_t size_ = 0; std::filesystem::file_time_type time_;
        bool operator==(const Stamp&) const = default;
        // File times advance in steps of up to 16 ms. Once the time lies further back than that, the next
        // write is certain to change it; until then the same time could still hide another content.
        bool Settled() const { return std::filesystem::file_time_type::clock::now() - time_ > std::chrono::milliseconds(100); }
    };
    struct Parsed { QString path_; Stamp stamp_; QJsonObject object_; };
    static inline QMutex parsedLock_;
    static inline std::optional<Parsed> parsed_;
    static std::optional<Stamp> stampOf(const QString& Path)
    {
        const std::filesystem::path File(Path.toStdWString()); std::error_code Failure; Stamp Value;
        Value.size_ = std::filesystem::file_size(File, Failure); if (Failure) return {};
        Value.time_ = std::filesystem::last_write_time(File, Failure); if (Failure) return {};
        return Value;
    }
    static bool read(const QString& Path, int Version, QJsonObject& Object, QString& Error)
    {
        const auto Before = Version == 2 ? stampOf(Path) : std::optional<Stamp>{};
        if (Before) {
            QMutexLocker Lock(&parsedLock_);
            if (parsed_ && parsed_->path_ == Path && parsed_->stamp_ == *Before) { Object = parsed_->object_; return true; }
        }
        QFile File(Path);
        if (!File.open(QIODevice::ReadOnly) || File.size() > MaxBytes) { Error = Path + ": read-failed"; return false; }
        QJsonParseError Parse; const auto Doc = QJsonDocument::fromJson(File.readAll(), &Parse);
        if (File.error() != QFileDevice::NoError || Parse.error != QJsonParseError::NoError || !Doc.isObject()) { Error = Path + ": invalid-json"; return false; }
        Object = Doc.object();
        if (Object.value("schemaVersion") != QJsonValue(Version)) { Error = Path + ": unsupported-schema-version"; return false; }
        // A write between the two stamps leaves it unknown which content was read.
        if (Before && Before->Settled() && stampOf(Path) == Before) { QMutexLocker Lock(&parsedLock_); parsed_ = Parsed{Path, *Before, Object}; }
        return true;
    }
    static bool write(const QString& Path, const QJsonObject& Object, QString& Error)
    {
        auto Bytes = QJsonDocument(Object).toJson(QJsonDocument::Indented); Bytes.replace("\n", "\r\n");
        if (Bytes.size() > MaxBytes) { Error = "document-too-large"; return false; }
        if (!WriteAtomically(Path, Bytes)) { Error = Path + ": atomic-save-failed"; return false; }
        Error.clear(); return true;
    }
};
}
