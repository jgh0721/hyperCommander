#pragma once

/// 고유 라이브러리
#include "panelLocation.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/storage/read.hpp"

namespace hc::remote::panel
{
    // 다른 PC에서 볼 수 있는 드라이브나 허용한 폴더 하나.
    struct PeerDrive
    {
        Location at_;
        QString path_, label_; // 'D:' 또는 'D:\공유', 볼륨 이름
        int type_ = 0;         // GetDriveTypeW 값
        qint64 free_ = -1, total_ = -1;
        bool Network() const { return type_ == 4; }
    };
    inline PeerDrive ReadDrive(const storage::EntrySnapshot &E)
    {
        const auto Hint = [&](const char *Name) {
            const auto At = E.hints_.find(Name);
            return At == E.hints_.end() ? QString() : QString::fromStdString(At->second);
        };
        const auto Number = [&](const char *Name) {
            const auto Text = Hint(Name);
            return Text.isEmpty() ? qint64(-1) : Text.toLongLong();
        };
        auto Shown = Hint("peerLocation").replace('/', '\\');
        if (Shown.endsWith('\\'))
            Shown.chop(1);
        return {E.locator_, Shown, Hint("volumeLabel"), Hint("driveType").toInt(),
            Number("bytesFree"), Number("bytesTotal")};
    }
    // 이름과 용량은 느린 드라이브에서 오래 걸릴 수 있다. 목록만 받고 드라이브마다 따로 묻는다.
    inline storage::Result<QList<PeerDrive>> PeerDrives(const Endpoint &Server, storage::OperationContext Context)
    {
        const auto Root = ParsePath("hc://" + Server.id_ + '/');
        if (!Root)
            return Server.Fail();
        auto Cursor = MakeReader(Server)->Enumerate(*Root, Context).get();
        if (!Cursor.HasValue())
            return Cursor.Failure();
        QList<PeerDrive> Out;
        for (;;)
        {
            auto Page = Cursor.Value()->Next(256, Context).get();
            if (!Page.HasValue())
                return Page.Failure();
            for (const auto &One : Page.Value().entries_)
                Out.append(ReadDrive(One));
            if (Page.Value().end_)
                return Out;
        }
    }
    // At이 있는 드라이브의 용량. 드라이브 일부만 허용했을 수 있어 허용한 위치를 먼저 찾는다.
    inline storage::Result<storage::EntrySnapshot> PeerDriveEntry(const Endpoint &Server, const Location &At, storage::OperationContext Context)
    {
        auto All = PeerDrives(Server, Context);
        if (!All.HasValue())
            return All.Failure();
        const auto Here = Path(At) + '/';
        const PeerDrive *Found = nullptr;
        for (const auto &One : All.Value())
            if (Here.startsWith(Path(One.at_) + '/', Qt::CaseInsensitive) && (!Found || One.at_.root_.size() > Found->at_.root_.size()))
                Found = &One;
        if (!Found)
            return Server.Fail("peer.scope", storage::ErrorCategory::AccessDenied);
        return Server.Drive(Found->at_, Context);
    }
} // namespace hc::remote::panel
