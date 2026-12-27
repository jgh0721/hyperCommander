#pragma once

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/remote/path/location.hpp"
#include "commonLibs/system/processInfo.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <qt_windows.h>
#include <optional>

namespace hc::settings
{
    // 셸 파싱 이름과 장치 이름은 CLI와 달리 검색 프로세스에서 받지 않는다.
    inline bool AbsoluteFolder(QString Path)
    {
        Path = QDir::fromNativeSeparators(Path);
        if (Path.isEmpty() || Path.contains(QChar::Null) || Path.trimmed() != Path
            || Path.contains('"') || Path.contains('*') || Path.contains('?') || Path.contains('|')
            || Path.contains('<') || Path.contains('>')) return false;
        for (const auto C : Path) if (C.unicode() < 32) return false;
        if (Path.startsWith("//")) {
            const auto Parts = Path.mid(2).split('/');
            if (Parts.size() < 2 || Parts[0].isEmpty() || Parts[0] == "." || Parts[1].isEmpty() || Path.contains(':')) return false;
        } else if (Path.size() < 3 || !Path[0].isLetter() || Path[0].unicode() > 127
            || Path.mid(1,2) != ":/" || Path.indexOf(':',2) >= 0) return false;
        const auto Parts = Path.split('/');
        return !Parts.contains("..") && !Parts.contains(".");
    }

    // 다른 PC의 폴더는 hc 주소 그대로 주고받는다. 로컬 절대 경로로 바꾸기 전에 이 함수로 가른다.
    inline bool PeerFolder(const QString& Path)
    {
        if (!Path.startsWith("hc://")) return false;
        const auto At = remote::Parse(Path);
        return At && At->nesting_.empty() && remote::Uri(*At) == Path;
    }

    inline bool ChildName(const QString& Name)
    {
        if (Name.isEmpty() || Name == "." || Name == ".." || Name.endsWith('.') || Name.endsWith(' ')) return false;
        for (const auto C : Name)
            if (C.unicode() < 32 || QStringView(u"/\\:*?\"<>|").contains(C)) return false;
        return true;
    }

    inline QString NearestFolder(QString Path)
    {
        Path = QDir::fromNativeSeparators(Path);
        if (!AbsoluteFolder(Path)) return {};
        Path = QDir::cleanPath(Path);
        while (!QFileInfo(Path).isDir()) {
            const auto Parent = QFileInfo(Path).absolutePath();
            if (Parent == Path || !AbsoluteFolder(Parent)) return {};
            Path = Parent;
        }
        return Path;
    }

    // 다른 PC의 파일은 여기서 확인하지 않는다. 압축 안이면 압축 파일이 있는 폴더까지만 남긴다.
    inline QString PeerScope(const QString& Location)
    {
        const auto At = remote::Parse(Location);
        if (!Location.startsWith("hc://") || !At) return {};
        if (At->nesting_.empty()) return remote::Uri(*At);
        const auto Folder = remote::Parent({storage::LocatorKind::Plugin,At->root_});
        return Folder ? remote::Uri(*Folder) : QString{};
    }

    inline QStringList SearchArguments(const QString& Root, const QString& Config, const QString& Location)
    {
        const auto Scope = Location.startsWith("hc://") ? PeerScope(Location) : NearestFolder(Location);
        // 명시적인 빈 범위는 이전 검색의 범위까지 해제한다. 무인자 실행과 구별한다.
        QStringList Args = Scope.isEmpty() ? QStringList{"--scope="} : QStringList{"--scope", Scope};
        if (QDir(Root) != QDir(Config)) Args << "--config-dir" << Config;
        return Args;
    }

    struct OpenRequest {
        QString folder_, cursor_, page_;
        bool newTab_ = true;
        QString id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);

        QString mediaFile_;

