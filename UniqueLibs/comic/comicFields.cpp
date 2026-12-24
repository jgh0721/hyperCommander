#include "stdafx.h"
#include "comicFields.hpp"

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
#include <QUrl>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicFields, "hc.comic.fields")

namespace hc::comic
{
    namespace
    {
        struct Info { Key key_; const char* name_; const char* label_; Input input_; };
        constexpr Info Keys[]{
            {Key::Series, "series", QT_TRANSLATE_NOOP("ComicFields", "시리즈"), Input::Text},
            {Key::Volume, "volume", QT_TRANSLATE_NOOP("ComicFields", "권"), Input::Number},
            {Key::Count, "count", QT_TRANSLATE_NOOP("ComicFields", "총 권수"), Input::Number},
            {Key::Creators, "creators", QT_TRANSLATE_NOOP("ComicFields", "글 · 그림"), Input::Text},
            {Key::Writer, "writer", QT_TRANSLATE_NOOP("ComicFields", "글"), Input::Text},
            {Key::Penciller, "penciller", QT_TRANSLATE_NOOP("ComicFields", "그림"), Input::Text},
            {Key::Translator, "translator", QT_TRANSLATE_NOOP("ComicFields", "옮긴이"), Input::Text},
            {Key::Publisher, "publisher", QT_TRANSLATE_NOOP("ComicFields", "출판사"), Input::Text},
            {Key::Date, "date", QT_TRANSLATE_NOOP("ComicFields", "발행일"), Input::Text},
            {Key::Topics, "topics", QT_TRANSLATE_NOOP("ComicFields", "장르 · 태그"), Input::List},
            {Key::Genre, "genre", QT_TRANSLATE_NOOP("ComicFields", "장르"), Input::List},
            {Key::Tags, "tags", QT_TRANSLATE_NOOP("ComicFields", "태그"), Input::List},
            {Key::AgeRating, "ageRating", QT_TRANSLATE_NOOP("ComicFields", "이용 연령"), Input::Choice},
            {Key::Title, "title", QT_TRANSLATE_NOOP("ComicFields", "책 이름"), Input::Text},
            {Key::Format, "format", QT_TRANSLATE_NOOP("ComicFields", "형식"), Input::Choice},
            {Key::Gtin, "gtin", "ISBN", Input::Text},
            {Key::Web, "web", QT_TRANSLATE_NOOP("ComicFields", "상품 주소"), Input::Text},
            {Key::Language, "language", QT_TRANSLATE_NOOP("ComicFields", "언어"), Input::Choice},
            {Key::Manga, "manga", QT_TRANSLATE_NOOP("ComicFields", "읽는 방향"), Input::Choice},
            {Key::BlackAndWhite, "blackAndWhite", QT_TRANSLATE_NOOP("ComicFields", "흑백"), Input::Choice},
            {Key::Summary, "summary", QT_TRANSLATE_NOOP("ComicFields", "책 소개"), Input::Paragraph},
            {Key::Rating, "rating", QT_TRANSLATE_NOOP("ComicFields", "별점"), Input::Text}};
        const Info& Find(Key Id)
        {
            for (const auto& Item : Keys) if (Item.key_ == Id) return Item;
            return Keys[0];
        }
        QString Tr(const char* Text) { return QCoreApplication::translate("ComicFields", Text); }
        QStringList Names(const QString& Text)
        {
            QStringList Out;
            for (const auto& Part : Text.split(',')) if (const auto Name = Part.simplified(); !Name.isEmpty() && !Out.contains(Name)) Out << Name;
            return Out;
        }
        std::optional<QString> Number(const QString& Text, bool Fraction)
        {
            static const QRegularExpression Whole(QStringLiteral("^\\d{1,6}$")), Part(QStringLiteral("^\\d{1,6}(?:\\.\\d{1,3})?$"));
            const auto Trimmed = Text.trimmed();
            if (Trimmed.isEmpty()) return QString{};
            if (!(Fraction ? Part : Whole).match(Trimmed).hasMatch()) return std::nullopt;
            // "01" sorts and reads as 1 in the comic servers.
            auto Out = Trimmed;
            while (Out.size() > 1 && Out[0] == '0' && Out[1] != '.') Out.remove(0, 1);
            return Out;
        }
    }

