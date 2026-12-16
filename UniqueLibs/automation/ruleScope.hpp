#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/fileBatchOperations.hpp"
/// 공통 라이브러리
#include "commonLibs/meta/journalStore.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QJsonDocument>

namespace hc::rules
{
    inline QByteArray fingerprint(const QJsonObject& Data)
    {
        return QCryptographicHash::hash(QJsonDocument(Data).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
    }

    inline bool relative(const QString& Name)
    {
        if (Name.size()>32000 || Name.contains('\\')) return false;
        for (const auto& Part : Name.split('/')) {
            if (!filetools::NameError(Part).isEmpty() ||
                (!Part.startsWith('.') && !filetools::NameError(Part.section('.',0,0).trimmed()).isEmpty())) return false;
        }
        return true;
    }

    // Hold each existing ancestor without FILE_SHARE_DELETE while opening the
    // next component. Never follow a junction, even above the approved root.
    class Scope
    {
    public:
        QByteArray Directory(QString Path, bool Missing = false)
        {
            Path = QDir::fromNativeSeparators(Path);
            if (!filetools::NativeFolder(Path) || Path != QDir::cleanPath(Path)) return {};
            const auto Share = meta::NetworkShare(Path+"/_");
            QString At = Share.isEmpty() ? Path.left(3) : QDir::fromNativeSeparators(Share);
            if (!Path.startsWith(At,Qt::CaseInsensitive)) return {};
            auto Tail = Path.mid(At.size());
            if (Tail.startsWith('/')) Tail.remove(0,1);
            if (!Tail.isEmpty() && !relative(Tail)) return {};
            const auto Parts = Tail.split('/',Qt::SkipEmptyParts);
            QByteArray Identity;
            for (int I=0; I<=Parts.size(); ++I) {
                if (I) At = QDir(At).filePath(Parts[I-1]);
                auto Dir = open(At,true);
                if (Dir == INVALID_HANDLE_VALUE) {
                    if (Missing && GetLastError()==ERROR_FILE_NOT_FOUND) return Identity;
                    return {};
                }
                locks_.push_back(std::make_unique<filetools::Handle>(Dir));
                BY_HANDLE_FILE_INFORMATION Info{};
                if (!GetFileInformationByHandle(Dir,&Info) || !(Info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
                    (Info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) return {};
                struct { quint64 serial_; char id_[16]; } Id{};
                if (!GetFileInformationByHandleEx(Dir,FILE_INFO_BY_HANDLE_CLASS(18),&Id,sizeof Id) ||
                    QByteArray(Id.id_,16)==QByteArray(16,0)) return {};
                Identity.append(reinterpret_cast<const char*>(&Id),sizeof Id);
            }
            return Identity;
        }

        bool Inspect(const QString& Path, std::optional<meta::FileKey>& Found, QByteArray* Parents = nullptr)
        {
            const auto Chain = Directory(QFileInfo(Path).absolutePath(),Parents!=nullptr);
            if (Chain.isEmpty() || !relative(QFileInfo(Path).fileName())) return false;
            if (Parents) *Parents = Chain;
            filetools::Handle File(open(Path,false));
            if (File.value_==INVALID_HANDLE_VALUE) {
                const auto Code = GetLastError();
                Found.reset();
                return Parents && (Code==ERROR_FILE_NOT_FOUND || Code==ERROR_PATH_NOT_FOUND);
            }
            Found = meta::OpenedKey(File.value_,Path,meta::IdSource::Ntfs128);
            return Found.has_value();
        }

        bool Matches(const meta::FileKey& Key)
        {
            std::optional<meta::FileKey> Found;
            return Inspect(Key.path_,Found) && Found==Key;
        }
    private:
        std::vector<std::unique_ptr<filetools::Handle>> locks_;
        static HANDLE open(const QString& Path, bool Directory)
        {
            const auto Native = filetools::NativePath(Path);
            return CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()),FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|(Directory ? 0 : FILE_SHARE_DELETE),nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        }
    };
}
