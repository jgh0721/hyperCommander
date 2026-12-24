#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicInfo.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QMap>
#include <functional>

namespace hc::comic
{
    // One input of the forms. Some cover several elements.
    enum class Key
    {
        Series, Volume, Count, Creators, Writer, Penciller, Translator, Publisher, Date, Topics, Genre, Tags,
        AgeRating, Title, Format, Gtin, Web, Language, Manga, BlackAndWhite, Summary, Rating
    };
    enum class Input { Text, Number, List, Choice, Paragraph };
    struct Choice
    {
        // Written to the element; empty removes it.
        QString value_, label_;
    };
    using ElementValues = QMap<Field, QString>;

    // Settings and tests name a key with this text.
    QString KeyName(Key Id);
    std::optional<Key> KeyFromName(QStringView Name);
    // Chapter: the book has a chapter number instead of a volume number.
    QString Caption(Key Id, bool Chapter = false);
    Input InputOf(Key Id);
    QList<Choice> ChoicesOf(Key Id);
    // Elements which the key can write.
    QList<Field> ElementsOf(Key Id);

    // Where the number of a book goes. Existing elements win over the settings.
    enum class NumberElement { Volume, Number };
    // The text of the input.
    QString Compose(Key Id, const std::function<QString(Field)>& Value, NumberElement Target);
    // The elements for a text; without a value the text is not allowed. Elements
    // which the text does not decide are left out.
    std::optional<ElementValues> Split(Key Id, const QString& Text, const std::function<QString(Field)>& Value, NumberElement Target);
    // What is allowed, for the message below an input.
    QString Expected(Key Id);
    QStringList SplitNames(const QString& Text);
}
