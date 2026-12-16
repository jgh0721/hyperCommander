#include "stdafx.h"
#include "compositeMetaStore.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "metaService.hpp"
#include "UniqueLibs/indexClient.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <mutex>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComposite, "hc.meta")

namespace hc::meta
{
    namespace
    {
        std::mutex recentLock;
        QHash<QString, ReadResult> recent;

        QString slot(const QString& Database, const QString& Path)
        {
            return Database + QChar::Null + Path;
        }

        void overlay(const QString& Database, const FileKey& File, ReadResult& Result)
        {
            if (Result.state_ == ReadState::Denied || Database.isEmpty()) return;
            std::lock_guard Lock(recentLock);
            const auto It = recent.find(slot(Database, File.path_));
            if (It == recent.end()) return;
            // The daemon only reports a hit for the exact post-write revision.
            if (It->key_ != File || (Result.state_ == ReadState::Hit && Result.generation_))
                recent.erase(It);
            else Result = *It;
        }

        QList<ReadResult> query(index::IndexClient& Client, index::IndexClient::Connection& Session,
            const QList<FileKey>& Keys, const QStringList& Fields, CancelToken Cancel)
        {
            using namespace index;
            const auto Request = propsWire::Encode({Keys, Fields});
            const auto Reply = Request.size() <= MaxPayload
                ? Client.Request(Session, Message::PropsQuery, Request, 5000, Cancel) : std::nullopt;
            const auto Object = Reply ? QJsonDocument::fromJson(*Reply).object() : QJsonObject{};
            if (Keys.size() > 1 && !Cancel.stop_requested() &&
                (Request.size() > MaxPayload || Object["split"].toBool() || Object["rescan"].toBool())) {
                const auto Half = Keys.size() / 2;
                auto First = query(Client, Session, Keys.first(Half), Fields, Cancel);
                First += query(Client, Session, Keys.sliced(Half), Fields, Cancel);
                return First;
            }
            QList<ReadResult> Results;
            const auto Rows = Object["results"].toArray();
            for (qsizetype I = 0; I < Keys.size(); ++I) {
                auto Value = Rows.size() == Keys.size() ? ParseResult(propsWire::Json(Rows[I].toObject())) : std::nullopt;
                // Malformed replies, token loss and path replacement are never cache misses.
                if (!Value || Value->key_.volumeSerial_ != Keys[I].volumeSerial_ || Value->key_.fileId_ != Keys[I].fileId_
                    || Value->key_.path_ != Keys[I].path_ || (Value->state_ == ReadState::Hit && !Value->generation_))
                    Results.append({ReadState::Denied, {}, 0, {}, "tag-denied"});
                else if (Value->state_ == ReadState::Denied) Results.append({ReadState::Denied, {}, 0, {}, "tag-denied"});
                else if (Value->key_.rev_ != Keys[I].rev_) Results.append({ReadState::Stale, Keys[I]});
                else if (Keys[I].sidecarRev_) Results.append({ReadState::Miss, Keys[I], 0, {}, "sidecar"});
                else Results.append(*Value);
            }
            return Results;
        }
    }

    CompositeMetaStore::CompositeMetaStore(IMetaStore& Local, QString Database, QString Pipe, bool MemoryOnly)
        : local_(Local), database_(std::move(Database)), pipe_(std::move(Pipe)), memoryOnly_(MemoryOnly) {}

    void CompositeMetaStore::Written(const QString& Database, const ReadResult& Verified)
    {
        if (Verified.state_ != ReadState::Hit || !Verified.key_.IsValid() || Database.isEmpty()) return;
        std::lock_guard Lock(recentLock);
        if (recent.size() >= 512) recent.erase(recent.begin());
        recent.insert(slot(Database, Verified.key_.path_), Verified);
    }

    void CompositeMetaStore::Forget(const QString& Database)
    {
        std::lock_guard Lock(recentLock);
        recent.removeIf([&](auto It) { return It.key().startsWith(Database + QChar::Null); });
    }

    QList<ReadResult> CompositeMetaStore::ReadBatch(const QList<FileKey>& Keys, const FieldScope& Scope, CancelToken Cancel)
    {
        QList<ReadResult> Results(Keys.size());
        QList<int> Lookup, Local;
        QList<FileKey> Files;
        const bool Full = Scope.fields_.empty() || Scope.raw_ || Scope.art256_;
        for (int I = 0; I < Keys.size(); ++I) {
            const auto& Key = Keys[I];
            if (!index::propsWire::LocalPath(Key.path_) || Key.fileId_.size() != 16) Local.append(I);
            else { Lookup.append(I); Files.append(Key); }
        }
        index::IndexClient Client(pipe_);
        index::IndexClient::Connection Session;
        if (!Files.empty() && !pipe_.isEmpty() && Client.Negotiate(Session, index::propsWire::Query, Cancel)) {
            // Even a raw/full read goes through the access gate. The sentinel
            // requests an explicit not-stored verdict, never a partial hit.
            const auto Fields = Full ? QStringList{"tag.raw.*"} : Scope.fields_;
            for (int At = 0; At < Files.size() && !Cancel.stop_requested(); At += limits::Files) {
                const auto Rows = query(Client, Session, Files.mid(At, limits::Files), Fields, Cancel);
                for (int N = 0; N < Rows.size(); ++N) {
                    const int I = Lookup[At + N];
                    Results[I] = Rows[N];
                    if (Rows[N].state_ == ReadState::Miss && Rows[N].errorCode_ == "outside") Local.append(I);
                }
            }
        } else if (Full) Local += Lookup;
        if (Cancel.stop_requested()) return QList<ReadResult>(Keys.size());
        if (!memoryOnly_ && !Local.empty()) {
            QList<FileKey> Candidates;
            for (const auto I : Local) Candidates.append(Keys[I]);
            const auto Cached = local_.ReadBatch(Candidates, Scope, Cancel);
            for (int I = 0; I < Local.size() && I < Cached.size(); ++I) Results[Local[I]] = Cached[I];
        }
        for (int I = 0; I < Keys.size(); ++I) overlay(database_, Keys[I], Results[I]);
        return Results;
    }

    QList<ReadResult> CompositeMetaStore::ReadFolder(const QString& Dir, CancelToken Cancel)
    {
        QList<FileKey> Keys;
        for (const auto& Row : local_.ReadFolder(Dir, Cancel)) {
            if (Cancel.stop_requested()) return {};
            if (Service::Current(Row.key_)) Keys.append(Row.key_);
        }
        return ReadBatch(Keys, {.raw_=true}, Cancel);
    }
}
