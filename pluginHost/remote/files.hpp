#pragma once
#include "work.hpp"
#include <array>
#include "quote.hpp"
#include "lines.hpp"
#include "loader/loader.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include "commonLibs/remote/path/location.hpp"

namespace hc::remote
{
    struct FileRequest
    {
        Work &work_;
        const QString &epoch_;
        QMap<QString, QPair<QByteArray, quint64>> &cursors_;
        QMap<QString, QPair<QByteArray, quint64>> &stages_;
        bool allowExec_, serverHash_, windows_;
        std::function<void(bool)> yield_;
        // Terminals share the thread. They get a turn after every block.
        std::function<void()> shells_;
        QCborArray entries_;
        int bytes_ = 0, parallel_ = 1;
        QByteArray wanted_;
        static QByteArray copy(HcSshBytes V) { return QByteArray(V.data, V.size); }
        static HcSshBytes view(const QByteArray &B) { return {B.constData(), uint32_t(B.size())}; }
        QByteArray revision(const HcSftpEntry &E, QString Path = {}) const
        {
            if (Path.isEmpty())
                Path = work_.request_.args_.value(1).toString();
            if (work_.request_.op_ == "fs.list" && E.name.size)
                Path += (Path.endsWith("/") ? "" : "/") + QString::fromLatin1(copy(E.name).toPercentEncoding());
            // Windows OpenSSH reports different permission bits for a path and for
            // an open handle, so the mode cannot be part of a content revision.
            return crypto::Sha256::Hash(Encode({{1, 2},
                                                {2, work_.request_.id_},
                                                {3, Path},
                                                {4, int(E.type)},
                                                {5, int(E.flags & 13)},
                                                {6, qint64(E.length)},
                                                {7, qint64(E.mtime)},
                                                {9, copy(E.target)}}))
                .toHex();
        }
        int add(const HcSftpEntry &E, QString Path = {})
        {
            if (E.length > INT64_MAX || E.name.size > MaxPath || E.longName.size > MaxPath || E.target.size > MaxPath)
                return -1;
            bytes_ += E.name.size + E.longName.size + E.target.size + 256;
            entries_.append(QCborMap{{1, copy(E.name)},
                                     {2, qint64(E.length)},
                                     {3, qint64(E.mtime)},
                                     {4, int(E.type)},
                                     {5, qint64(E.mode)},
                                     {6, qint64(E.uid)},
                                     {7, qint64(E.gid)},
                                     {8, copy(E.longName)},
                                     {9, copy(E.target)},
                                     {10, qint64(E.flags)},
                                     {11, revision(E, Path)},
                                     {12, copy(E.canonical)},
                                     {13, E.linkDirectory}});
            if (E.bytesTotal)
            {
                auto Row = entries_.last().toMap();
                Row.insert(15, qint64(E.bytesFree));
                Row.insert(16, qint64(E.bytesTotal));
                entries_.last() = Row;
            }
            return bytes_ < MaxBody - 110000;
        }
        bool Run(const HcSshApi *Api, void *Engine, const HcSshCallbacks &C)
        {
            using E = storage::ErrorCategory;
            auto &W = work_;
            auto &R = W.request_;
            auto &A = R.args_;
            auto Invalid = [&] {
                W.Fail("name.invalid", E::InvalidRequest);
                return true;
            };
            auto decode = [&](QString Text) {
                auto L = Parse(Text);
                auto Root = "sftp://" + R.id_;
                if (!L || L->kind_ != storage::LocatorKind::Plugin || Uri(*L) != Text || !Text.startsWith(Root + "/"))
                    return QByteArray();
                return QByteArray::fromPercentEncoding(Text.mid(Root.size()).toLatin1());
            };
            auto Path = decode(A.value(1).toString());
            auto aliases = [&](const QByteArray &Raw) {
                if (!windows_)
                    return false;
                for (auto Part : Raw.split('/'))
                    if (Part.endsWith('.') || Part.endsWith(' '))
                        return true;
                return false;
            };
            if (Path.isEmpty() || aliases(Path))
                return Invalid();
            auto Epoch = A.value(2).toString();
            if (!Epoch.isEmpty() && Epoch != epoch_)
            {
                W.Fail("stream.stale", E::StaleRevision);
                return true;
            }
            if (W.Cancelled())
            {
                W.Fail("cancel", E::Cancelled);
                return true;
            }
            HcSftpRequest Q{};
            Q.path = view(Path);
            Q.context = this;
            Q.entry = [](void *P, const HcSftpEntry *V) { return static_cast<FileRequest *>(P)->add(*V); };
            Q.accept = [](void *P, const HcSftpEntry *V) -> int {
                auto F = static_cast<FileRequest *>(P);
                return F->revision(*V) == F->wanted_;
            };
            Q.idleRemaining = [](void *P) { return static_cast<FileRequest *>(P)->work_.Remaining(); };
            Q.advanced = [](void *P) {
                auto &F = *static_cast<FileRequest *>(P);
                F.work_.TransferProgress();
                if (F.shells_)
                    F.shells_();
            };
            Q.yield = [](void *P) { static_cast<FileRequest *>(P)->yield_(false); };
            QByteArray Buffer, Other;
            auto changed = [&] {
                W.Fail("save.changed", E::StaleRevision);
                return true;
            };
            uint32_t Mode = 0, Type = 0;
            auto matches = [&](QByteArray Raw, QString Text, QByteArray Expected, bool AllowMissing = false) {
                HcSftpRequest Check = Q;
                Check.op = HC_SFTP_STAT;
                Check.advanced = nullptr;
                Check.idleRemaining = nullptr;
                Check.yield = nullptr;
                Check.path = view(Raw);
                struct Inspect
                {
                    FileRequest *self_;
                    QString at_;
                    QByteArray actual_;
                    uint32_t type_, mode_;
                };
                Inspect Current{this, Text};
                Check.context = &Current;
                Check.entry = [](void *P, const HcSftpEntry *V) {
                    auto &Result = *static_cast<Inspect *>(P);
                    Result.actual_ = Result.self_->revision(*V, Result.at_);
                    Result.type_ = V->type;
                    Result.mode_ = V->mode;
                    return 1;
                };
                auto Status = Api->file(Engine, &Check, &C);
                Mode = Current.mode_;
                Type = Current.type_;
                if (Expected.isEmpty())
                    return AllowMissing && Status == 2;
                if (Status || Current.actual_ != Expected)
                    return false;
                return Current.type_ != 3 || R.op_ == "fs.rename" || R.op_ == "fs.write";
            };
            if ((R.op_ == "fs.write" && A.value(3).toInteger() == 8) ||
                (R.op_ == "fs.read" && A.contains(9)))
            {
                const bool Upload = R.op_ == "fs.write";
                const auto Rows = A.value(9).toArray();
                if ((Upload && R.operationId_.isEmpty()) || Rows.size() < 2 || Rows.size() > std::min(16, parallel_))
                    return Invalid();
                HcSftpGroup Group{Q};
                Group.request.op = Upload ? HC_SFTP_STAGE_GROUP : HC_SFTP_READ_GROUP;
                Group.request.flags = !A.value(10).toBool(true);
                Group.request.count = uint32_t(Rows.size());
                Group.accept = [](void *P, uint32_t I, const HcSftpEntry *V) -> int {
                    auto &F = *static_cast<FileRequest *>(P);
                    auto Row = F.work_.request_.args_.value(9).toArray().at(I).toMap();
                    return F.revision(*V, Row.value(1).toString()) == Row.value(2).toByteArray();
                };
                std::array<HcSftpSmall, 16> Items{};
                std::array<QByteArray, 16> Paths, Stages, Bytes;
                Group.items = Items.data();
                for (int I = 0; I < Rows.size(); ++I)
                {
                    const auto Row = Rows.at(I).toMap();
                    auto &Item = Items[I];
                    Paths[I] = decode(Row.value(1).toString());
                    if (Paths[I].isEmpty() || Paths[I] == "/" || aliases(Paths[I])) return Invalid();
                    Item.path = view(Paths[I]);
                    if (Upload)
                    {
                        Stages[I] = decode(Row.value(2).toString());
                        auto Time = Row.value(4).toInteger(-1);
                        if (!Stages[I].endsWith(".hc-part") || aliases(Stages[I]) || Time > UINT32_MAX ||
                            Stages[I].left(Stages[I].lastIndexOf('/')) != Paths[I].left(Paths[I].lastIndexOf('/')) ||
                            Stages[I] == Paths[I] || !Row.value(3).isByteArray()) return Invalid();
                        Item.stage = view(Stages[I]);
                        Item.setTime = Time >= 0;
                        Item.mtime = uint32_t(Time);
                        Bytes[I] = Row.value(3).toByteArray();
                    }
                    else
                    {
                        auto Size = Row.value(3).toInteger(-1);
                        if (Size < 0 || Size > 32768 || Row.value(2).toByteArray().size() != 64) return Invalid();
                        Bytes[I].resizeForOverwrite(Size);
                    }
                    if (Bytes[I].size() > 32768) return Invalid();
                    Item.size = uint32_t(Bytes[I].size());
                    Item.data = Bytes[I].data();
                }
                auto Status = Api->file(Engine, &Group.request, &C);
                if (Status == 6 || Status == 7)
                {
                    W.Fail("link.failed");
                    return false;
                }
                QCborArray Results;
                if (!Status)
                    for (int I = 0; I < Rows.size(); ++I)
                    {
                        auto &Item = Items[I];
                        if (!Upload) Results.append(Item.ready ? QCborValue(Bytes[I]) : QCborValue(nullptr));
                        else
                        {
                            QCborMap Result{{1, bool(Item.created)}, {2, bool(Item.ready)}};
                            if (Item.attributes.type)
                            {
                                if (add(Item.attributes, Rows.at(I).toMap().value(Item.created ? 2 : 1).toString()) > 0)
                                    Result.insert(3, entries_.last());
                            }
                            Results.append(Result);
                        }
                    }
                W.Reply({{1, epoch_}, {2, Results}, {3, int(Group.request.flags >> 1)}});
                return true;
            }
            QString Cursor;
            if (R.op_ == "fs.stat")
            {
                Q.op = HC_SFTP_STAT;
                Q.flags = A.value(3).toBool() ? 1 : 0;
            }
            else if (R.op_ == "fs.list")
            {
                auto Count = A.value(3).toInteger(-1);
                if (Count < 0 || Count > 256)
                    return Invalid();
                Q.count = uint32_t(Count);
                Q.op = Count ? HC_SFTP_LIST : HC_SFTP_CLOSE;
                Cursor = A.value(4).toString();
                if (!Cursor.isEmpty())
                {
                    if (cursors_.value(Cursor).first != Path)
                        return Invalid();
                    Q.cursor = cursors_.take(Cursor).second;
                }
                else if (!Count)
                    return Invalid();
            }
            else if (R.op_ == "fs.read")
            {
                auto At = A.value(3).toInteger(-1), Count = A.value(4).toInteger(-1);
                wanted_ = A.value(5).toByteArray();
                Q.cursor = quint64(A.value(6).toInteger());
                if (Count == 0 && Q.cursor && !Epoch.isEmpty())
                {
                    Q.op = HC_SFTP_CLOSE;
                    Q.flags = 1;
                }
                else
                {
                    if (At < 0 || Count < 1 || Count > FileWindow || At > INT64_MAX - Count || wanted_.size() != 64 ||
                        Epoch.isEmpty())
                        return Invalid();
                    Q.op = HC_SFTP_READ;
                    Q.offset = At;
                    Q.count = uint32_t(Count);
                    Buffer.resizeForOverwrite(Count);
                    Q.data = {Buffer.data(), Q.count};
                }
            }
            else if (R.op_ == "fs.write")
            {
                if (Path == "/" || R.operationId_.isEmpty())
                    return Invalid();
                auto Action = A.value(3).toInteger();
                if (Action == 1 || Action == 7)
                {
                    if (stages_.size() >= 64)
                        return Invalid();
                    if (Action == 7)
                    {
                        wanted_ = A.value(5).toByteArray();
                        if (wanted_.size() != 64 || !Path.endsWith(".hc-part") ||
                            !matches(Path, A.value(1).toString(), wanted_))
                            return changed();
                        Q.flags = 1;
                    }
                    Q.mode = Action == 1 && A.value(7).toInteger() == 0666 ? 0666 : 0600;
                    Q.op = HC_SFTP_CREATE;
                }
                else if (Action == 2 || Action == 3 || Action == 6)
                {
                    Cursor = A.value(4).toString();
                    if (stages_.value(Cursor).first != Path || Epoch.isEmpty())
                        return Invalid();
                    Q.cursor = stages_.value(Cursor).second;
                    if (Action == 2)
                    {
                        auto Offset = A.value(5).toInteger(-1);
                        if (Offset < 0 || W.payload_.isEmpty() || Offset > INT64_MAX - W.payload_.size())
                            return Invalid();
                        Q.offset = Offset;
                        Q.data = view(W.payload_);
                        Q.op = HC_SFTP_WRITE;
                    }
                    else
                    {
                        stages_.remove(Cursor);
                        Q.op = HC_SFTP_SYNC;
                        Q.flags = Action == 6 || !A.value(9).toBool(true);
                        auto Modified = A.value(8).toInteger(-1);
                        if (Action == 3 && Modified >= 0 && Modified <= UINT32_MAX)
                        {
                            Q.flags |= 8;
                            Q.mtime = uint32_t(Modified);
                        }
                    }
                }
                else if (Action == 4)
                    Q.op = HC_SFTP_MKDIR;
                else if (Action == 5)
                {
                    if (!matches(Path, A.value(1).toString(), A.value(5).toByteArray()))
                        return changed();
                    if (A.contains(6) && A.value(6).toInteger(-1) != Mode)
                        return changed();
                    Q.op = HC_SFTP_REMOVE;
                    Q.flags = A.value(4).toBool();
                }
                else
                    return Invalid();
            }
            else if (R.op_ == "fs.rename")
            {
                Other = decode(A.value(3).toString());
                if (R.operationId_.isEmpty() || Path == "/" || Other.isEmpty() || Other == "/" || aliases(Other) || Path == Other)
                    return Invalid();
                auto Expected = A.value(4).toByteArray();
                if (A.value(7).toBool() && Expected.isEmpty() && Path.endsWith(".hc-part"))
                {
                    wanted_ = A.value(5).toByteArray();
                    if (wanted_.size() != 64) return Invalid();
                    Q.op = HC_SFTP_PUBLISH;
                    Q.other = view(Other);
                    Q.entry = [](void *P, const HcSftpEntry *V) {
                        auto &F = *static_cast<FileRequest *>(P);
                        return F.add(*V, F.work_.request_.args_.value(3).toString());
                    };
                }
                else if (!matches(Path, A.value(1).toString(), A.value(5).toByteArray()))
                    return changed();
                else if (!matches(Other, A.value(3).toString(), Expected, true))
                {
                    if (!windows_ || !Expected.isEmpty() || !Path.isValidUtf8() || !Other.isValidUtf8() ||
                        Path.left(Path.lastIndexOf('/')) != Other.left(Other.lastIndexOf('/')) ||
                        QString::fromUtf8(Path).compare(QString::fromUtf8(Other), Qt::CaseInsensitive) != 0)
                        return changed();
                    // A case-insensitive alias is visible as an existing file. Both legs
                    // and the rollback must remain non-replacing, even on a sensitive share.
                    auto Temp = Path.left(Path.lastIndexOf('/') + 1) + ".hc-case-" + R.operationId_.toLatin1();
                    Q.op = HC_SFTP_RENAME;
                    Q.other = view(Temp);
                    auto Status = Api->file(Engine, &Q, &C);
                    if (Status == 6 || Status == 7)
                    {
                        W.Fail("save.publication-unconfirmed", E::Unavailable);
                        return true;
                    }
                    if (Status)
                        return changed();
                    Q.path = view(Temp);
                    Q.other = view(Other);
                    if (Api->file(Engine, &Q, &C))
                    {
                        Q.other = view(Path);
                        if (Api->file(Engine, &Q, &C))
                            W.Fail("save.publication-unconfirmed", E::Unavailable);
                        else
                            return changed();
                    }
                    else
                        W.Reply({{1, epoch_}});
                    return true;
                }
                else
                {
                    Q.other = view(Other);
                    Q.op = Expected.isEmpty() ? HC_SFTP_RENAME : HC_SFTP_REPLACE;
                }
            }
            else if (R.op_ == "fs.attrs")
            {
                auto Mode = A.value(3).toInteger(-1), Time = A.value(4).toInteger(-1);
                if (R.operationId_.isEmpty() || (Mode < 0 && Time < 0) || Mode > 07777 || Time > UINT32_MAX)
                    return Invalid();
                if (!matches(Path, A.value(1).toString(), A.value(5).toByteArray()))
                    return changed();
                Q.op = HC_SFTP_ATTR;
                if (Mode >= 0)
                {
                    Q.flags |= 4;
                    Q.mode = uint32_t(Mode);
                }
                if (Time >= 0)
                {
                    Q.flags |= 8;
                    Q.mtime = uint32_t(Time);
                }
            }
            else if (R.op_ == "fs.copy" || R.op_ == "fs.hash" || R.op_ == "view.lines")
            {
                bool Copy = R.op_ == "fs.copy";
                Other = decode(A.value(3).toString());
                if (Copy)
                {
                    Cursor = A.value(4).toString();
                    if (R.operationId_.isEmpty() || Epoch.isEmpty() || stages_.value(Cursor).first != Path ||
                        Other.isEmpty() || Other == Path)
                        return Invalid();
                    Q.cursor = stages_.value(Cursor).second;
                    Q.op = HC_SFTP_COPY;
                    Q.other = view(Other);
                }
                auto Source = Copy ? Other : Path;
                if (!matches(Source, A.value(Copy ? 3 : 1).toString(), A.value(5).toByteArray()))
                    return changed();
                const bool Lines = R.op_ == "view.lines";
                if (allowExec_ && (Copy || serverHash_ || Lines) && !windows_)
                {
                    auto Commands = C;
                    Commands.serviceContext = this;
                    Commands.serviceFiles = [](void *P) {
                        auto &F = *static_cast<FileRequest *>(P);
                        F.work_.TransferProgress();
                        F.yield_(true);
                    };
                    bool Uncertain = false;
                    auto exec = [&](QByteArray Command) {
                        HcSshBytes Out{};
                        uint32_t Code = UINT32_MAX;
                        if (Command.size() > 4096)
                            return QByteArray();
                        if (Api->exec(Engine, view(Command), &Commands, &Out, &Code) != HC_SSH_OK)
                        {
                            Uncertain = true;
                            return QByteArray();
                        }
                        if (Code)
                            return QByteArray();
                        return copy(Out);
                    };
                    auto Shell = exec("printf '%s' \"$0\"");
                    if (PosixShell(Shell))
                    {
                        if (Lines)
                            return CountViewLines(W, Path, exec, [&] {
                                return matches(Path, A.value(1).toString(), A.value(5).toByteArray());
                            });
                        if (Copy)
                        {
                            if (exec(Interruptible("cp -- " + Quote(Other) + " " + Quote(Path), "printf '%s' hc-ok")) == "hc-ok")
                            {
                                W.Reply({{1, epoch_}});
                                return true;
                            }
                            if (Uncertain || W.Cancelled())
                            {
                                W.Fail("copy.uncertain", E::Unavailable);
                                return false;
                            }
                        }
                        else
                        {
                            auto End = A.value(6).toInteger();
                            auto Hex =
                                exec(Interruptible(End > 0 ? "head -c " + QByteArray::number(End) + " < " + Quote(Path) + " | sha256sum"
                                                           : "sha256sum < " + Quote(Path)))
                                    .left(64);
                            if (Hex.size() == 64 && QByteArray::fromHex(Hex).toHex() == Hex)
                            {
                                W.Reply({{1, epoch_}, {2, Hex}});
                                return true;
                            }
                        }
                    }
                }
                if (!Copy)
                {
                    W.Fail("permission.unsupported", E::Unsupported);
                    return true;
                }
            }
            else
                return Invalid();
            int Status = Api->file(Engine, &Q, &C);
            if (Status == 3 && windows_ && Q.op == HC_SFTP_REMOVE && Type == 1 && !(Mode & 0222) &&
                A.value(7).toInteger() == 1 && matches(Path, A.value(1).toString(), A.value(5).toByteArray()) &&
                Type == 1 && !(Mode & 0222))
            {
                // Windows OpenSSH maps the read-only attribute to the absence of write bits.
                HcSftpRequest Attr = Q;
                Attr.op = HC_SFTP_ATTR;
                Attr.flags = 4;
                Attr.mode = (Mode & 0777) | 0200;
                auto Original = Mode & 0777;
                if (!Api->file(Engine, &Attr, &C))
                {
                    if (!matches(Path, A.value(1).toString(), A.value(5).toByteArray()) || Type != 1)
                        return changed();
                    Status = Api->file(Engine, &Q, &C);
                    if (Status && matches(Path, A.value(1).toString(), A.value(5).toByteArray()) && Type == 1)
                    {
                        Attr.mode = Original;
                        Api->file(Engine, &Attr, &C);
                    }
                }
            }
            if (W.Cancelled())
            {
                W.Fail("cancel", E::Cancelled);
                return false;
            }
            if (Status)
            {
                if (Status == 2)
                    W.Fail("file.missing", E::NotFound);
                else if (Status == 3)
                    W.Fail("save.denied", E::AccessDenied);
                else if (Status == 8)
                    W.Fail("permission.unsupported", E::Unsupported);
                else if (Status == 100)
                    W.Fail("save.changed", E::StaleRevision);
                else if (Status == 6 || Status == 7)
                {
                    W.Fail("link.failed");
                    return false;
                }
                else
                    W.Fail("file.failed", E::Internal);
                return true;
            }
            if (Q.op == HC_SFTP_CREATE)
            {
                Cursor = profiles::NewId();
                stages_.insert(Cursor, {Path, Q.cursor});
            }
            if (Q.op == HC_SFTP_LIST)
            {
                Cursor.clear();
                if (Q.cursor)
                {
                    Cursor = profiles::NewId();
                    cursors_.insert(Cursor, {Path, Q.cursor});
                }
                W.Event({{1, "fs.list"}, {2, entries_}});
            }
            if (Q.op == HC_SFTP_READ)
            {
                W.Progress({Kind::Open, W.number_, 1, Q.offset, Encode({{1, "file"}, {2, int(Q.count)}})});
                for (uint32_t I = 0; I < Q.count; I += MaxData)
                    W.Progress({Kind::Data, W.number_, 1, Q.offset + I, Buffer.sliced(I, std::min(MaxData, Q.count - I))});
                W.Progress({Kind::End, W.number_, 1, Q.offset + Q.count, Encode({})});
            }
            QCborMap Reply{{1, epoch_}, {2, Q.op == HC_SFTP_STAT ? entries_.first() : QCborValue(Cursor)}};
            if (Q.op == HC_SFTP_PUBLISH && !entries_.isEmpty()) Reply.insert(2, entries_.first());
            if (Q.op == HC_SFTP_STAT && A.value(8).toBool()) Reply.insert(4, parallel_);
            if (Q.op == HC_SFTP_SYNC && (Q.flags & 8))
                Reply.insert(3, 1);
            W.Reply(Reply);
            return true;
        }
    };
} // namespace hc::remote