    QString KeyName(Key Id) { return QString::fromLatin1(Find(Id).name_); }
    std::optional<Key> KeyFromName(QStringView Name)
    {
        for (const auto& Item : Keys) if (Name == QLatin1StringView(Item.name_)) return Item.key_;
        return std::nullopt;
    }
    QString Caption(Key Id, bool Chapter)
    {
        if (Chapter && Id == Key::Volume) return Tr(QT_TRANSLATE_NOOP("ComicFields", "화"));
        return Tr(Find(Id).label_);
    }
    Input InputOf(Key Id) { return Find(Id).input_; }

    QList<Choice> ChoicesOf(Key Id)
    {
        const Choice None{{}, Tr(QT_TRANSLATE_NOOP("ComicFields", "없음"))};
        switch (Id) {
        case Key::AgeRating: {
            QList<Choice> Out{None, {AgeRatingFor(0), Tr(QT_TRANSLATE_NOOP("ComicFields", "전체 (Everyone)"))}, {AgeRatingFor(12), Tr(QT_TRANSLATE_NOOP("ComicFields", "12세 (Teen)"))},
                {AgeRatingFor(15), Tr(QT_TRANSLATE_NOOP("ComicFields", "15세 (MA15+)"))}, {AgeRatingFor(19), Tr(QT_TRANSLATE_NOOP("ComicFields", "19세 (Adults Only 18+)"))}};
            for (const auto& Name : AgeRatings()) if (std::ranges::none_of(Out, [&](const auto& Item) { return Item.value_ == Name; })) Out.append({Name, Name});
            return Out;
        }
        case Key::Format:
            return {None, {"One-Shot", Tr(QT_TRANSLATE_NOOP("ComicFields", "단편 (One-Shot)"))}, {"Special", Tr(QT_TRANSLATE_NOOP("ComicFields", "외전 · 특별편 (Special)"))},
                {"Omnibus", Tr(QT_TRANSLATE_NOOP("ComicFields", "합본 (Omnibus)"))}};
        case Key::Language:
            return {None, {"ko", Tr(QT_TRANSLATE_NOOP("ComicFields", "한국어 (ko)"))}, {"ja", Tr(QT_TRANSLATE_NOOP("ComicFields", "일본어 (ja)"))},
                {"en", Tr(QT_TRANSLATE_NOOP("ComicFields", "영어 (en)"))}, {"zh", Tr(QT_TRANSLATE_NOOP("ComicFields", "중국어 (zh)"))},
                {"fr", Tr(QT_TRANSLATE_NOOP("ComicFields", "프랑스어 (fr)"))}, {"de", Tr(QT_TRANSLATE_NOOP("ComicFields", "독일어 (de)"))},
                {"es", Tr(QT_TRANSLATE_NOOP("ComicFields", "스페인어 (es)"))}};
        case Key::Manga:
            return {None, {"No", Tr(QT_TRANSLATE_NOOP("ComicFields", "왼쪽→오른쪽"))}, {"YesAndRightToLeft", Tr(QT_TRANSLATE_NOOP("ComicFields", "오른쪽→왼쪽"))},
                {"Yes", Tr(QT_TRANSLATE_NOOP("ComicFields", "만화, 방향 모름"))}};
        case Key::BlackAndWhite:
            return {{{}, Tr(QT_TRANSLATE_NOOP("ComicFields", "모름"))}, {"Yes", Tr(QT_TRANSLATE_NOOP("ComicFields", "흑백"))}, {"No", Tr(QT_TRANSLATE_NOOP("ComicFields", "컬러"))}};
        default: return {};
        }
    }
    QList<Field> ElementsOf(Key Id)
    {
        switch (Id) {
        case Key::Series: return {Field::Series};
        case Key::Volume: return {Field::Volume, Field::Number};
        case Key::Count: return {Field::Count};
        case Key::Creators: return {Field::Writer, Field::Penciller};
        case Key::Writer: return {Field::Writer};
        case Key::Penciller: return {Field::Penciller};
        case Key::Translator: return {Field::Translator};
        case Key::Publisher: return {Field::Publisher};
        case Key::Date: return {Field::Year, Field::Month, Field::Day};
        case Key::Topics: return {Field::Genre, Field::Tags};
        case Key::Genre: return {Field::Genre};
        case Key::Tags: return {Field::Tags};
        case Key::AgeRating: return {Field::AgeRating};
        case Key::Title: return {Field::Title};
        case Key::Format: return {Field::Format};
        case Key::Gtin: return {Field::GTIN};
        case Key::Web: return {Field::Web};
        case Key::Language: return {Field::LanguageISO};
        case Key::Manga: return {Field::Manga};
        case Key::BlackAndWhite: return {Field::BlackAndWhite};
        case Key::Summary: return {Field::Summary};
        case Key::Rating: return {Field::CommunityRating};
        }
        return {};
    }
    QStringList SplitNames(const QString& Text) { return Names(Text); }

