#pragma once
#include <QByteArray>
#include <QStringView>
#include <QtCore/qt_windows.h>
#include <algorithm>

namespace hc::index::order
{
    inline QByteArray Key(QStringView Name)
    {
        if (Name.isEmpty()) return {};
        const auto Source = reinterpret_cast<LPCWSTR>(Name.utf16());
        constexpr DWORD Flags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
        alignas(wchar_t) char Short[256];
        int Size = LCMapStringEx(LOCALE_NAME_INVARIANT, Flags, Source, int(Name.size()),
            reinterpret_cast<LPWSTR>(Short), sizeof(Short), nullptr, nullptr, 0);
        if (Size) return QByteArray(Short, Size);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
        Size = LCMapStringEx(LOCALE_NAME_INVARIANT, Flags, Source, int(Name.size()), nullptr, 0, nullptr, nullptr, 0);
        if (!Size) return {};
        QByteArray Result(Size, Qt::Uninitialized);
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, Flags, Source, int(Name.size()),
                reinterpret_cast<LPWSTR>(Result.data()), Size, nullptr, nullptr, 0) != Size) return {};
        return Result;
    }
    inline quint64 KeyVersion()
    {
        NLSVERSIONINFOEX Info{};
        Info.dwNLSVersionInfoSize = sizeof(Info);
        return GetNLSVersionEx(COMPARE_STRING, LOCALE_NAME_INVARIANT, &Info) ? (quint64(Info.dwNLSVersion) << 32) | Info.dwDefinedVersion : 0;
    }

    inline int Name(QStringView A, QStringView B)
    {
        if (A == B) return 0;
        if (A.isEmpty() || B.isEmpty()) return int(B.isEmpty()) - int(A.isEmpty());
        const int Result = CompareStringEx(LOCALE_NAME_INVARIANT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
            reinterpret_cast<LPCWSTR>(A.utf16()), int(A.size()), reinterpret_cast<LPCWSTR>(B.utf16()), int(B.size()), nullptr, nullptr, 0);
        return Result ? Result - CSTR_EQUAL : A.compare(B);
    }

    // Both the collector and journal store paths with forward slashes.
    inline int Parent(QStringView A, QStringView B)
    {
        if (A == B) return 0;
        auto Left = A, Right = B;
        for (;;) {
            const auto X = Left.indexOf(u'/'), Y = Right.indexOf(u'/');
            if (const int C = Name(X < 0 ? Left : Left.first(X), Y < 0 ? Right : Right.first(Y))) return C;
            if (X < 0 || Y < 0) {
                if ((X < 0) != (Y < 0)) return X < 0 ? -1 : 1;
                return A.compare(B);
            }
            Left = Left.sliced(X + 1);
            Right = Right.sliced(Y + 1);
        }
    }

    inline QStringView Leaf(QStringView Path) { return Path.sliced(Path.lastIndexOf(u'/') + 1); }
    inline QStringView Directory(QStringView Path) { return Path.first(std::max(qsizetype(0), Path.lastIndexOf(u'/'))); }

    inline int FullName(QStringView A, QStringView B)
    {
        if (const int C = Name(Leaf(A), Leaf(B))) return C;
        if (const int C = Parent(Directory(A), Directory(B))) return C;
        return Leaf(A).toUtf8().compare(Leaf(B).toUtf8());
    }
    // A multi-computer search inserts its PC tie-break before FullName.
    template<class Row, class SortColumn>
    inline int Primary(const Row& A, const Row& B, SortColumn Column)
    {
        switch (Column) {
        case SortColumn::Path:
            if (const int C = Parent(Directory(A.path_), Directory(B.path_))) return C;
            break;
        case SortColumn::Size:
            if (A.size_ != B.size_) return A.size_ < B.size_ ? -1 : 1;
            break;
        case SortColumn::Modified:
            if (A.modified_ != B.modified_) return A.modified_ < B.modified_ ? -1 : 1;
            break;
        default: break;
        }
        return Name(Leaf(A.path_), Leaf(B.path_));
    }

    template<class Row, class SortColumn>
    inline bool Less(const Row& A, const Row& B, SortColumn Column)
    {
        if (const int C = Primary(A, B, Column)) return C < 0;
        if (const int C = Parent(Directory(A.path_), Directory(B.path_))) return C < 0;
        return Leaf(A.path_).toUtf8().compare(Leaf(B.path_).toUtf8()) < 0;
    }
}
