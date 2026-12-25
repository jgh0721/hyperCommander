#pragma once

/// 모듈
#include "remoteDocument.hpp"
#include "workspace/workspacePaths.hpp"
#include "workspace/workspaceState.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/storage/materializedContent.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <mutex>
#include <optional>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>

namespace hc::document
{
    // 원격 설정 파일은 자료만 읽는다. 다른 서버나 로컬 경로를 열라는 항목은 받지 않는다.
    struct RemoteWorkspaceState
    {
        remote::Endpoint server_;
        QString root_;
        std::mutex mutex_;
        std::optional<storage::EntrySnapshot> entry_;
        QByteArray hash_;
        bool loaded_ = false, writable_ = false;
        QDateTime lastSaved_;
        std::optional<remote::Location> file() const
        {
            auto Folder = remote::Child(*remote::Parse(root_), ".multiroot");
            return Folder ? remote::Child(*Folder, "hypereditor.json") : std::nullopt;
        }
        workspace::State Load(workspace::Store Store)
        {
            std::lock_guard Guard(mutex_);
            auto Result = Store.Load(root_).state_;
            loaded_ = true;
            auto At = file();
            if (!At) return Result;
            auto Existing = server_.Stat(*At, {});
            if (!Existing.HasValue()) {
                writable_ = Existing.Failure().category_ == storage::ErrorCategory::NotFound;
                return Result;
            }
            if (Existing.Value().directory_ || (Existing.Value().attributes_ & 0x400) ||
                !Existing.Value().size_ || Existing.Value().size_ > 4 * 1024 * 1024) return Result;
            auto Reader = remote::MakeReader(server_);
            storage::ProviderContentSource Source(Reader, Existing.Value());
            remote::ViewRanges Blocks(Existing.Value().size_, [&Source](qint64 Offset, int Count, auto Context) {
                return remote::ReadRange(Source, Offset, Count, Context);
            });
            auto Bytes = Blocks.Read(0, int(Existing.Value().size_), {});
            if (!Bytes.HasValue()) return Result;
            const auto Json = QJsonDocument::fromJson(Bytes.Value()).object();
            if (Json.isEmpty()) return Result;
            const auto Folder = workspace::FromJson(Json, root_);
            writable_ = !Folder.newerSchema_;
            entry_ = Existing.Value();
            hash_ = crypto::Sha256::Hash(Bytes.Value());
            if (!Result.savedAt_.isValid() || Result.savedAt_ < Folder.savedAt_) Result = Folder;
            return Result;
        }
        // Queued saves may start out of order, including a final snapshot while closing.
        bool Save(const workspace::Store &Store, const workspace::State &State, workspace::Location Preferred)
        {
            std::lock_guard Guard(mutex_);
            if (lastSaved_.isValid() && State.savedAt_ < lastSaved_) return true;
            lastSaved_ = State.savedAt_;
            if (Preferred == workspace::Location::Folder && saveFolder(State)) return true;
            auto Saved = Store.Save(root_, State, workspace::Location::Profile);
            return Saved.ok_ && Preferred == workspace::Location::Profile;
        }
      private:
        bool saveFolder(workspace::State State)
        {
            if (!loaded_ || !writable_) return false;
            auto At = file();
            if (!At) return false;
            const auto Parent = *remote::Parent(*At);
            auto Directory = server_.Stat(Parent, {});
            if (!Directory.HasValue()) {
                if (Directory.Failure().category_ != storage::ErrorCategory::NotFound ||
                    !remote::MakeWriter(server_)->MakeDirectory(Parent, {}).HasValue()) return false;
            } else if (!Directory.Value().directory_ || (Directory.Value().attributes_ & 0x400)) return false;
            State.geometry_.clear();
            State.dockLayout_.clear();
            State.findInFiles_ = {};
            State.extra_ = {};
            State.documents_.removeIf([&](const auto &Item) { return !workspace::IsInside(Item.path_, root_, false); });
            if (!workspace::IsInside(State.active_, root_, false)) State.active_.clear();
            State.explorer_.expanded_.removeIf([&](const QString &Path) { return !workspace::IsInside(Path, root_, false); });
            if (!workspace::IsInside(State.explorer_.selected_, root_, false)) State.explorer_.selected_.clear();
            const auto Bytes = QJsonDocument(workspace::ToJson(State, root_)).toJson();
            if (Bytes.size() > 4 * 1024 * 1024) return false;
            RemoteDocument Doc;
            Doc.server_ = server_;
            const auto Target = remote::Uri(*At);
            if (entry_) Doc.path_ = Target;
            auto Written = Doc.Save(Target, entry_.value_or(storage::EntrySnapshot{}), hash_, {}, Bytes, {});
            if (!Written.HasValue() || !Written.Value().receipt_.destinationCommitted_) return false;
            entry_ = Written.Value().source_;
            hash_ = Written.Value().hash_;
            return true;
        }
    };
}