    QString Compose(Key Id, const std::function<QString(Field)>& Value, NumberElement Target)
    {
        const auto Positive = [&](Field Element) { const auto Text = Value(Element); return Text.startsWith('-') ? QString{} : Text; };
        switch (Id) {
        case Key::Volume: return Positive(Target == NumberElement::Volume ? Field::Volume : Field::Number);
        case Key::Count: return Positive(Field::Count);
        case Key::Creators: {
            const auto Writer = Value(Field::Writer), Penciller = Value(Field::Penciller);
            if (Writer == Penciller || Penciller.isEmpty()) return Writer;
            // The slash keeps the two roles apart when only this input is shown.
            return Writer + QStringLiteral(" / ") + Penciller;
        }
        case Key::Date: {
            const auto Year = Positive(Field::Year), Month = Positive(Field::Month), Day = Positive(Field::Day);
            if (Year.isEmpty()) return {};
            auto Text = Year.rightJustified(4, '0');
            if (Month.isEmpty()) return Text;
            Text += '-' + Month.rightJustified(2, '0');
            return Day.isEmpty() ? Text : Text + '-' + Day.rightJustified(2, '0');
        }
        case Key::Topics: {
            auto All = Names(Value(Field::Genre));
            for (const auto& Name : Names(Value(Field::Tags))) if (!All.contains(Name)) All << Name;
            return All.join(QStringLiteral(", "));
        }
        case Key::Genre: case Key::Tags: return Names(Value(ElementsOf(Id).first())).join(QStringLiteral(", "));
        default: return Value(ElementsOf(Id).first());
        }
    }
    std::optional<ElementValues> Split(Key Id, const QString& Text, const std::function<QString(Field)>& Value, NumberElement Target)
    {
        const auto Clean = InputOf(Id) == Input::Paragraph ? Text.trimmed() : Text.simplified();
        switch (Id) {
        case Key::Volume: {
            // A volume is a whole number in the schema; "12.5" needs Number.
            if (Target == NumberElement::Volume && Clean.contains('.')) {
                const auto Value = Number(Clean, true);
                if (!Value) return std::nullopt;
                return ElementValues{{Field::Volume, {}}, {Field::Number, *Value}};
            }
            const auto Value = Number(Clean, Target == NumberElement::Number);
            if (!Value) return std::nullopt;
            return ElementValues{{Target == NumberElement::Volume ? Field::Volume : Field::Number, *Value}};
        }
        case Key::Count: {
            const auto Value = Number(Clean, false);
            if (!Value) return std::nullopt;
            return ElementValues{{Field::Count, *Value}};
        }
        case Key::Creators: {
            const auto At = Clean.indexOf('/');
            const auto Writer = Names(At < 0 ? Clean : Clean.left(At)).join(QStringLiteral(", "));
            const auto Penciller = At < 0 ? Writer : Names(Clean.mid(At + 1)).join(QStringLiteral(", "));
            return ElementValues{{Field::Writer, Writer}, {Field::Penciller, Penciller}};
        }
        case Key::Writer: case Key::Penciller: case Key::Translator: case Key::Genre: case Key::Tags:
            return ElementValues{{ElementsOf(Id).first(), Names(Clean).join(QStringLiteral(", "))}};
        case Key::Topics: {
            // A name stays where it was. A new one is a genre.
            const auto Tags = Names(Value(Field::Tags));
            QStringList Genre, Rest;
            for (const auto& Name : Names(Clean)) (Tags.contains(Name) && !Names(Value(Field::Genre)).contains(Name) ? Rest : Genre) << Name;
            return ElementValues{{Field::Genre, Genre.join(QStringLiteral(", "))}, {Field::Tags, Rest.join(QStringLiteral(", "))}};
        }
        case Key::Date: {
            ElementValues Out{{Field::Year, {}}, {Field::Month, {}}, {Field::Day, {}}};
            if (Clean.isEmpty()) return Out;
            static const QRegularExpression Pattern(QStringLiteral(
                "^(\\d{4})(?:\\s*[-./년]\\s*(\\d{1,2})(?:\\s*[-./월]\\s*(\\d{1,2})\\s*[.일]?)?\\s*월?)?\\s*[.년]?$")), Solid(QStringLiteral("^(\\d{4})(\\d{2})(\\d{2})$"));
            auto Match = Solid.match(Clean);
            if (!Match.hasMatch()) Match = Pattern.match(Clean);
            if (!Match.hasMatch()) return std::nullopt;
            const int Year = Match.captured(1).toInt(), Month = Match.captured(2).toInt(), Day = Match.captured(3).toInt();
            if (Year < 1000 || (Match.hasCaptured(2) && !QDate::isValid(Year, Month, Match.hasCaptured(3) ? Day : 1))) return std::nullopt;
            Out[Field::Year] = QString::number(Year);
            if (Match.hasCaptured(2) && Month) Out[Field::Month] = QString::number(Month);
            if (Match.hasCaptured(3) && Day) Out[Field::Day] = QString::number(Day);
            return Out;
        }
        case Key::Gtin: {
            if (Clean.isEmpty()) return ElementValues{{Field::GTIN, {}}};
            const auto Value = NormalizedGtin(Clean);
            if (!Value) return std::nullopt;
            return ElementValues{{Field::GTIN, *Value}};
        }
        case Key::Web: {
            if (Clean.isEmpty()) return ElementValues{{Field::Web, {}}};
            // Several addresses are separated by spaces in the schema.
            QStringList Out;
            for (const auto& Part : Clean.split(' ')) {
                const auto Address = QUrl::fromUserInput(Part);
                if (!Address.isValid() || (Address.scheme() != "http" && Address.scheme() != "https") || !Address.host().contains('.')) return std::nullopt;
                Out << (Part.contains("://") ? Part : QStringLiteral("https://") + Part);
            }
            return ElementValues{{Field::Web, Out.join(' ')}};
        }
        case Key::Rating: {
            if (Clean.isEmpty()) return ElementValues{{Field::CommunityRating, {}}};
            bool Valid = false; const auto Value = Clean.toDouble(&Valid);
            if (!Valid || Value < 0 || Value > 5) return std::nullopt;
            return ElementValues{{Field::CommunityRating, QString::number(Value, 'f', Value == int(Value) ? 0 : 1)}};
        }
        default: return ElementValues{{ElementsOf(Id).first(), Clean}};
        }
    }
    QString Expected(Key Id)
    {
        switch (Id) {
        case Key::Volume: return Tr(QT_TRANSLATE_NOOP("ComicFields", "숫자로 적으세요. 예: 1, 12.5"));
        case Key::Count: return Tr(QT_TRANSLATE_NOOP("ComicFields", "숫자로 적으세요. 예: 12"));
        case Key::Date: return Tr(QT_TRANSLATE_NOOP("ComicFields", "날짜 형식이 맞지 않습니다. 예: 2024, 2024-03, 2024-03-15"));
        case Key::Gtin: return Tr(QT_TRANSLATE_NOOP("ComicFields", "ISBN의 검사 숫자가 맞지 않습니다."));
        case Key::Web: return Tr(QT_TRANSLATE_NOOP("ComicFields", "웹 주소를 적으세요. 예: https://example.com/1"));
        case Key::Rating: return Tr(QT_TRANSLATE_NOOP("ComicFields", "0부터 5까지 적으세요. 예: 4.7"));
        default: return {};
        }
    }
}
