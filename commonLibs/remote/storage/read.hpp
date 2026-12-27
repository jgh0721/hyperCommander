#pragma once
#include "../client/client.hpp"
#include "../path/location.hpp"
#include "commonLibs/storage/writableStorage.hpp"

namespace hc::remote
{
    struct Endpoint
    {
        std::shared_ptr<Client> client_;
        QString id_;
        qint64 generation_ = 0;
        QByteArray charset_ = "UTF-8";
        std::function<Frame(quint64, const QCborMap &)> answer_;
        bool peer_ = false;
        // 다른 PC의 압축 파일이 잠겨 있을 때 이 PC에서 비밀번호를 묻는다. 없으면 묻지 않고 실패한다.
        storage::PasswordPrompt password_ = {};
        storage::ProviderId Id() const { return {((peer_ ? "hc://" : "sftp://") + id_).toStdString()}; }
        bool Owns(const Location &L) const
        {
            return (L.kind_ == storage::LocatorKind::Plugin || (peer_ && L.kind_ == storage::LocatorKind::Archive))
                && Uri(L).startsWith(QString::fromStdString(Id().value_) + "/");
        }
        storage::Error Fail(std::string Code = "name.invalid",
                            storage::ErrorCategory Category = storage::ErrorCategory::InvalidRequest) const
        {
            return {Category, std::move(Code), Id()};
        }
        struct Response
        {
            QCborMap fields_;
            QCborArray rows_;
            storage::ReadChunk data_;
        };
        storage::Result<Response> Call(QString Op, QCborMap Args, storage::OperationContext Context, bool Mutation = false,
                                       QByteArray Payload = {}) const;
        storage::Result<storage::EntrySnapshot> Stat(const Location &At, storage::OperationContext Context,
                                                     QString *Epoch = nullptr, bool Space = false) const;
        // Resolve one drive's label and space independently of other drives.
        storage::Result<storage::EntrySnapshot> Drive(const Location &At, storage::OperationContext Context) const;
        storage::Result<storage::EntrySnapshot> Snapshot(Location At, const QCborMap &Fields) const;
    private:
        storage::Result<Response> send(const QString &Op, const QCborMap &Args, const storage::OperationContext &Context,
                                       bool Mutation, QByteArray Payload) const;
    };
    // Resolve only explicit file opens and saves. Directory walks still see the link.
    std::optional<Location> LinkLocation(const Endpoint &Server, const storage::EntrySnapshot &Link);
    std::shared_ptr<storage::IStorageProvider> MakeReader(Endpoint Server);
} // namespace hc::remote
