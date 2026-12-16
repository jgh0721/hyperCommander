#include "stdafx.h"
#include "componentManager.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "componentCatalog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTimer>
#include <QtEndian>
#include <windows.h>
#include <wintrust.h>
#include <softpub.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComponents,"hc.Components")

namespace hc::components
{
    namespace {
        using namespace document::epub::detail;
        QByteArray hash(QByteArrayView Bytes) { return QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256).toHex(); }
        bool digest(const QJsonValue& V)
        {
            const auto B=V.toString().toLatin1();
            return B.size()==64 && QByteArray::fromHex(B).toHex()==B;
        }
        bool validName(const QString& Name)
        {
            static const QRegularExpression Device(R"(^(?:con|prn|aux|nul|com[0-9¹²³]|lpt[0-9¹²³])(?:\.|$))",
                QRegularExpression::CaseInsensitiveOption);
            for (const auto& Part : Name.split('/')) {
                if (Part.isEmpty() || Part.endsWith(' ') || Part.endsWith('.') || Device.match(Part).hasMatch()) return false;
                for (const auto C : Part) if (C.unicode()<32 || QStringLiteral("\\:*?\"<>|").contains(C)) return false;
            }
            return true;
        }
        bool plain(const QString& Path)
        {
            const DWORD Attr=GetFileAttributesW(Path.toStdWString().c_str());
            return Attr!=INVALID_FILE_ATTRIBUTES && !(Attr&FILE_ATTRIBUTE_REPARSE_POINT);
        }
        bool plainParents(const QString& Path)
        {
            auto Current=QFileInfo(Path).absoluteFilePath();
            while (!Current.isEmpty()) {
                if (!plain(Current)) return false;
                const auto Parent=QFileInfo(Current).absolutePath();
                if (Parent==Current) break;
                Current=Parent;
            }
            return true;
        }
        bool signedBy(HANDLE File,const QString& Name,const QByteArray& Thumb)
        {
            const auto Native=QDir::toNativeSeparators(Name).toStdWString();
            WINTRUST_FILE_INFO Info{sizeof(Info)};
            Info.hFile=File;
            Info.pcwszFilePath=Native.c_str();
            WINTRUST_DATA Data{sizeof(Data)};
            Data.dwUIChoice=WTD_UI_NONE;
            Data.fdwRevocationChecks=WTD_REVOKE_WHOLECHAIN;
            Data.dwUnionChoice=WTD_CHOICE_FILE;
            Data.pFile=&Info;
            Data.dwStateAction=WTD_STATEACTION_VERIFY;
            Data.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL|WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
            GUID Action=WINTRUST_ACTION_GENERIC_VERIFY_V2;
            const auto Close=qScopeGuard([&] {
                Data.dwStateAction=WTD_STATEACTION_CLOSE;
                WinVerifyTrust(nullptr,&Action,&Data);
            });
            if (WinVerifyTrust(nullptr,&Action,&Data)!=ERROR_SUCCESS) return false;
            const auto Provider=WTHelperProvDataFromStateData(Data.hWVTStateData);
            const auto Signer=Provider ? WTHelperGetProvSignerFromChain(Provider,0,FALSE,0) : nullptr;
            if (!Signer || !Signer->csCertChain || !Signer->pasCertChain[0].pCert) return false;
            QByteArray Digest(32,0);
            DWORD Size=32;
            return CertGetCertificateContextProperty(Signer->pasCertChain[0].pCert,CERT_SHA256_HASH_PROP_ID,Digest.data(),&Size)
                && Size==32 && Thumb==Digest.toHex();
        }
        struct Locks {
            QList<HANDLE> files_;
            ~Locks() { for (auto File : files_) CloseHandle(File); }
        };
        QString download(const QUrl& Url, int Limit, QByteArray& Out, std::stop_token Stop,
            const std::function<void(qint64,qint64)>& Progress)
        {
            QNetworkAccessManager Manager;
            QNetworkRequest Request(Url);
            Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
            Request.setTransferTimeout(30000);
            auto* Reply=Manager.get(Request);
            Reply->setReadBufferSize(256*1024);
            QEventLoop Loop;
            QTimer Tick;
            QDeadlineTimer Deadline(120000);
            auto Drain=[&] {
                Out+=Reply->read(Limit+1-Out.size());
                if (Progress) Progress(Out.size(),Reply->header(QNetworkRequest::ContentLengthHeader).toLongLong());
                if (Out.size()>Limit || Stop.stop_requested()) Reply->abort();
            };
            QObject::connect(&Tick,&QTimer::timeout,&Loop,[&] {
                if (Stop.stop_requested() || Deadline.hasExpired()) Reply->abort();
            });
            QObject::connect(Reply,&QNetworkReply::readyRead,&Loop,Drain);
            QObject::connect(Reply,&QNetworkReply::finished,&Loop,&QEventLoop::quit);
            Tick.start(50);
            if (!Reply->isFinished()) Loop.exec();
            if (Reply->bytesAvailable() && Out.size()<=Limit) Drain();
            if (Stop.stop_requested()) return "component-cancelled";
            if (Deadline.hasExpired()) return "component-timeout";
            if (Reply->error()!=QNetworkReply::NoError || Reply->attribute(QNetworkRequest::RedirectionTargetAttribute).isValid()
                || Out.size()>Limit || Out.isEmpty()) return "component-download";
            return {};
        }
    }

    ComponentManager::ComponentManager(Id Component,const QString& Libraries)
        : libraries_(Libraries.isEmpty() ? QCoreApplication::applicationDirPath()+"/Libs" : QDir::cleanPath(Libraries))
    {
        const auto Name=Component==Id::ExifTool ? "ExifTool" : Component==Id::XmpToolkit ? "XMPToolkit" : "Chromaprint";
        for (const auto& Row : QJsonDocument::fromJson(Catalog).array())
            if (Row.toObject()["id"]==Name) pin_=Row.toObject();
    }
