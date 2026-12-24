#include "stdafx.h"
#include "comicName.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/document/imageVolume.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>
#include <mutex>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicName, "hc.comic.name")

namespace hc::comic
{
    namespace
    {
        using Unit = BookName::Unit;
        constexpr auto IgnoreCase = QRegularExpression::CaseInsensitiveOption;
        // A name can hold decomposed Hangul (macOS) and full-width digits or brackets.
        QString Composed(const QString& Name)
        {
            auto Out = Name.normalized(QString::NormalizationForm_C);
            for (auto& C : Out)
            {
                const auto Code = C.unicode();
                if (Code < 0xFF01 || Code > 0xFF5E) continue;
                const QChar Plain(Code - 0xFEE0);
                if (Plain.isLetterOrNumber() || QStringView(u"[](){}~-#.").contains(Plain)) C = Plain;
            }
            Out.replace(QChar(0x3010), '[').replace(QChar(0x3011), ']').replace(QChar(0x301C), '~').replace(QChar(0x2013), '-');
            if (!Out.contains(' ')) Out.replace('_', ' ');
            return Out.simplified();
        }
        QRegularExpression Full(const QString& Pattern) { return QRegularExpression(QRegularExpression::anchoredPattern(Pattern), IgnoreCase); }
        bool Whole(const QRegularExpression& Pattern, const QString& Text) { return Pattern.match(Text).hasMatch(); }
        const QString EditionPattern = QStringLiteral("(?:신장|개정|완전|애장|소장|특장|한정|무삭제|컬러|풀컬러|개정증보|신)판|무삭제|풀컬러|문고판|합본판?");
        const QRegularExpression& Edition()
        {
            static const QRegularExpression Pattern(EditionPattern);
            return Pattern;
        }
        bool IsComplete(const QString& Text)
        {
            static const auto Pattern = Full(QStringLiteral("(?:전\\s*\\d+\\s*권\\s*)?(?:완|완결|完|end)"));
            return Whole(Pattern, Text);
        }
        bool IsWebtoon(const QString& Text)
        {
            static const auto Pattern = Full(QStringLiteral("웹툰|연재|연재\\s*(?:중|본)|webtoon"));
            return Whole(Pattern, Text);
        }
        // State and quality of the file, not of the book.
        bool IsFileMark(const QString& Text)
        {
            static const auto Pattern = Full(QStringLiteral(
                "(?:19|20)\\d\\d(?:[.\\-]\\d{1,2}){0,2}|\\d+\\s*px|\\d{3,5}\\s*x\\s*\\d{3,5}|\\d+\\s*dpi|digital|digital-hd|디지털|e-?book|전자책|스캔(?:본|판)?|고화질|저화질|원본|hq|hd|c2c|webrip|web|raw|jpg|png|webp|"
                "한글(?:판)?|한국어|korean|kor|정발|정식|번역|단행본|만화|코믹스?|comics?|manga|manhwa|무료|유료|리디북스|리디|ridi(?:books)?|네이버|카카오(?:페이지)?|레진|미완(?:결)?|\\d{1,2}"));
            return Whole(Pattern, Text);
        }
        // Names given by a camera, a browser or Windows.
        bool IsGeneric(const QString& Text)
        {
            static const auto Pattern = Full(QStringLiteral(
                "(?:img|image|images|dsc|dscn|dscf|pic|photo|scan|page|file|cover|untitled|제목\\s*없음|무제|이미지|그림|사진|스캔|파일)?[\\s_\\-]*\\d*(?:\\s*\\(\\d+\\))?"
                "|새\\s*폴더(?:\\s*\\(?\\d+\\)?)?|다운로드|downloads?|new\\s*folder(?:\\s*\\(\\d+\\))?|만화(?:책)?|웹툰|코믹스?|comics?|manga|webtoons?|단행본|완결|연재(?:중)?|temp|tmp|바탕\\s*화면|desktop|문서|documents|[a-z]:"));
            // "1984" is a title.
            static const QRegularExpression Year(QStringLiteral("^(?:19|20)\\d\\d$"));
            return Text.isEmpty() || (Whole(Pattern, Text) && !Year.match(Text).hasMatch());
        }
        QStringList People(const QString& Text)
        {
            static const QRegularExpression Separator(QStringLiteral("\\s*(?:[,/&;·×+]|\\bx\\b)\\s*"));
            static const QRegularExpression Role(QStringLiteral("^(?:글|그림|글\\s*[·/]?\\s*그림|원작|작화|저|지음)\\s*[:.]?\\s+|\\s+(?:글|그림|글\\s*그림|원작|작화|저|지음)$"));
            QStringList Out;
            for (auto Name : Text.split(Separator, Qt::SkipEmptyParts)) if (Name = Name.remove(Role).simplified(); !Name.isEmpty() && !Out.contains(Name)) Out << Name;
            return Out;
        }
        // "제목 - 서이안": only text which looks like names of people.
        bool LooksLikePeople(const QString& Text)
        {
            static const QRegularExpression Hangul(QStringLiteral("^[가-힣]{2,4}$")), Latin(QStringLiteral("^[A-Z][\\p{L}.'\\-]*(?: [A-Z][\\p{L}.'\\-]*){0,2}$"));
            const auto Names = People(Text);
            return !Names.isEmpty() && Names.size() <= 4 && std::ranges::all_of(Names, [](const QString& Name) { return Hangul.match(Name).hasMatch() || Latin.match(Name).hasMatch(); });
        }
        struct Group { qsizetype at_ = 0, size_ = 0; QChar kind_; QString text_; };
        QList<Group> Groups(const QString& Text)
        {
            QList<Group> Out; const QString Open = "[({", Close = "])}"; int Depth = 0; qsizetype Start = 0; QChar Kind;
            for (qsizetype I = 0; I < Text.size(); ++I)
            {
                if (!Depth) { if (Open.contains(Text[I])) { Kind = Text[I]; Start = I; Depth = 1; } }
                else if (Text[I] == Kind) ++Depth;
                else if (Text[I] == Close[Open.indexOf(Kind)] && !--Depth) Out.append({Start, I - Start + 1, Kind, Text.mid(Start + 1, I - Start - 1).simplified()});
            }
            return Out;
        }
        int Integer(const QString& Digits) { bool Ok = false; const int Value = Digits.toInt(&Ok); return Ok ? Value : -1; }
        // "012.50" -> "12.5"
        QString Plain(const QString& Digits)
        {
            const auto Whole = QString::number(Digits.section('.', 0, 0).toLongLong()); auto Fraction = Digits.section('.', 1);
            while (Fraction.endsWith('0')) Fraction.chop(1);
            return Fraction.isEmpty() ? Whole : Whole + '.' + Fraction;
        }
        void SetNumber(BookName& Out, const QString& Digits, Unit Kind)
        {
            Out.unit_ = Kind;
            const auto First = Digits.section('-', 0, 0).simplified(); const auto Part = Digits.section('-', 1).simplified();
            if (!Part.isEmpty()) Out.part_ = Integer(Part);
            if (Kind == Unit::Volume && !First.contains('.')) Out.volume_ = Integer(First);
            else if (Kind == Unit::Volume) { Out.volume_ = Integer(First.section('.', 0, 0)); Out.number_ = Plain(First); }
            else Out.number_ = Plain(First);
        }
        // Text holds no brackets. Takes the number out of it and leaves the title.
        void TakeNumber(QString& Text, BookName& Out, bool Folder)
        {
            const auto Cut = [&](const QRegularExpressionMatch& Match) {
                const auto After = Text.mid(Match.capturedEnd()).simplified(); Text = Text.left(Match.capturedStart()).simplified();
                static const QRegularExpression Edge(QStringLiteral("^[\\s\\-:,.]+|[\\s\\-:,]+$"));
                if (Text.isEmpty()) { Text = After; Text.remove(Edge); }
                else if (!After.isEmpty()) { Out.volumeTitle_ = After; Out.volumeTitle_.remove(Edge); }
                Text.remove(QRegularExpression(QStringLiteral("[\\s\\-:,]+$")));
            };
            static const QRegularExpression Both(QStringLiteral("(?:제\\s*)?(\\d{1,4})\\s*권\\s*(?:제\\s*)?(\\d{1,4}(?:\\.\\d+)?(?:\\s*-\\s*\\d+)?)\\s*(?:화|회|장|話)"));
            if (const auto Match = Both.match(Text); Match.hasMatch())
            {
                Out.volume_ = Integer(Match.captured(1)); const auto Volume = Out.volume_; SetNumber(Out, Match.captured(2), Unit::Chapter); Out.volume_ = Volume; Cut(Match); return;
            }
            static const QRegularExpression Range(QStringLiteral("(?:^|(?<=[^\\d.]))(?:제\\s*)?(\\d{1,4})\\s*(권|화|회)?\\s*([-~])\\s*(\\d{1,4})\\s*(권|화|회)?(?=$|\\s)"));
            if (const auto Match = Range.match(Text); Match.hasMatch())
            {
                const int First = Integer(Match.captured(1)), Last = Integer(Match.captured(4)); const auto Kind = Match.captured(5).isEmpty() ? Match.captured(2) : Match.captured(5);
                // "38-1화" is the first part of one episode, "1-12" a set of volumes.
                const bool Set = Last > First && (Folder || Out.complete_ || Match.captured(3) == "~" || !Match.captured(2).isEmpty() || Last - First >= 10);
                if (Set)
                {
                    Out.first_ = First; Out.last_ = Last; Out.unmarked_ = Kind.isEmpty();
                    Out.unit_ = Kind == QStringLiteral("화") || Kind == QStringLiteral("회") || (Kind.isEmpty() && Out.webtoon_) ? Unit::Chapter : Unit::Volume; Cut(Match); return;
                }
            }
            static const QRegularExpression Special(QStringLiteral("(?:^|\\s)SP\\s*(\\d{1,3})$"), IgnoreCase);
            if (const auto Match = Special.match(Text); Match.hasMatch()) { Out.special_ = Integer(Match.captured(1)); Cut(Match); return; }
            static const QRegularExpression Explicit(QStringLiteral(
                "(?:제\\s*)?(\\d{1,4}(?:\\.\\d+)?(?:\\s*-\\s*\\d+)?)\\s*(권|巻|卷|화|회|장|話)(?![가-힣])"
                "|(?<![A-Za-z])(vol(?:ume)?|v|ch(?:apter)?|ep(?:isode)?)[\\s.]*(\\d{1,4}(?:\\.\\d+)?(?:\\s*-\\s*\\d+)?)(?!\\d)|#\\s*(\\d{1,4}(?:\\.\\d+)?)"), IgnoreCase);
            QRegularExpressionMatch Match;
            // The series title itself may contain an earlier marker.
            for (auto All = Explicit.globalMatch(Text); All.hasNext();) Match = All.next();
            if (Match.hasMatch())
            {
                const bool Marked = Match.hasCaptured(1); const auto Mark = (Marked ? Match.captured(2) : Match.captured(3)).toLower();
                const bool Volume = Mark == QStringLiteral("권") || Mark == QStringLiteral("巻") || Mark == QStringLiteral("卷") || Mark.startsWith('v');
                SetNumber(Out, Marked ? Match.captured(1) : Match.hasCaptured(3) ? Match.captured(4) : Match.captured(5), Volume ? Unit::Volume : Unit::Chapter); Cut(Match); return;
            }
            static const QRegularExpression Part(QStringLiteral("(?:^|\\s)(상|중|하|전|후)(권|편)?$"));
            if (const auto Found = Part.match(Text); Found.hasMatch())
            {
                const auto Mark = Found.captured(1); const bool Half = Mark == QStringLiteral("전") || Mark == QStringLiteral("후");
                // "이야기 전" alone is a title; "전권" and "상" are not.
                if (!Half || Found.hasCaptured(2))
                {
                    Cut(Found); Out.unit_ = Unit::Volume; Out.volumeTitle_ = Found.captured(0).simplified();
                    Out.volume_ = Mark == QStringLiteral("상") || Mark == QStringLiteral("전") ? 1 : Mark == QStringLiteral("하") ? 3 : 2; return;
                }
            }
            // A bare number, as the previous and next volume of HyperViewer read it.
            const auto Bare = document::ParseBookName(Text);
            if (std::get<0>(Bare.position_) < 0 || !Bare.unmarked_) return;
            static const QRegularExpression Tail(QStringLiteral("(\\d+(?:\\.\\d+|\\s*-\\s*\\d+)?)$"));
            if (const auto Found = Tail.match(Text); Found.hasMatch())
            {
                // "1984" or "20세기 소년 2001" are titles, not the 1984th episode.
                if (Found.captured(1).size() >= 4 && Integer(Found.captured(1)) >= 1900 && Integer(Found.captured(1)) < 2100) return;
                SetNumber(Out, Found.captured(1), Unit::Chapter); Out.unmarked_ = true; Cut(Found);
            }
        }
        std::mutex RulesLock;
        NameRules Rules;
        // Only a whole word: "scan" stays in "scandal".
        QString Without(QString Text, const QStringList& Words)
        {
            for (const auto& Word : Words)
            {
                const auto Plain = Composed(Word); if (Plain.isEmpty()) continue;
                const QRegularExpression Pattern("(?<![\\p{L}\\p{N}])" + QRegularExpression::escape(Plain) + "(?![\\p{L}\\p{N}])", IgnoreCase | QRegularExpression::UseUnicodePropertiesOption);
                if (auto Rest = QString(Text).replace(Pattern, " ").simplified(); !Rest.isEmpty()) Text = Rest;
            }
            return Text;
        }
        bool Listed(const QStringList& Words, const QString& Text) { return std::ranges::any_of(Words, [&](const QString& Word) { return Composed(Word).compare(Text, Qt::CaseInsensitive) == 0; }); }
        BookName ParseOne(const QString& Name, bool Folder, const NameRules& Mine)
        {
            BookName Out; auto Text = Composed(Name); const auto All = Groups(Text);
            QString Rest = Text; for (auto I = All.size(); I-- > 0;) Rest.replace(All[I].at_, All[I].size_, " ");
            Rest = Without(Rest, Mine.drop_);
            Rest = Rest.simplified();
            const bool Wrapped = Rest.isEmpty() && All.size() == 1;
            if (Wrapped) Rest = All.front().text_;
            // The text before the first letter outside brackets decides what "in front" means.
            qsizetype Body = Text.size(), Scan = 0;
            for (const auto& Value : All)
            {
                if (!QStringView(Text).mid(Scan, Value.at_ - Scan).trimmed().isEmpty()) { Body = Scan; break; }
                Scan = Value.at_ + Value.size_;
            }
            if (Body == Text.size() && Scan < Text.size() && !QStringView(Text).mid(Scan).trimmed().isEmpty()) Body = Scan;
            QStringList Front;
            if (!Wrapped) for (const auto& Value : All)
            {
                const auto& Inner = Value.text_; const bool Ahead = Value.at_ < Body;
                static const auto Range = Full(QStringLiteral("(?:\\d{1,4}\\s*(?:권|화)?\\s*[-~]\\s*\\d{1,4}\\s*(?:권|화|회)?)(?:\\s*(완결?|完))?"));
                if (Listed(Mine.drop_, Inner)) continue;
                if (IsComplete(Inner)) Out.complete_ = true;
                else if (IsWebtoon(Inner)) Out.webtoon_ = true;
                else if (const auto Match = Range.match(Inner); Match.hasMatch())
                {
                    if (Match.hasCaptured(1)) Out.complete_ = true;
                    if (!Ahead) Rest += ' ' + Inner.left(Match.hasCaptured(1) ? Match.capturedStart(1) : Inner.size()).trimmed();
                }
                else if (static const auto Pattern = Full(EditionPattern); Whole(Pattern, Inner)) Out.edition_ = Inner;
                else if (IsFileMark(Inner)) continue;
                else if (Ahead && Value.kind_ == '[') Front << Inner;
                else if (!Ahead && Value.kind_ == '[') Out.publisher_ = Inner;
            }
            if (!Front.isEmpty())
            {
                // "[circle (author)]" and "[publisher][author]": the author stands next to the title.
                auto Last = Front.back(); const auto Nested = Groups(Last);
                Out.authors_ = People(Nested.isEmpty() ? Last : Nested.back().text_);
            }
            static const QRegularExpression Done(QStringLiteral("[\\s\\-,]*(?:\\s|(?<=\\d|권|화))(?:완결|완|完|END)$"));
            if (const auto Match = Done.match(Rest); Match.hasMatch() && Match.capturedStart() > 0) { Out.complete_ = true; Rest = Rest.left(Match.capturedStart()).simplified(); }
            static const QRegularExpression Season(QStringLiteral("(?:시즌\\s*(\\d{1,2})|(\\d{1,2})\\s*(?:시즌|부)(?![가-힣])|season\\s*(\\d{1,2}))"), IgnoreCase);
            if (const auto Match = Season.match(Rest); Match.hasMatch()) Out.season_ = Integer(Match.captured(Match.lastCapturedIndex()));
            if (IsGeneric(Rest))
            {
                // "01" is still a number; "IMG_0291" says nothing.
                static const QRegularExpression Digits(QStringLiteral("^\\d{1,4}$"));
                Out.generic_ = !Digits.match(Rest).hasMatch();
                if (!Out.generic_) { SetNumber(Out, Rest, Unit::Chapter); Out.unmarked_ = true; }
                return Out;
            }
            TakeNumber(Rest, Out, Folder);
            if (Out.season_ && Out.unit_ == Unit::Chapter && !Out.volume_) Out.volume_ = Out.season_;
            if (const auto Match = Edition().match(Rest); Match.hasMatch() && Match.capturedStart() > 0 && Out.edition_.isEmpty()) Out.edition_ = Match.captured();
            if (const auto At = Rest.lastIndexOf(" - "); At > 0 && Out.authors_.isEmpty() && LooksLikePeople(Rest.mid(At + 3).trimmed()))
            {
                Out.authors_ = People(Rest.mid(At + 3)); Rest = Rest.left(At).trimmed();
            }
            if (IsWebtoon(Out.volumeTitle_)) { Out.webtoon_ = true; Out.volumeTitle_.clear(); }
            Out.title_ = IsGeneric(Rest) ? QString{} : Rest;
            return Out;
        }
        bool SameWork(const QString& A, const QString& B)
        {
            const auto Left = ComparableTitle(A), Right = ComparableTitle(B);
            return !Left.isEmpty() && !Right.isEmpty() && (Left == Right || Left.contains(Right) || Right.contains(Left));
        }
    }

