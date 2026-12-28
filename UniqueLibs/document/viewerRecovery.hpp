#pragma once

/// 고유 라이브러리
#include "documentRecoveryStore.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLockFile>
#include <QStorageInfo>
#include <filesystem>

namespace hc::document::viewerRecovery
{
    // F3 한 창에 여러 문서가 들어가고 미리 보기 창은 재사용된다. 창의 IPC 토큰과 탭의 수명을 분리한다.
    inline const QString Profile = QStringLiteral("HyperCommander.viewer.v1");

    struct Session
    {
        QString id_, previous_, networkPath_, comparison_;
        QByteArray baseline_;
        bool copyOnly_ = false, detached_ = false;
        std::shared_ptr<QLockFile> lock_;
        bool published_ = false, parking_ = false;
    };

    inline std::shared_ptr<QLockFile> Acquire(const DocumentRecoveryStore& Store, const QString& Id)
    {
        const auto Path = Store.SessionLockPath(Id);
        if (Path.isEmpty()) return {};
        auto Lock = std::make_shared<QLockFile>(Path);
        Lock->setStaleLockTime(0);
        if (!Lock->tryLock()) return {};
        return Lock;
    }

    inline storage::Error Failure(const char* Code)
    {
        return {storage::ErrorCategory::Unavailable, Code, {"document-recovery"}};
    }

    // 읽기와 삭제 모두 같은 소유권 검사를 거친다. 폴더를 공유하는 편집기 세션은 건드리지 않는다.
    inline storage::Result<QJsonObject> Read(DocumentRecoveryStore& Store, const QString& Id, const QString& Path)
    {
        auto Manifest = Store.ReadSession(Id);
        if (!Manifest.HasValue()) return Manifest.Failure();
        const auto Items = Manifest.Value()["documents"].toArray();
        if (Manifest.Value()["profileId"] != Profile || Items.size() != 1) return Failure("document-session-owner");
        auto Item = Items.first().toObject();
        const auto Origin = Item["path"].toString();
        if (Origin.isEmpty() || (!Path.isEmpty() && QDir::cleanPath(QDir::fromNativeSeparators(Origin)).compare(QDir::cleanPath(QDir::fromNativeSeparators(Path)), Qt::CaseInsensitive)))
            return Failure("document-session-path");

        // 사본을 쓰고 세션을 교체하기 전에 끝났을 수 있다. 이 문서의 가장 최근 사본만 확인한다.
        const auto Document = Item["documentId"].toString();
        auto Latest = Store.List(Document.toStdString());
        if (!Latest.HasValue()) return Latest.Failure();
        if (!Latest.Value().empty()) {
            const auto& Copy = Latest.Value().front();
            if (Copy.ownerWindow_ != Id.toStdString() || Copy.document_.id_ != Document.toStdString()
                || Copy.document_.source_.localPath_ != Origin.toStdString() || !Copy.document_.source_.sourceToken_.empty()
                || (!Copy.text_ && Copy.viewId_ != "pdf")) return Failure("document-session-owner");
            Item["snapshot"] = QFileInfo(QString::fromStdString(Copy.snapshotPath_)).fileName();
        } else if (!Item["snapshot"].toString().isEmpty()) {
            DocumentSnapshot Stamp;
            Stamp.id_ = Document.toStdString();
            Stamp.generation_ = Item["generation"].toString().toULongLong();
            Stamp.revision_ = Item["revision"].toString().toULongLong();
            if (!Store.IsRetired(Stamp)) return Failure("document-session-damaged");
            Item.remove("snapshot");
        }
        return Item;
    }

    inline storage::Result<storage::Unit> Discard(DocumentRecoveryStore& Store, const QString& Id, bool OnlyClean = false)
    {
        auto Lock = Acquire(Store, Id);
        if (!Lock) return Failure("document-session-locked");
        // 잠겼거나 손상된 것과 가린다. 기록이 아예 없으면 버릴 것도 되살릴 것도 없다. 접근하지 못한 것은 없는 것이 아니다.
        std::error_code Code;
        if (std::filesystem::status((Store.Root() + "/sessions/" + Id + ".json").toStdWString(), Code).type() == std::filesystem::file_type::not_found)
            return Failure("document-session-not-found");
        auto Item = Read(Store, Id, {});
        if (!Item.HasValue()) return Item.Failure();
        if (!Item.Value()["snapshot"].toString().isEmpty()) {
            // 마지막 사본 검사와 정리는 같은 잠금 안에서 한다. 원본 파일이나 서버를 다시 열지 않는다.
            if (OnlyClean) return Failure("document-session-changed");
            auto Dropped = Store.Drop({Item.Value()["documentId"].toString()});
            if (!Dropped.HasValue()) return Dropped.Failure();
        }
        if (!Store.RemoveSession(Id)) return Failure("document-hotexit-session-retire");
        return storage::Unit{};
    }

    inline storage::Result<RecoverySnapshot> Publish(DocumentRecoveryStore& Store, const QString& Id,
        QJsonObject Item, RecoverySnapshot Capture, bool Closing, const QString& Previous)
    {
        const auto Manifest = [&] {
            return QJsonObject{{"profileId", Profile}, {"cleanShutdown", Closing},
                {"activeDocumentId", Item["documentId"]}, {"documents", QJsonArray{Item}}};
        };
        const auto WriteError = [&](const storage::Error& Error) {
            const auto Free = QStorageInfo(Store.Root()).bytesAvailable();
            return Free >= 0 && Free < 4096 ? Failure("document-session-disk-full") : Error;
        };
        RecoverySnapshot Receipt;
        if (Capture.document_.dirty_) {
            // 중개 저장 토큰은 현재 연결에서만 유효하다. 다시 열 때 호스트가 새로 발급한다.
            if (Item["networkOriginal"].toBool()) {
                // NAS가 없어도 편집 사본만으로 복원해야 한다. 원본을 읽어 바탕 파일을 대신하지 않는다.
                Capture.original_.reset();
                Capture.document_.source_.localPath_ = Item["path"].toString().toStdString();
            }
            Capture.ownerWindow_ = Id.toStdString();
            Capture.document_.source_.sourceToken_.clear();
            const auto Text = Capture.textState_;
            auto Saved = Store.Store(std::move(Capture));
            if (!Saved.HasValue()) return WriteError(Saved.Failure());
            Receipt = std::move(Saved.Value());
            if (auto Complete = Store.CompleteText(Text); !Complete.HasValue()) return WriteError(Complete.Failure());
            Item["snapshot"] = QFileInfo(QString::fromStdString(Receipt.snapshotPath_)).fileName();
            Item["sha256"] = QString::fromStdString(Receipt.checksum_);
            Item["generation"] = QString::number(Receipt.document_.generation_);
            Item["revision"] = QString::number(Receipt.document_.revision_);
        } else if (Capture.document_.revision_ > Capture.document_.savedRevision_) {
            // 실행 취소로 원본과 같아졌으면 이전 자동 보관 사본을 다시 열지 않는다.
            const auto& Stamp = Capture.document_;
            auto Retired = Store.RemoveThrough(Stamp.id_, Stamp.generation_, Stamp.revision_);
            if (!Retired.HasValue()) return WriteError(Retired.Failure());
        }
        if (auto Saved = Store.StoreSession(Id, Manifest()); !Saved.HasValue()) return WriteError(Saved.Failure());
        // 새 문서의 사본과 세션이 모두 쓰인 뒤에만 이전 문서를 정리한다.
        if (!Previous.isEmpty() && Previous != Item["documentId"].toString()) Store.Drop({Previous});
        return Receipt;
    }
}