#ifdef HC_COMPONENT_TEST
    void ComponentManager::InjectFixture(QJsonObject Manifest)
    {
        if (!QUrl(Manifest["url"].toString()).isLocalFile() || Manifest["id"]!=pin_["id"]) return;
        pin_=Manifest;
        fixture_=true;
    }
#endif
    QString ComponentManager::Directory() const { return QDir(libraries_).filePath(pin_["id"].toString()); }
    QString ComponentManager::Version() const { return pin_["version"].toString(); }
    bool ComponentManager::Published() const
    {
        const auto Url=QUrl(pin_["url"].toString());
        const auto Files=pin_["files"].toObject();
        const auto Entry=pin_["entry"].toString();
        const auto Limit=pin_["maxBytes"].toInt();
        if (pin_.isEmpty() || !QDir::isAbsolutePath(libraries_) || !Url.isValid() || Version().isEmpty() ||
            pin_["arch"]!="x64" || pin_["abi"].toInt()!=1 || Limit<1 || Limit>(64<<20) ||
            !(fixture_ ? Url.isLocalFile() && Url.host().isEmpty() : Url.scheme()=="https" && !Url.host().isEmpty()) ||
            !digest(pin_["archive"]) || !Files.contains(Entry) ||
            ((!fixture_ || !pin_["signer"].toString().isEmpty()) && !digest(pin_["signer"]))) return false;
        if (!fixture_ && (Version().contains('<') || Url.path(QUrl::FullyDecoded).contains('<'))) return false;
        for (const auto& Notice : pin_["notices"].toArray()) if (!Files.contains(Notice.toString())) return false;
        QSet<QString> Names;
        for (auto It=Files.cbegin(); It!=Files.cend(); ++It) {
            if (!validName(It.key()) || !digest(It.value()) || Names.contains(It.key().toCaseFolded())) return false;
            Names.insert(It.key().toCaseFolded());
        }
        return true;
    }

    Lease ComponentManager::verify(const QString& Folder,QString* Error) const
    {
        auto Fail=[&](const QString& Code) { if (Error) *Error=Code; return Lease{}; };
        if (!Published() || !plainParents(Folder)) return Fail("component-path");
        auto Lock=std::make_shared<Locks>();
        const auto Root=CreateFileW(Folder.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        if (Root==INVALID_HANDLE_VALUE) return Fail("component-locked");
        Lock->files_.append(Root);
        auto Files=pin_["files"].toObject();
        const auto Entry=pin_["entry"].toString();
        const auto Signer=pin_["signer"].toString().toLatin1();
        QDirIterator Items(Folder,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
        while (Items.hasNext()) {
            const auto Name=Items.next();
            const auto Relative=QDir(Folder).relativeFilePath(Name);
            if (!plain(Name) || !validName(Relative)) return Fail("component-path");
            const bool Directory=Items.fileInfo().isDir();
            const auto File=CreateFileW(Name.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | (Directory ? FILE_FLAG_BACKUP_SEMANTICS : 0),nullptr);
            if (File==INVALID_HANDLE_VALUE) return Fail("component-locked");
            Lock->files_.append(File);
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!GetFileInformationByHandle(File,&Info) || (Info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) return Fail("component-path");
            if (Directory) continue;
            if (Info.nNumberOfLinks!=1 || !Files.contains(Relative) || Info.nFileSizeHigh || Info.nFileSizeLow>(64<<20))
                return Fail("component-file");
            QByteArray Data(Info.nFileSizeLow,Qt::Uninitialized);
            DWORD Read{};
            if (!ReadFile(File,Data.data(),Info.nFileSizeLow,&Read,nullptr) || Read!=Info.nFileSizeLow ||
                hash(Data)!=Files.take(Relative).toString().toLatin1()) return Fail("component-file-hash");
            if (Relative==Entry) {
                if (!Signer.isEmpty() && !signedBy(File,Name,Signer)) return Fail("component-signature");
                if (!fixture_) {
                    const auto Pe=Data.size()>=64 ? qFromLittleEndian<quint32>(Data.data()+60) : 0u;
                    if (!Data.startsWith("MZ") || Pe<64 || Pe>Data.size()-6 ||
                        Data.mid(Pe,6)!=QByteArray::fromHex("504500006486")) return Fail("component-architecture");
                }
            }
        }
        if (!Files.isEmpty()) return Fail("component-missing");
        return {QDir(Folder).filePath(Entry),Lock};
    }

    Lease ComponentManager::Acquire() const
    {
        if (!Published()) return {};
        return verify(Directory());
    }

    QString ComponentManager::discard(const QString& Folder) const
    {
        // No recursive deletion of foreign content. Refuse modified installations.
        if (!QFileInfo::exists(Folder)) return {};
        if (!verify(Folder)) return "component-unrecognized";
        return QDir(Folder).removeRecursively() ? QString() : "component-locked";
    }
    QString ComponentManager::recoverLocked() const
    {
        const auto Final=Directory(), Old=Final+".previous";
        if (!QFileInfo::exists(Old)) return {};
        if (!plainParents(Old)) return "component-path";
        if (!QFileInfo::exists(Final)) return QDir().rename(Old,Final) ? QString() : "component-restore";
        if (!verify(Final)) return "component-conflict";
        return discard(Old);
    }
    QString ComponentManager::Recover() const
    {
        if (!Published() || !plainParents(libraries_)) return "component-unavailable";
        QLockFile Guard(Directory()+".lock");
        Guard.setStaleLockTime(0);
        if (!Guard.tryLock(0)) return "component-locked";
        return recoverLocked();
    }
    QString ComponentManager::Remove() const
    {
        if (!Published() || !plainParents(libraries_)) return "component-unavailable";
        QLockFile Guard(Directory()+".lock");
        Guard.setStaleLockTime(0);
        if (!Guard.tryLock(0)) return "component-locked";
        const auto Code=recoverLocked();
        if (!Code.isEmpty()) return Code;
        const auto Final=Directory();
        if (!verify(Final)) return "component-unrecognized";
        if (!QDir().rename(Final,Final+".previous")) return "component-locked";
        return discard(Final+".previous");
    }

    QString ComponentManager::Install(bool Consent,std::stop_token Stop,const std::function<void(qint64,qint64)>& Progress) const
    {
        if (!Consent) return "component-consent";
        if (!Published()) return "component-unpublished";
        if (Stop.stop_requested()) return "component-cancelled";
        if (!QDir().mkpath(libraries_) || !plainParents(libraries_)) return "component-change-location";
        const auto Final=Directory(), Old=Final+".previous";
        QLockFile Guard(Final+".lock");
        Guard.setStaleLockTime(0);
        if (!Guard.tryLock(0)) return Guard.error()==QLockFile::LockFailedError ? "component-locked" : "component-change-location";
        const auto Recover=recoverLocked();
        if (!Recover.isEmpty()) return Recover;
        QByteArray Bytes;
        const auto Code=download(QUrl(pin_["url"].toString()),pin_["maxBytes"].toInt(),Bytes,Stop,Progress);
        if (!Code.isEmpty()) return Code;
        if (hash(Bytes)!=pin_["archive"].toString().toLatin1()) return "component-hash";
        QTemporaryDir Stage(Final+".incoming-XXXXXX");
        if (!Stage.isValid() || !plainParents(Stage.path())) return "component-change-location";
        const auto Prefix=pin_["prefix"].toString();
        try {
            Archive Zip(Bytes,[&] { return Stop.stop_requested(); },64<<20,ZipMode::General);
            auto Files=pin_["files"].toObject();
            for (const auto& E : Zip.Entries()) {
                if (Stop.stop_requested()) return "component-cancelled";
                if (!validName(E.path_) || (qFromLittleEndian<quint32>(E.central_.data()+38)&FILE_ATTRIBUTE_REPARSE_POINT))
                    return "component-path";
                if (E.directory_) continue;
                if (!E.path_.startsWith(Prefix)) return "component-path";
                auto Relative=E.path_.mid(Prefix.size());
                if (Relative==pin_["source"].toString()) Relative=pin_["entry"].toString();
                if (!Files.contains(Relative)) return "component-file";
                const auto Data=Zip.Read(E.path_);
                if (hash(Data)!=Files.take(Relative).toString().toLatin1()) return "component-file-hash";
                const auto Name=Stage.filePath(Relative);
                QFile File(Name);
                if (!QDir().mkpath(QFileInfo(Name).absolutePath()) || !plainParents(QFileInfo(Name).absolutePath()) ||
                    !File.open(QIODevice::WriteOnly|QIODevice::NewOnly) || File.write(Data)!=Data.size() || !File.flush())
                    return "component-write";
            }
            if (!Files.isEmpty()) return "component-missing";
        } catch (const Rejected&) {
            return Stop.stop_requested() ? "component-cancelled" : "component-zip";
        }
        QString Error;
        if (!verify(Stage.path(),&Error)) return Error;
        if (Stop.stop_requested()) return "component-cancelled";
        const bool Existing=QFileInfo::exists(Final);
        if (Existing) {
            if (!verify(Final)) return "component-unrecognized";
            if (!QDir().rename(Final,Old)) return "component-locked";
        }
        if (!QDir().rename(Stage.path(),Final)) {
            if (Existing) QDir().rename(Old,Final);
            return "component-publish";
        }
        Stage.setAutoRemove(false);
        return discard(Old);
    }
}
