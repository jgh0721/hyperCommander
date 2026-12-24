#include "stdafx.h"
#include "comicInfo.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDate>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <algorithm>
#include <qt_windows.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicInfo, "hc.comic.info")

namespace hc::comic
{
    namespace
    {
        constexpr const char* Names[] = {
            "Title", "Series", "Number", "Count", "Volume", "AlternateSeries", "AlternateNumber", "AlternateCount", "Summary", "Notes",
            "Year", "Month", "Day", "Writer", "Penciller", "Inker", "Colorist", "Letterer", "CoverArtist", "Editor", "Translator",
            "Publisher", "Imprint", "Genre", "Tags", "Web", "PageCount", "LanguageISO", "Format", "BlackAndWhite", "Manga",
            "Characters", "Teams", "Locations", "ScanInformation", "StoryArc", "StoryArcNumber", "SeriesGroup", "AgeRating",
            "Pages", "CommunityRating", "MainCharacterOrTeam", "Review", "GTIN"};
        static_assert(std::size(Names) == std::size_t(Field::FieldCount));

        bool XmlCharacter(char32_t C)
        {
            return C == 0x9 || C == 0xA || C == 0xD || (C >= 0x20 && C <= 0xD7FF) || (C >= 0xE000 && C <= 0xFFFD) || (C >= 0x10000 && C <= 0x10FFFF);
        }
        QString Allowed(const QString& Text)
        {
            QString Out; Out.reserve(Text.size());
            for (const auto C : Text.toUcs4()) if (XmlCharacter(C)) Out += QString::fromUcs4(reinterpret_cast<const char32_t*>(&C), 1);
            return Out.replace("\r\n", "\n").replace('\r', '\n');
        }
        // Carriage returns and, in attributes, line breaks survive only as references.
        QString Escaped(const QString& Text, bool Attribute = false)
        {
            auto Out = Text.toHtmlEscaped().replace('\r', "&#13;");
            if (Attribute) Out.replace('\n', "&#10;").replace('\t', "&#9;");
            return Out;
        }
        QString Attributes(const QXmlStreamAttributes& Values)
        {
            QString Out;
            for (const auto& Value : Values) Out += ' ' + Value.qualifiedName().toString() + "=\"" + Escaped(Value.value().toString(), true) + '"';
            return Out;
        }
        QString Serialized(const QXmlStreamReader& Reader)
        {
            switch (Reader.tokenType())
            {
            case QXmlStreamReader::StartElement: return '<' + Reader.qualifiedName().toString() + Attributes(Reader.attributes()) + '>';
            case QXmlStreamReader::EndElement: return "</" + Reader.qualifiedName().toString() + '>';
            case QXmlStreamReader::Comment: return "<!--" + Reader.text().toString() + "-->";
            case QXmlStreamReader::ProcessingInstruction:
                return "<?" + Reader.processingInstructionTarget().toString() + ' ' + Reader.processingInstructionData().toString() + "?>";
            case QXmlStreamReader::Characters:
                return Reader.isCDATA() ? "<![CDATA[" + Reader.text().toString() + "]]>" : Escaped(Reader.text().toString());
            default: return {};
            }
        }
        // The reader stands on a start element and leaves on its end element.
        QString Subtree(QXmlStreamReader& Reader)
        {
            auto Out = Serialized(Reader);
            for (int Depth = 1; Depth && !Reader.atEnd();)
            {
                Reader.readNext();
                if (Reader.isStartElement()) ++Depth;
                else if (Reader.isEndElement()) --Depth;
                Out += Serialized(Reader);
            }
            return Out;
        }
        Page ReadPage(const QXmlStreamAttributes& Values)
        {
            Page Out;
            for (const auto& Value : Values)
            {
                const auto Name = Value.qualifiedName(); const auto Text = Value.value();
                if (Name == u"Image") Out.image_ = Text.toInt();
                else if (Name == u"Type") Out.type_ = Text == u"Story" ? QString{} : Text.toString();
                else if (Name == u"DoublePage") Out.doublePage_ = Text.compare(u"true", Qt::CaseInsensitive) == 0 || Text == u"1";
                else if (Name == u"ImageSize") Out.imageSize_ = Text.toLongLong();
                else if (Name == u"Key") Out.key_ = Text.toString();
                else if (Name == u"Bookmark") Out.bookmark_ = Text.toString();
                else if (Name == u"ImageWidth") Out.width_ = qMax(0, Text.toInt());
                else if (Name == u"ImageHeight") Out.height_ = qMax(0, Text.toInt());
                else Out.other_.append({Name.toString(), Text.toString()});
            }
            return Out;
        }
        QString WritePage(const Page& Value)
        {
            const auto Add = [](const char* Name, const QString& Text) { return ' ' + QString::fromLatin1(Name) + "=\"" + Escaped(Text, true) + '"'; };
            auto Out = "<Page" + Add("Image", QString::number(Value.image_));
            if (!Value.type_.isEmpty()) Out += Add("Type", Value.type_);
            if (Value.doublePage_) Out += Add("DoublePage", "true");
            if (Value.imageSize_ > 0) Out += Add("ImageSize", QString::number(Value.imageSize_));
            if (!Value.key_.isEmpty()) Out += Add("Key", Value.key_);
            if (!Value.bookmark_.isEmpty()) Out += Add("Bookmark", Value.bookmark_);
            if (Value.width_ > 0) Out += Add("ImageWidth", QString::number(Value.width_));
            if (Value.height_ > 0) Out += Add("ImageHeight", QString::number(Value.height_));
            for (const auto& [Name, Text] : Value.other_) Out += ' ' + Name + "=\"" + Escaped(Text, true) + '"';
            return Out + " />";
        }
        // Qt reads UTF-8, UTF-16 and Latin-1. Older Korean tools declare their ANSI code page.
        std::optional<QString> KoreanText(const QByteArray& Bytes)
        {
            static const QRegularExpression Declaration(R"(^\s*<\?xml[^>]*encoding\s*=\s*["'](?:euc-kr|cp949|ms949|x-windows-949|ks_c_5601-1987)["'][^>]*\?>)",
                QRegularExpression::CaseInsensitiveOption);
            const auto Match = Declaration.match(QString::fromLatin1(Bytes.first(qMin<qsizetype>(Bytes.size(), 256))));
            if (!Match.hasMatch() || Bytes.size() > INT_MAX) return {};
            const int Length = MultiByteToWideChar(949, MB_ERR_INVALID_CHARS, Bytes.constData(), int(Bytes.size()), nullptr, 0);
            if (!Length) return {};
            QString Out(Length, Qt::Uninitialized);
            MultiByteToWideChar(949, MB_ERR_INVALID_CHARS, Bytes.constData(), int(Bytes.size()), reinterpret_cast<wchar_t*>(Out.data()), Length);
            return Out.mid(Match.capturedLength());
        }
        bool CheckDigit(const QString& Digits)
        {
            int Sum = 0;
            for (qsizetype I = 0; I < Digits.size(); ++I) Sum += Digits[Digits.size() - 1 - I].digitValue() * (I % 2 ? 3 : 1);
            return Sum % 10 == 0;
        }
        bool IsNumeric(Field Id)
        {
            return Id == Field::Count || Id == Field::Volume || Id == Field::AlternateCount || Id == Field::Year || Id == Field::Month
                || Id == Field::Day || Id == Field::PageCount;
        }
    }

    QString FieldName(Field Id) { return Id < Field::FieldCount ? QString::fromLatin1(Names[std::size_t(Id)]) : QString{}; }
    std::optional<Field> FieldFromName(QStringView Name)
    {
        for (std::size_t I = 0; I < std::size(Names); ++I) if (Name == QLatin1StringView(Names[I])) return Field(I);
        return {};
    }

    std::optional<ComicInfo> ComicInfo::Parse(const QByteArray& Bytes, ParseFailure* Failure)
    {
        QXmlStreamReader Reader;
        if (const auto Korean = KoreanText(Bytes)) Reader.addData(*Korean); else Reader.addData(Bytes);
        // Prefixes and their declarations stay ordinary names and attributes.
        Reader.setNamespaceProcessing(false);
        const auto Fail = [&](const char* Code) -> std::optional<ComicInfo> {
            if (Failure) *Failure = {QString::fromLatin1(Code), Reader.errorString(), Reader.lineNumber(), Reader.columnNumber()};
            return {};
        };
        ComicInfo Out; bool Inside = false, Done = false;
        while (!Reader.atEnd())
        {
            const auto Token = Reader.readNext();
            if (Token == QXmlStreamReader::DTD) return Fail("comic-info-dtd");
            if (Token == QXmlStreamReader::Comment || Token == QXmlStreamReader::ProcessingInstruction)
            {
                if (Inside) Out.nodes_.append({{}, {}, {}, Serialized(Reader)});
                else (Done ? Out.epilog_ : Out.prolog_) += Serialized(Reader) + '\n';
                continue;
            }
            if (Token == QXmlStreamReader::EndElement) { Inside = false; Done = true; continue; }
            if (Token == QXmlStreamReader::Characters && Inside && !Reader.isWhitespace())
            {
                Out.nodes_.append({{}, {}, {}, Serialized(Reader)});
                continue;
            }
            if (Token != QXmlStreamReader::StartElement) continue;
            if (!Inside)
            {
                if (Reader.qualifiedName() != u"ComicInfo") return Fail("comic-info-root");
                Out.rootAttributes_ = Attributes(Reader.attributes()); Inside = true;
                continue;
            }
            const auto Name = Reader.qualifiedName().toString(); const auto Id = FieldFromName(Name);
            if (Id == Field::Pages && Out.find(Field::Pages) < 0)
            {
                Node Value{Id, Name, Attributes(Reader.attributes()), {}};
                while (!Reader.atEnd() && Reader.readNext() != QXmlStreamReader::EndElement)
                {
                    if (Reader.isStartElement() && Reader.qualifiedName() == u"Page")
                    {
                        Out.pages_.append(ReadPage(Reader.attributes())); Subtree(Reader);
                    }
                    else if (Reader.isStartElement()) Out.pagesOther_ += "    " + Subtree(Reader) + '\n';
                    else if (Reader.isComment()) Out.pagesOther_ += "    " + Serialized(Reader) + '\n';
                }
                Out.nodes_.append(std::move(Value));
                continue;
            }
            // A second element of the same name, or one with children, is kept but not edited.
            const auto Tag = Attributes(Reader.attributes());
            QString Raw = Serialized(Reader), Text; bool Plain = Id && Id != Field::Pages && Out.find(*Id) < 0;
            for (int Depth = 1; Depth && !Reader.atEnd();)
            {
                Reader.readNext();
                if (Reader.isStartElement()) { ++Depth; Plain = false; }
                else if (Reader.isEndElement()) --Depth;
                else if (Reader.isCharacters()) Text += Reader.text();
                else Plain = false;
                Raw += Serialized(Reader);
            }
            if (Plain) Out.nodes_.append({Id, Name, Tag, Text});
            else Out.nodes_.append({{}, Name, {}, Raw});
        }
        if (Reader.hasError()) return Fail("comic-info-xml");
        if (!Done) return Fail("comic-info-root");
        return Out;
    }

    QByteArray ComicInfo::ToXml() const
    {
        QString Out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" + prolog_ + "<ComicInfo" + rootAttributes_ + ">\n";
        for (const auto& Value : nodes_)
        {
            if (!Value.field_) Out += "  " + Value.text_ + '\n';
            else if (Value.field_ == Field::Pages)
            {
                if (pages_.isEmpty() && pagesOther_.isEmpty()) continue;
                Out += "  <Pages" + Value.attributes_ + ">\n";
                for (const auto& Page : pages_) Out += "    " + WritePage(Page) + '\n';
                Out += pagesOther_ + "  </Pages>\n";
            }
            else if (!Value.text_.isEmpty())
                Out += "  <" + Value.name_ + Value.attributes_ + '>' + Escaped(Value.text_) + "</" + Value.name_ + ">\n";
        }
        return (Out + "</ComicInfo>\n" + epilog_).toUtf8();
    }

    qsizetype ComicInfo::find(Field Id) const
    {
        for (qsizetype I = 0; I < nodes_.size(); ++I) if (nodes_[I].field_ == Id) return I;
        return -1;
    }
    qsizetype ComicInfo::insertionPoint(Field Id) const
    {
        qsizetype At = 0;
        for (qsizetype I = 0; I < nodes_.size(); ++I)
        {
            const auto Known = nodes_[I].field_ ? nodes_[I].field_ : FieldFromName(nodes_[I].name_);
            if (Known && *Known < Id) At = I + 1;
        }
        // Before the first later element a document without earlier ones keeps its comments on top.
        if (!At) while (At < nodes_.size() && nodes_[At].name_.isEmpty()) ++At;
        return At;
    }
    void ComicInfo::removeAll(Field Id)
    {
        const auto Name = FieldName(Id);
        nodes_.removeIf([&](const Node& Value) { return Value.field_ == Id || Value.name_ == Name; });
    }
    QString ComicInfo::Value(Field Id) const
    {
        const auto At = find(Id);
        return At < 0 || Id == Field::Pages ? QString{} : nodes_[At].text_;
    }
    void ComicInfo::Set(Field Id, const QString& Value)
    {
        if (Id == Field::Pages) return;
        const auto Text = Allowed(Value);
        if (Text.trimmed().isEmpty()) { removeAll(Id); return; }
        if (const auto At = find(Id); At >= 0) nodes_[At].text_ = Text;
        else
        {
            // An element of this name which could not be edited gives way to the new value.
            removeAll(Id);
            nodes_.insert(insertionPoint(Id), {Id, FieldName(Id), {}, Text});
        }
    }
    std::optional<int> ComicInfo::Integer(Field Id) const
    {
        bool Ok = false; const int Number = Value(Id).trimmed().toInt(&Ok);
        return Ok && Number >= 0 ? std::optional(Number) : std::nullopt;
    }
    void ComicInfo::SetInteger(Field Id, std::optional<int> Value) { Set(Id, Value ? QString::number(*Value) : QString{}); }
    QStringList ComicInfo::ListOf(Field Id) const
    {
        QStringList Out;
        for (const auto& Part : Value(Id).split(',')) if (const auto Text = Part.simplified(); !Text.isEmpty() && !Out.contains(Text)) Out << Text;
        return Out;
    }
    void ComicInfo::SetList(Field Id, const QStringList& Values)
    {
        QStringList Out;
        // Readers split at commas, so a name cannot contain one.
        for (auto Text : Values) if (Text = Text.replace(',', ' ').simplified(); !Text.isEmpty() && !Out.contains(Text)) Out << Text;
        Set(Id, Out.join(", "));
    }
    void ComicInfo::SetPages(QList<Page> Pages)
    {
        for (auto& Value : Pages)
        {
            if (Value.type_ == "Story") Value.type_.clear();
            Value.bookmark_ = Allowed(Value.bookmark_);
        }
        pages_ = std::move(Pages);
        if (pages_.isEmpty() && pagesOther_.isEmpty()) removeAll(Field::Pages);
        else if (find(Field::Pages) < 0) nodes_.insert(insertionPoint(Field::Pages), {Field::Pages, FieldName(Field::Pages), {}, {}});
    }
    bool ComicInfo::IsEmpty() const { return Fields().isEmpty() && UnknownElements().isEmpty(); }
    QList<Field> ComicInfo::Fields() const
    {
        QList<Field> Out;
        for (const auto& Value : nodes_)
            if (Value.field_ && (Value.field_ == Field::Pages ? !pages_.isEmpty() : !Value.text_.trimmed().isEmpty())) Out << *Value.field_;
        return Out;
    }
    QStringList ComicInfo::UnknownElements() const
    {
        QStringList Out;
        for (const auto& Value : nodes_) if (!Value.field_ && !Value.name_.isEmpty() && !Out.contains(Value.name_)) Out << Value.name_;
        return Out;
    }
    QList<Field> ComicInfo::Changed(const ComicInfo& Before) const
    {
        QList<Field> Out;
        for (int I = 0; I < int(Field::FieldCount); ++I)
        {
            const auto Id = Field(I);
            if (Id == Field::Pages ? pages_ != Before.pages_ : Value(Id) != Before.Value(Id)) Out << Id;
        }
        return Out;
    }
    QList<FieldIssue> ComicInfo::Validate() const
    {
        QList<FieldIssue> Out;
        const auto Add = [&](Field Id, const char* Code) { Out.append({Id, QString::fromLatin1(Code)}); };
        for (int I = 0; I < int(Field::FieldCount); ++I)
        {
            const auto Id = Field(I); const auto Text = Value(Id).trimmed();
            if (Text.isEmpty()) continue;
            bool Ok = true;
            if (IsNumeric(Id)) { (void)Text.toInt(&Ok); if (!Ok) { Add(Id, "number"); continue; } }
            if (Id == Field::Month && Text != "-1" && (Text.toInt() < 1 || Text.toInt() > 12)) Add(Id, "month");
            else if (Id == Field::Day && Text != "-1")
            {
                const auto Year = Integer(Field::Year), Month = Integer(Field::Month);
                const int Last = Month && *Month >= 1 && *Month <= 12 ? QDate(Year && *Year > 0 ? *Year : 2000, *Month, 1).daysInMonth() : 31;
                if (Text.toInt() < 1 || Text.toInt() > Last) Add(Id, "day");
            }
            else if (Id == Field::Manga && !MangaValues().contains(Text)) Add(Id, "value");
            else if (Id == Field::BlackAndWhite && !QStringList{"Unknown", "No", "Yes"}.contains(Text)) Add(Id, "value");
            else if (Id == Field::AgeRating && !AgeRatings().contains(Text)) Add(Id, "value");
            else if (Id == Field::GTIN && !NormalizedGtin(Text)) Add(Id, "gtin");
            else if (Id == Field::CommunityRating)
            {
                const auto Rating = Text.toDouble(&Ok);
                if (!Ok || Rating < 0 || Rating > 5) Add(Id, "rating");
            }
        }
        const auto Types = PageTypes(); const auto Count = Integer(Field::PageCount);
        for (const auto& Page : pages_)
        {
            const auto Parts = Page.type_.split(' ', Qt::SkipEmptyParts);
            if (Page.image_ < 0 || (Count && *Count > 0 && Page.image_ >= *Count)) { Add(Field::Pages, "page"); break; }
            if (!std::ranges::all_of(Parts, [&](const QString& Part) { return Types.contains(Part); })) { Add(Field::Pages, "page-type"); break; }
        }
        return Out;
    }

    QStringList AgeRatings()
    {
        return {"Unknown", "Adults Only 18+", "Early Childhood", "Everyone", "Everyone 10+", "G", "Kids to Adults", "M", "MA15+", "Mature 17+",
            "PG", "R18+", "Rating Pending", "Teen", "X18+"};
    }
    QStringList MangaValues() { return {"Unknown", "No", "Yes", "YesAndRightToLeft"}; }
    QStringList PageTypes()
    {
        return {"FrontCover", "InnerCover", "Roundup", "Story", "Advertisement", "Editorial", "Letters", "Preview", "BackCover", "Other", "Deleted"};
    }
    QString AgeRatingFor(int MinimumAge)
    {
        if (MinimumAge < 0) return {};
        return MinimumAge >= 18 ? "Adults Only 18+" : MinimumAge >= 15 ? "MA15+" : MinimumAge >= 12 ? "Teen" : "Everyone";
    }
    std::optional<QString> NormalizedGtin(const QString& Text)
    {
        QString Digits;
        for (const auto C : Text)
        {
            if (C.unicode() < 128 && (C.isDigit() || (C.toUpper() == 'X' && Digits.size() == 9))) Digits += C.toUpper();
            else if (C != '-' && !C.isSpace()) return {};
        }
        if (Digits.size() == 10)
        {
            int Sum = 0;
            for (int I = 0; I < 10; ++I) Sum += (Digits[I] == 'X' ? 10 : Digits[I].digitValue()) * (10 - I);
            return Sum % 11 == 0 ? std::optional(Digits) : std::nullopt;
        }
        if ((Digits.size() != 8 && Digits.size() != 12 && Digits.size() != 13) || Digits.contains('X') || Digits.count('0') == Digits.size() || !CheckDigit(Digits)) return {};
        return Digits;
    }
    QString PlainText(const QString& Html)
    {
        static const QRegularExpression Hidden(R"(<(script|style)\b.*?</\1\s*>|<!--.*?-->)",
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression Break(R"(<br\b[^>]*>|</(?:p|div|li|h[1-6]|tr)\s*>)", QRegularExpression::CaseInsensitiveOption);
        // "3 < 5" is text, not a tag.
        static const QRegularExpression Tag(R"(</?[A-Za-z][^<>]*>)");
        static const QRegularExpression Entity(R"(&(?:#(\d{1,7})|#[xX]([0-9A-Fa-f]{1,6})|(amp|lt|gt|quot|apos|nbsp|middot|hellip|lsquo|rsquo|ldquo|rdquo));)");
        auto Text = Html; Text.replace("\r\n", "\n").replace('\r', '\n');
        Text.remove(Hidden).replace(Break, "\n").remove(Tag);
        static const QHash<QString, QChar> Named{{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}, {"middot", QChar(0xB7)},
            {"hellip", QChar(0x2026)}, {"lsquo", QChar(0x2018)}, {"rsquo", QChar(0x2019)}, {"ldquo", QChar(0x201C)}, {"rdquo", QChar(0x201D)}};
        QString Out; qsizetype At = 0;
        for (auto Matches = Entity.globalMatch(Text); Matches.hasNext();)
        {
            const auto Match = Matches.next(); Out += QStringView(Text).mid(At, Match.capturedStart() - At); At = Match.capturedEnd();
            if (Match.hasCaptured(3)) { Out += Named.value(Match.captured(3)); continue; }
            const char32_t Code = Match.hasCaptured(1) ? Match.captured(1).toUInt() : Match.captured(2).toUInt(nullptr, 16);
            if (Code == 0xA0) Out += ' '; else if (XmlCharacter(Code)) Out += QString::fromUcs4(&Code, 1);
        }
        Out += QStringView(Text).mid(At);
        QStringList Lines;
        for (const auto& Line : Out.split('\n'))
        {
            const auto Clean = Line.simplified();
            // One blank line separates paragraphs.
            if (!Clean.isEmpty() || (!Lines.isEmpty() && !Lines.back().isEmpty())) Lines << Clean;
        }
        while (!Lines.isEmpty() && Lines.back().isEmpty()) Lines.removeLast();
        return Lines.join('\n');
    }
}