        bool Valid() const
        {
            if (QUuid(id_).isNull()) return false;
            if (!mediaFile_.isEmpty()) {
                const auto Path = QDir::fromNativeSeparators(mediaFile_);
                return folder_.isEmpty() && cursor_.isEmpty() && page_.isEmpty() && newTab_
                    && AbsoluteFolder(Path) && ChildName(Path.section('/', -1))
                    && (!Path.startsWith("//") || Path.count('/') >= 4);
            }
            if (folder_.isEmpty()) return cursor_.isEmpty() && newTab_
                && (page_.isEmpty() || page_ == "fileIndex" || page_ == "theme" || page_ == "addPc");
            return page_.isEmpty() && (PeerFolder(folder_) || AbsoluteFolder(folder_)) && (cursor_.isEmpty() || ChildName(cursor_));
        }

        QJsonArray Paths() const
        {
            if (folder_.isEmpty()) return {};
            QJsonObject Entry{{"side","active"},{"path",folder_},{"newTab",newTab_}};
            if (!cursor_.isEmpty()) Entry["cursor"] = cursor_;
            return {Entry};
        }

        QByteArray Encode() const
        {
            QJsonObject Object{{"version",1},{"id",id_},{"paths",Paths()},{"show",true}};
            if (!page_.isEmpty()) Object["page"] = page_;
            if (!mediaFile_.isEmpty()) {
                // 기존 수신기가 모르는 필드를 무시하고 창만 연 뒤 성공을 반환하지 않게 한다.
                Object["version"] = 2;
                Object["mediaFile"] = mediaFile_;
            }
            return QJsonDocument(Object).toJson(QJsonDocument::Compact) + '\n';
        }

        static std::optional<OpenRequest> Decode(const QByteArray& Bytes)
        {
            if (Bytes.size() > 262144) return {};
            const auto Object = QJsonDocument::fromJson(Bytes).object();
            const auto Paths = Object["paths"].toArray();
            const bool Media = Object.contains("mediaFile");
            if (Media && (Object["mediaFile"].toString().isEmpty() || Object.contains("page"))) return {};
            if (Object["version"] != QJsonValue(Media ? 2 : 1) || Object["show"] != QJsonValue(true)
                || !Object["paths"].isArray() || Paths.size() > 1
                || (Object.contains("page") && !Object["page"].isString())) return {};
            OpenRequest Request;
            Request.id_ = Object["id"].toString();
            Request.mediaFile_ = Object["mediaFile"].toString();
            Request.page_ = Object["page"].toString();
            if (!Paths.isEmpty()) {
                const auto Item = Paths.first().toObject();
                if (Item["side"] != "active" || Item["path"].toString().isEmpty()
                    || (Item.contains("cursor") && !Item["cursor"].isString())
                    || (Item.contains("newTab") && !Item["newTab"].isBool())) return {};
                Request.folder_ = Item["path"].toString();
                Request.cursor_ = Item["cursor"].toString();
                Request.newTab_ = Item["newTab"].toBool(true);
            }
            if (!Request.Valid()) return {};
            return Request;
        }
    };

    // 기존 singleInstance 잠금과 무관하다. 설정 폴더를 공유하는 서로 다른 설치도 구분한다.
    inline QString OpenScope(const QString& Root, const QString& Config)
    {
        const auto Path = [](const QString& Value) {
            const QFileInfo Info(Value);
            const auto Resolved = Info.canonicalFilePath();
            return QDir::cleanPath(Resolved.isEmpty() ? Info.absoluteFilePath() : Resolved).toCaseFolded();
        };
        DWORD Session;
        const auto Sid = QString::fromStdWString(system::CurrentUserSid());
        if (Root.isEmpty() || Config.isEmpty() || Sid.isEmpty() || !ProcessIdToSessionId(GetCurrentProcessId(), &Session)) return {};
        const QJsonArray Parts{Path(Root), Path(Config), Sid, qint64(Session)};
        return "HC-Open-" + QString::fromLatin1(crypto::Sha256::Hash(QJsonDocument(Parts).toJson(QJsonDocument::Compact)).toHex());
    }

    inline QString OpenAddress(const QString& Scope, DWORD Pid)
    {
        return Scope + "-" + QString::number(Pid);
    }
}
