#pragma once

/// 모듈
#include "view.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"
#include "commonLibs/Qt/sha256.hpp"

namespace hc::remote::peer::view
{
using storage::ErrorCategory;
inline Frame Fail(quint64 Id, QString Code = "peer.scope", ErrorCategory Why = ErrorCategory::AccessDenied)
{
    return {Kind::Error, Id, 0, 0, Encode(Error{Why, Code}.Fields())};
}

inline Frame Changed(quint64 Id)
{
    return Fail(Id, "save.changed", ErrorCategory::StaleRevision);
}

// Only canonical, non-archive paths below a granted root can become native handles.
// Authority resolves links, checks the final path and pins all ancestors.
// Only a search names a folder, which may be the granted root itself.
inline std::optional<Path> Locate(const QString& UriText, const QMap<int, QString>& Roots, bool Folder = false)
{
    auto L = Parse(UriText);
    if (!L || !UriText.startsWith("hc://") || Uri(*L) != UriText || !L->nesting_.empty()) return {};
    auto Name = QString::fromUtf8(QByteArray::fromPercentEncoding(UriText.section('/', 3).toLatin1()));
    if (Folder && Name.size() == 2) Name += '/';
    Path At;
    qsizetype Length = 0;
    for (auto I = Roots.begin(); I != Roots.end(); ++I) {
        auto Base = I.value();
        auto Prefix = Base.endsWith('/') ? Base : Base + '/';
        if (Base.size() <= Length || (!Name.startsWith(Prefix, Qt::CaseInsensitive)
            && (!Folder || Name.compare(Base, Qt::CaseInsensitive)))) continue;
        Length = Base.size();
        At.root_ = I.key();
        At.segments_ = Name.mid(Prefix.size()).split('/', Folder ? Qt::SkipEmptyParts : Qt::KeepEmptyParts);
    }
    return Path::Parse(At.Fields());
}

struct Source
{
    const policy::Resolved& file_;
    std::stop_token stop_;
    qint64 size_;
    bool Active() const { return !stop_.stop_requested() && !file_.stop_.stop_requested(); }
    bool Current() const
    {
        QByteArray Revision;
        return Active() && paths::identity(file_.object_, &Revision, true) == file_.id_ && Revision == file_.revision_;
    }
    bool Read(qint64 Offset, QByteArray& Bytes) const
    {
        LARGE_INTEGER At{};
        At.QuadPart = Offset;
        DWORD Got{};
        return Active() && Offset >= 0 && Bytes.size() <= size_ - Offset
            && SetFilePointerEx(file_.object_, At, nullptr, FILE_BEGIN)
            && ReadFile(file_.object_, Bytes.data(), DWORD(Bytes.size()), &Got, nullptr) && Got == Bytes.size();
    }
};

// Decode only in the restricted extraction worker. Args are bounded before starting it.
Frame Picture(const Source& File, const QCborMap& Args, quint64 Id, bool Pdf);
}
