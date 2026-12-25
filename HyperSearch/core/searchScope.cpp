#include "stdafx.h"
#include "searchScope.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"

namespace hc::search
{
    namespace
    {
        const QString Scheme = "hc://";

        QString placeText(const ScopePlace& Place)
        {
            if (Place.pc_.isEmpty()) return Place.folder_;
            if (Place.folder_.isEmpty()) return Scheme + Place.pc_;
            return PeerUri(Place.pc_,Place.folder_);
        }

        std::optional<ScopePlace> readPlace(const QString& Text)
        {
            if (!Text.startsWith(Scheme)) return ScopePlace{{},Text};
            const auto Pc = Text.section('/',2,2);
            if (!remote::ValidId(Pc)) return {};
            if (Text.section('/',3).isEmpty()) return ScopePlace{Pc,{}};
            const auto Folder = PeerPath(Text);
            if (Folder.isEmpty()) return {};
            return ScopePlace{Pc,Folder};
        }
    }

    QString PeerUri(const QString& Pc, const QString& Path)
    {
        auto At = remote::Parse(Scheme + Pc + '/');
        for (const auto& Name : Path.split('/',Qt::SkipEmptyParts)) {
            if (!At) return {};
            At = remote::Child(*At,Name.toUtf8());
        }
        return At ? remote::Uri(*At) : QString{};
    }

    QString PeerPath(const QString& Uri)
    {
        const auto At = remote::Parse(Uri);
        if (!Uri.startsWith(Scheme) || !At || !At->nesting_.empty()) return {};
        QStringList Names;
        for (const auto& Part : QString::fromStdString(At->root_).section('/',3).split('/',Qt::SkipEmptyParts))
            Names << QString::fromUtf8(QByteArray::fromPercentEncoding(Part.toLatin1()));
        if (Names.isEmpty()) return {};
        return Names.size() == 1 ? Names.first() + '/' : Names.join('/');
    }

    SearchScope SearchScope::Parse(const QString& Text)
    {
        SearchScope Scope;
        Scope.all_ = Text.startsWith('*');
        Scope.places_.clear();
        for (const auto& Part : Text.mid(int(Scope.all_)).split('|')) {
            const auto Place = readPlace(Part);
            if (Place && !Scope.Find(Place->pc_)) Scope.places_.append(*Place);
        }
        return Scope;
    }

    QString SearchScope::Text() const
    {
        QStringList Parts;
        for (const auto& Place : places_) Parts << placeText(Place);
        return (all_ ? "*" : "") + Parts.join('|');
    }

    const ScopePlace* SearchScope::Find(const QString& Pc) const
    {
        for (const auto& Place : places_) if (Place.pc_ == Pc) return &Place;
        return nullptr;
    }

    void SearchScope::Toggle(const ScopePlace& Place)
    {
        all_ = false;
        for (auto& Now : places_) {
            if (Now.pc_ != Place.pc_) continue;
            if (Now == Place) {
                if (places_.size() > 1) places_.removeOne(Place);
            } else Now = Place;
            return;
        }
        // 내 PC는 언제나 앞에 둔다.
        if (Place.pc_.isEmpty()) places_.prepend(Place);
        else places_.append(Place);
    }

    QStringList SearchScope::Keep(const QStringList& Registered)
    {
        QStringList Lost;
        places_.removeIf([&](const ScopePlace& Place) {
            const bool Gone = !Place.pc_.isEmpty() && !Registered.contains(Place.pc_);
            if (Gone) Lost << Place.pc_;
            return Gone;
        });
        return Lost;
    }
}