    QString BookName::Query() const
    {
        return authors_.isEmpty() ? title_ : title_ + ' ' + authors_.front();
    }
    QString ComparableTitle(const QString& Title)
    {
        auto Text = Title.normalized(QString::NormalizationForm_KC).toCaseFolded();
        static const QRegularExpression State(QStringLiteral("[\\[(]\\s*(?:완|완결|完|연재|연재\\s*중|웹툰|단행본|19세\\s*(?:완전판|개정판)?|[\\d\\s\\-~]+(?:권|화)?\\s*완?결?)\\s*[\\])]"));
        Text.remove(State).remove(Edition());
        QString Out; for (const auto C : Text) if (C.isLetterOrNumber()) Out += C;
        return Out;
    }
    QStringList EditionMarks(const QString& Title)
    {
        QStringList Out;
        for (auto All = Edition().globalMatch(Title); All.hasNext();) if (const auto Text = All.next().captured(); !Out.contains(Text)) Out << Text;
        return Out;
    }

    void UseNameRules(const NameRules& Now) { const std::lock_guard Guard(RulesLock); Rules = Now; }
    NameRules NameRulesInUse() { const std::lock_guard Guard(RulesLock); return Rules; }

    BookName ParseComicName(const QString& Name, const QStringList& Folders, const QStringList& Siblings, bool Folder) { return ParseComicName(Name, Folders, Siblings, Folder, NameRulesInUse()); }
    BookName ParseComicName(const QString& Name, const QStringList& Folders, const QStringList& Siblings, bool Folder, const NameRules& Mine)
    {
        auto Out = ParseOne(Name, Folder, Mine); const bool Bare = Out.title_.isEmpty();
        QList<BookName> Others;
        for (const auto& Sibling : Siblings) if (Sibling != Name) if (auto Other = ParseOne(Sibling, Folder, Mine); Bare ? Other.title_.isEmpty() : SameWork(Other.title_, Out.title_)) Others << std::move(Other);
        // Two books, "상" and "하": the second one is volume 2.
        if (Out.volume_ == 3 && Out.volumeTitle_.startsWith(QStringLiteral("하")) && !Others.isEmpty()
            && std::ranges::none_of(Others, [](const BookName& Other) { return Other.volumeTitle_.startsWith(QStringLiteral("중")); })) Out.volume_ = 2;
        const auto Turn = [&] {
            // "제목 01" beside "제목 02권", or in a folder "제목 1-12".
            if (!Out.unmarked_ || Out.unit_ != Unit::Chapter || Out.number_.contains('.') || Out.part_) return;
            Out.volume_ = Out.number_.toInt(); Out.number_.clear(); Out.unit_ = Unit::Volume;
        };
        if (std::ranges::any_of(Others, [](const BookName& Other) { return Other.unit_ == Unit::Volume && !Other.unmarked_; })) Turn();
        for (const auto& Above : Folders)
        {
            if (Listed(Mine.folders_, Composed(Above))) continue;
            const auto Parent = ParseOne(Above, true, Mine);
            // The folder says "3권", the file "15화".
            if (Out.title_.isEmpty() && Parent.title_.isEmpty() && !Out.volume_ && Out.unit_ == Unit::Chapter && Parent.unit_ == Unit::Volume && !Parent.unmarked_) Out.volume_ = Parent.volume_;
            const bool Same = Out.title_.isEmpty() || (!Parent.title_.isEmpty() && SameWork(Out.title_, Parent.title_));
            if (Out.title_.isEmpty() && !Parent.title_.isEmpty()) { Out.title_ = Parent.title_; Out.titleFromFolder_ = true; if (!Out.season_) Out.season_ = Parent.season_; }
            if (!Same) { if (!Parent.title_.isEmpty()) break; continue; }
            if (Out.authors_.isEmpty() && !Parent.authors_.isEmpty()) { Out.authors_ = Parent.authors_; Out.authorsFromFolder_ = true; }
            if (Out.publisher_.isEmpty()) Out.publisher_ = Parent.publisher_;
            if (Out.edition_.isEmpty()) Out.edition_ = Parent.edition_;
            Out.webtoon_ |= Parent.webtoon_;
            // The range of a series does not count its side stories.
            if (!Out.last_ && Parent.last_ && ComparableTitle(Out.title_) == ComparableTitle(Parent.title_)) { Out.first_ = Parent.first_; Out.last_ = Parent.last_; Out.complete_ |= Parent.complete_; }
            if (Parent.last_ && Parent.unit_ == Unit::Volume && !Parent.webtoon_) Turn();
            if (!Parent.title_.isEmpty()) break;
        }
        return Out;
    }
    BookName NameOfBook(const QString& Path, bool Folder)
    {
        const QFileInfo Info(Path); QStringList Folders, Siblings; QDir Parent(Info.absolutePath());
        const auto Suffix = Info.suffix().toLower();
        for (const auto& Name : Parent.entryList(Folder ? QDir::Dirs | QDir::NoDotAndDotDot : QDir::Files))
        {
            if (!Folder && QFileInfo(Name).suffix().toLower() != Suffix) continue;
            Siblings << (Folder ? Name : QFileInfo(Name).completeBaseName());
            if (Siblings.size() == 500) break;
        }
        for (int I = 0; I < 3 && !Parent.isRoot(); ++I) { Folders << Parent.dirName(); if (!Parent.cdUp()) break; }
        return ParseComicName(Folder ? Info.fileName() : Info.completeBaseName(), Folders, Siblings, Folder);
    }
}
