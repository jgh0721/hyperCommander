#pragma once
#include "commonLibs/remote/interaction/answer.hpp"
#include "commonLibs/remote/ipc/identity.hpp"
#include <QDateTime>
#include <QFile>
#include <QJsonObject>
#include <QLockFile>
#include <QMessageAuthenticationCode>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <aclapi.h>
#include <wincrypt.h>

namespace hc::remote
{
    struct Secret
    {
        QByteArray bytes_;
        Secret() = default;
        Secret(const Secret &) = delete;
        Secret &operator=(const Secret &) = delete;
        ~Secret() { Frame::Wipe(bytes_); }
        void Set(QByteArrayView Value)
        {
            Frame::Wipe(bytes_);
            bytes_ = QByteArray(Value.data(), Value.size());
        }
    };
    enum class Trust
    {
        Unknown,
        Known,
        Changed,
        Revoked,
        Failure
    };
    class Store
    {
        QString base_, user_;
        bool ready_ = false;
        static bool directory(const QString &Path)
        {
            if (!QDir().mkpath(QFileInfo(Path).absolutePath()))
                return false;
            auto Sid = ipc::Identity(GetCurrentProcess()).split(':').first();
            if (Sid.isEmpty())
                return false;
            auto Sddl = QString("D:P(A;OICI;FA;;;%1)").arg(QString::fromLatin1(Sid)).toStdWString();
            SECURITY_ATTRIBUTES A{sizeof A, nullptr, FALSE};
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &A.lpSecurityDescriptor,
                                                                      nullptr))
                return false;
            auto Free = qScopeGuard([&] { LocalFree(A.lpSecurityDescriptor); });
            auto Dir = QDir::toNativeSeparators(Path).toStdWString();
            if (!CreateDirectoryW(Dir.c_str(), &A) && GetLastError() != ERROR_ALREADY_EXISTS)
                return false;
            if (GetFileAttributesW(Dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
                return false;
            BOOL Present = FALSE, Defaulted = FALSE;
            PACL Acl = nullptr;
            return GetSecurityDescriptorDacl(A.lpSecurityDescriptor, &Present, &Acl, &Defaulted) && Present && Acl &&
                   SetNamedSecurityInfoW(Dir.data(), SE_FILE_OBJECT,
                                         DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                         Acl, nullptr) == ERROR_SUCCESS;
        }
        static bool read(const QString &Path, QByteArray &Data)
        {
            if (Path.isEmpty())
                return true;
            QFile F(Path);
            if (!F.exists())
                return true;
            if (QFileInfo(F).isSymLink() || !F.open(QIODevice::ReadOnly) || F.size() > 4194304)
                return false;
            Data = F.readAll();
            return F.error() == QFileDevice::NoError;
        }
        static bool save(const QString &Path, const QByteArray &Data)
        {
            if (Data.size() > 4194304 || QFileInfo(Path).isSymLink())
                return false;
            QSaveFile F(Path);
            F.setDirectWriteFallback(false);
            return F.open(QIODevice::WriteOnly) && F.write(Data) == Data.size() && F.commit();
        }
        static bool matches(QByteArray Patterns, const QByteArray &Host)
        {
            if (Patterns.startsWith("|1|"))
            {
                auto P = Patterns.split('|');
                if (P.size() != 4)
                    return false;
                auto Salt = QByteArray::fromBase64(P[2]);
                return Salt.size() == 20 && QMessageAuthenticationCode::hash(Host, Salt, QCryptographicHash::Sha1) ==
                                                QByteArray::fromBase64(P[3]);
            }
            bool Found = false;
            for (auto Pattern : Patterns.split(','))
            {
                bool Exclude = Pattern.startsWith('!');
                if (Exclude)
                    Pattern.remove(0, 1);
                bool Match = Pattern.toLower() == Host;
                if (!Match && (Pattern.contains('*') || Pattern.contains('?')))
                {
                    auto Regex =
                        QRegularExpression::escape(QString::fromUtf8(Pattern)).replace("\\*", ".*").replace("\\?", ".");
                    Match = QRegularExpression(QRegularExpression::anchoredPattern(Regex),
                                               QRegularExpression::CaseInsensitiveOption)
                                .match(QString::fromUtf8(Host))
                                .hasMatch();
                }
                if (Match && Exclude)
                    return false;
                Found |= Match;
            }
            return Found;
        }

      public:
        explicit Store(const QString &Config)
        {
#if HC_REMOTE_FIXTURE
            base_ = Config + "/private/remote";
            user_ = Config + "/user_known_hosts";
#else
            auto Root = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
            if (Root.isEmpty())
                return;
            base_ = Root + "/HyperCommander/" + ipc::Digest({ipc::Canonical(Config)}) + "/remote";
            user_ = QDir::homePath() + "/.ssh/known_hosts";
#endif
            ready_ = directory(base_);
        }
        static QByteArray Binding(const QJsonObject &I, const QString &Purpose, const QString &Key)
        {
            return QJsonDocument(QJsonArray{1, I["id"], I["host"].toString().toLower(), I["port"], I["user"], Purpose, Key})
                .toJson(QJsonDocument::Compact);
        }
        bool SecretFile(const QByteArray &Binding, Secret &Value, bool Write)
        {
            if (!ready_ || Binding.size() > 65536)
                return false;
            auto Path = base_ + "/secrets.v1";
            QLockFile Lock(Path + ".lock");
            if (!Lock.tryLock(1000))
                return false;
            QByteArray Data;
            if (!read(Path, Data))
                return false;
            QJsonObject Root;
            if (Data.isEmpty())
                Root["version"] = 1;
            else
                Root = QJsonDocument::fromJson(Data).object();
            if (Root["version"] != 1)
                return false;
            auto Id = QString::fromLatin1(crypto::Sha256::Hash(Binding).toHex());
            Secret Input;
            DATA_BLOB Output{};
            auto Clean = qScopeGuard([&] {
                if (Output.pbData)
                {
                    SecureZeroMemory(Output.pbData, Output.cbData);
                    LocalFree(Output.pbData);
                }
            });
            if (Write)
            {
                if (Value.bytes_.isEmpty() || Value.bytes_.size() > MaxSecret)
                    return false;
                Input.bytes_.reserve(Binding.size() + 1 + Value.bytes_.size());
                Input.bytes_ += Binding;
                Input.bytes_ += '\0';
                Input.bytes_ += Value.bytes_;
                DATA_BLOB Plain{DWORD(Input.bytes_.size()), reinterpret_cast<BYTE *>(Input.bytes_.data())};
                if (!CryptProtectData(&Plain, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))
                    return false;
                Root[Id] = QString::fromLatin1(
                    QByteArray::fromRawData(reinterpret_cast<char *>(Output.pbData), Output.cbData).toBase64());
                return save(Path, QJsonDocument(Root).toJson(QJsonDocument::Compact));
            }
            auto Cipher = QByteArray::fromBase64(Root[Id].toString().toLatin1());
            if (Cipher.isEmpty())
                return false;
            DATA_BLOB Blob{DWORD(Cipher.size()), reinterpret_cast<BYTE *>(Cipher.data())};
            if (!CryptUnprotectData(&Blob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))
                return false;
            auto Plain = QByteArrayView(reinterpret_cast<char *>(Output.pbData), Output.cbData);
            if (!Plain.startsWith(Binding + '\0') || Plain.size() <= Binding.size() + 1 ||
                Plain.size() > Binding.size() + 1 + MaxSecret)
                return false;
            Value.Set(Plain.sliced(Binding.size() + 1));
            return true;
        }
        static QByteArray Host(const QJsonObject &I)
        {
            auto Name = I["host"].toString().toLower().toUtf8();
            int Port = I["port"].toInt();
            return Port == 22 ? Name : "[" + Name + "]:" + QByteArray::number(Port);
        }
        static QString Pin(const QByteArray &Key)
        {
            return "SHA256:" +
                   QString::fromLatin1(
                       crypto::Sha256::Hash(QByteArray::fromBase64(Key)).toBase64(QByteArray::OmitTrailingEquals));
        }
        struct Record
        {
            QByteArray type_, key_;
            bool revoked_;
            int source_;
            qint64 time_;
        };
        bool records(QByteArray Host, QList<Record> &Out, bool Forget = false, QByteArray *Product = nullptr)
        {
            auto Path = base_ + "/known_hosts";
            for (auto File : {user_, Path})
            {
                QByteArray Data, Kept;
                if (!read(File, Data))
                    return false;
                if (Product && File == Path)
                    *Product = Data;
                for (auto Line : Data.split('\n'))
                {
                    auto Parts = Line.simplified().split(' ');
                    auto Marker = Parts.first().startsWith('@') ? Parts.takeFirst() : QByteArray();
                    if (!Parts.isEmpty() && !Parts.first().startsWith('#') && matches(Parts.first(), Host) &&
                        Marker != "@cert-authority")
                    {
                        if (Parts.size() < 3 || (!Marker.isEmpty() && Marker != "@revoked"))
                            return false;
                        bool Revoked = Marker == "@revoked";
                        Out.append({Parts[1], Parts[2], Revoked, File == Path ? 1 : 2,
                                    File == Path ? Parts.value(3).toLongLong() : 0});
                        if (Forget && File == Path && !Revoked)
                            continue;
                    }
                    if (!Line.isEmpty())
                        Kept += Line + '\n';
                }
                if (Forget && File == Path && Kept != Data && !save(File, Kept))
                    return false;
            }
            return true;
        }
        bool TrustInfo(const QByteArray &Host, QCborMap &Result, bool Forget, QByteArray *Preferred = nullptr)
        {
            QLockFile Lock(base_ + "/known_hosts.lock");
            QList<Record> Rows;
            if (!ready_ || !Lock.tryLock(1000) || !records(Host, Rows, Forget))
                return false;
            QCborArray List;
            QList<QByteArray> Types;
            int Local = 0, User = 0;
            for (auto &R : Rows)
            {
                if (R.revoked_)
                    continue;
                (R.source_ == 1 ? Local : User)++;
                if (List.size() >= 1024)
                    return false;
                List.append(QCborMap{{1, QString::fromLatin1(R.type_)}, {2, Pin(R.key_)}, {3, R.time_}, {4, R.source_}});
                auto Type = R.type_;
                if (Type == "ssh-rsa")
                    Type = "rsa-sha2-512,rsa-sha2-256";
                else if (Type != "ssh-ed25519" && Type != "ecdsa-sha2-nistp256" && Type != "ecdsa-sha2-nistp384" &&
                         Type != "ecdsa-sha2-nistp521")
                    continue;
                if (!Types.contains(Type))
                    Types.append(Type);
            }
            if (Preferred)
                *Preferred = Types.join(',');
            Result = Forget ? QCborMap{{1, Local}, {2, User}} : QCborMap{{1, List}};
            return true;
        }
        Trust Check(QByteArray Host, QByteArray Type, QByteArray Key, bool Save, QString &Old, int *Source = nullptr)
        {
            if (!ready_ || Type.contains("cert-") || Host.isEmpty() || Key.isEmpty())
                return Trust::Failure;
            auto Path = base_ + "/known_hosts";
            QLockFile Lock(Path + ".lock");
            QByteArray Product;
            QList<Record> Rows;
            if (!Lock.tryLock(1000) || !records(Host, Rows, false, &Product))
                return Trust::Failure;
            bool Exact = false, Conflict = false;
            for (auto &R : Rows)
            {
                bool Same = R.type_ == Type && R.key_ == Key;
                if (R.revoked_ && Same)
                    return Trust::Revoked;
                if (R.revoked_)
                    continue;
                Exact |= Same;
                if (!Same && (Old.isEmpty() || R.type_ == Type))
                {
                    Old = Pin(R.key_);
                    if (Source)
                        *Source = R.source_;
                    Conflict |= R.type_ == Type;
                }
            }
            if (Conflict || (!Exact && !Old.isEmpty()))
                return Trust::Changed;
            if (Exact)
                return Trust::Known;
            if (!Save)
                return Trust::Unknown;
            if (!Product.isEmpty() && !Product.endsWith('\n'))
                Product += '\n';
            return save(Path, Product + Host + ' ' + Type + ' ' + Key + ' ' +
                                  QByteArray::number(QDateTime::currentSecsSinceEpoch()) + '\n')
                       ? Trust::Known
                       : Trust::Failure;
        }
        bool Secrets(const QString &Id, const QString &Purpose, bool Forget, QCborMap &Reply)
        {
            auto Path = base_ + "/secrets.v1";
            QLockFile Lock(Path + ".lock");
            QByteArray Data;
            if (!ready_ || !Lock.tryLock(1000) || !read(Path, Data))
                return false;
            QJsonObject Root = QJsonDocument::fromJson(Data).object();
            if (!Data.isEmpty() && Root["version"] != 1)
                return false;
            QCborArray Items;
            int Count = 0;
            for (auto Key : Root.keys())
            {
                if (Key == "version")
                    continue;
                auto Cipher = QByteArray::fromBase64(Root[Key].toString().toLatin1());
                DATA_BLOB Blob{DWORD(Cipher.size()), reinterpret_cast<BYTE *>(Cipher.data())}, Output{};
                if (!CryptUnprotectData(&Blob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output))
                    return false;
                auto Clean = qScopeGuard([&] {
                    SecureZeroMemory(Output.pbData, Output.cbData);
                    LocalFree(Output.pbData);
                });
                auto Plain = QByteArrayView(reinterpret_cast<char *>(Output.pbData), Output.cbData);
                auto End = Plain.indexOf('\0');
                if (End < 0)
                    return false;
                auto B = QJsonDocument::fromJson(Plain.first(End).toByteArray()).array();
                if (B.size() != 7 || B.at(1).toString() != Id)
                    continue;
                auto Kind = B.at(5).toString();
                if ((Kind != "password" && Kind != "passphrase") || (!Purpose.isEmpty() && Kind != Purpose))
                    continue;
                if (!Items.contains(Kind))
                    Items.append(Kind);
                if (Forget)
                {
                    Root.remove(Key);
                    ++Count;
                }
            }
            Reply = Forget ? QCborMap{{1, Count}} : QCborMap{{1, Items}};
            return !Count || save(Path, QJsonDocument(Root).toJson(QJsonDocument::Compact));
        }
    };
} // namespace hc::remote
