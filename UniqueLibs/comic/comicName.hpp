#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QString>
#include <QStringList>
#include <optional>

namespace hc::comic
{
    // What the name of a book tells about it. Every value can be missing.
    struct BookName
    {
        enum class Unit { None, Volume, Chapter };
        // Written as in the name, without marks for the state or quality of the file.
        QString title_;
        QStringList authors_;
        QString publisher_;
        // "개정판", "완전판": another product of the same series.
        QString edition_;
        // "상", or the text after "3권".
        QString volumeTitle_;
        std::optional<int> volume_, season_, special_;
        // "15" or "12.5". A part ("38-1화") stays in part_.
        QString number_;
        std::optional<int> part_;
        // A folder or a bundle: "1-12".
        std::optional<int> first_, last_;
        Unit unit_ = Unit::None;
        // The number had no unit: the neighbours or the match decide.
        bool unmarked_ = false;
        bool complete_ = false, webtoon_ = false;
        // "IMG_0291": nothing to look up without a folder.
        bool generic_ = false;
        // Taken from a folder above.
        bool titleFromFolder_ = false, authorsFromFolder_ = false;

        bool Searchable() const { return !title_.isEmpty(); }
        QString Query() const;
    };
    // The words of the user, beside the built-in ones.
    struct NameRules
    {
        // Left out of a name: the mark of a scan group.
        QStringList drop_;
        // Never the title of a book: "받은 만화".
        QStringList folders_;
        bool operator==(const NameRules&) const = default;
    };
    // Names are read on worker threads, so the words are kept for the whole program.
    void UseNameRules(const NameRules& Rules);
    NameRules NameRulesInUse();

    // Name has no extension. Folders are the ones above, the nearest first. Siblings
    // are names beside the book: they decide the unit of a bare number and whether
    // "하" is the second or third volume.
    BookName ParseComicName(const QString& Name, const QStringList& Folders = {}, const QStringList& Siblings = {}, bool Folder = false);
    BookName ParseComicName(const QString& Name, const QStringList& Folders, const QStringList& Siblings, bool Folder, const NameRules& Rules);
    // Reads the names from the path. No file access except for the siblings.
    BookName NameOfBook(const QString& Path, bool Folder);
    // Equal for titles which differ in case, spacing, punctuation or state marks.
    QString ComparableTitle(const QString& Title);
    // Marks of an edition in a title: "개정판", "완전판".
    QStringList EditionMarks(const QString& Title);
}
