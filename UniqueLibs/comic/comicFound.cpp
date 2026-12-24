#include "stdafx.h"
#include "comicFound.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicInfo.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicFound, "hc.comic.found")

namespace hc::comic
{
    namespace
    {
        const QString Kmas = QStringLiteral("만화규장각"), Yes24 = QStringLiteral("YES24");
        constexpr int TitlePoints = 60, AuthorPoints = 25, VolumePoints = 15, SomeVolumes = 10, EditionPoints = 3, Relevant = 50, Apart = 5;

        QString Plain(QString Text) { return Text.replace(QStringLiteral("&amp;"), QStringLiteral("&")).replace(QStringLiteral("&#39;"), QStringLiteral("'")).replace(QStringLiteral("&quot;"), QStringLiteral("\"")).simplified(); }
        QString TextOf(const QJsonValue& Value) { return Value.isDouble() ? QString::number(Value.toInteger()) : Plain(Value.toString()); }
        void Append(QStringList& To, const QStringList& Names) { for (const auto& Name : Names) if (!Name.isEmpty() && !To.contains(Name)) To << Name; }
        QString Joined(const QStringList& Names) { return Names.join(QStringLiteral(", ")); }

        // 1 for the same text, 0 for nothing in common.
        double Likeness(const QString& A, const QString& B)
        {
            if (A == B) return A.isEmpty() ? 0 : 1;
            if (A.isEmpty() || B.isEmpty()) return 0;
            QList<int> Row(B.size() + 1);
            for (int I = 0; I <= B.size(); ++I) Row[I] = I;
            for (int I = 1; I <= A.size(); ++I) {
                int Corner = Row[0]; Row[0] = I;
                for (int J = 1; J <= B.size(); ++J) {
                    const int Up = Row[J];
                    Row[J] = std::min({Up + 1, Row[J - 1] + 1, Corner + (A[I - 1] == B[J - 1] ? 0 : 1)});
                    Corner = Up;
                }
            }
            return 1.0 - double(Row.last()) / double(std::max(A.size(), B.size()));
        }
        QStringList Comparable(const QStringList& Names)
        {
            QStringList Out;
            for (const auto& Name : Names) if (const auto Text = ComparableTitle(Name); !Text.isEmpty() && !Out.contains(Text)) Out << Text;
            return Out;
        }
        QJsonArray ListIn(const QJsonObject& Object, const QString& Name)
        {
            for (auto At = Object.begin(); At != Object.end(); ++At) if (!At.key().compare(Name, Qt::CaseInsensitive) && At.value().isArray()) return At.value().toArray();
            return {};
        }
    }

    FoundPeople ParsePeople(const QString& Text, bool Penciller)
    {
        // The longest role first: "글그림" is not "그림".
        static const QRegularExpression Role(QStringLiteral(R"((?:\s*[(（]\s*|\s+)?(글\s*[·/,&]?\s*그림|그림\s*[·/,&]?\s*글|만화|글|그림|작화|원작자?|지음|저자?|각본|스토리|옮김|옮긴이|번역|역자?|감수|편집?|엮음)\s*[)）]?\s*$)"));
        FoundPeople Out;
        // "글/그림" is a role, the other slashes stand between people.
        auto Source = Plain(Text); Source.replace(QRegularExpression(QStringLiteral(R"(글\s*/\s*그림)")), QStringLiteral("글그림"));
        for (const auto& Part : Source.split(QRegularExpression(QStringLiteral(R"([/|;])")), Qt::SkipEmptyParts)) {
            QStringList Waiting;
            const auto Give = [&](const QString& As) {
                if (As.contains(QStringLiteral("역")) || As.contains(QStringLiteral("옮"))) Append(Out.translators_, Waiting);
                else if (As.contains(QStringLiteral("감수")) || As.startsWith(QStringLiteral("편")) || As.contains(QStringLiteral("엮"))) {}
                else if (As.contains(QStringLiteral("글")) && As.contains(QStringLiteral("그림")) || As == QStringLiteral("만화")) { Append(Out.writers_, Waiting); Append(Out.pencillers_, Waiting); }
                else if (As == QStringLiteral("그림") || As == QStringLiteral("작화")) Append(Out.pencillers_, Waiting);
                else if (As.isEmpty() && Penciller) Append(Out.pencillers_, Waiting);
                else Append(Out.writers_, Waiting);
                Waiting.clear();
            };
            QString Last;
            for (auto Name : Part.split(QRegularExpression(QStringLiteral(R"([,、])")), Qt::SkipEmptyParts)) {
                Name = Name.simplified();
                const auto Found = Role.match(Name);
                // A name can end with such a letter: a role stands apart from it.
                const bool Apart = Found.hasMatch() && (Found.capturedStart() == 0 || !Name[Found.capturedStart()].isLetter());
                if (Apart) { const auto As = Found.captured(1).remove(' '); if (const auto Who = Name.left(Found.capturedStart()).simplified(); !Who.isEmpty()) Waiting << Who; Give(As); Last = As; }
                else if (!Name.isEmpty()) Waiting << Name;
            }
            if (!Waiting.isEmpty()) Give({});
        }
        return Out;
    }

    void SplitShopTitle(const QString& Title, FoundBook& Out)
    {
        static const QRegularExpression Bracket(QStringLiteral(R"([\[(（【<]\s*([^\])）】>]*)\s*[\])）】>])"));
        static const QRegularExpression Shop(QStringLiteral(R"(^(?:고화질|e-?book|전자책|대여|단독|특가|할인|무료|신간|체험판|미리보기|코믹|만화|한정판.*|초판.*|특별판.*|\d+%.*|예약.*|합본|컬러|올컬러|스크롤|단행본|종이책)$)"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression Set(QStringLiteral(R"((?:세트|전\s*\d+\s*권|박스))"));
        auto Text = Plain(Title); Out.title_ = Text;
        for (qsizetype From = 0;;) {
            const auto At = Bracket.match(Text, From);
            if (!At.hasMatch()) break;
            const auto Mark = At.captured(1).simplified();
            const bool Serial = Mark == QStringLiteral("연재"), Bundle = Set.match(Mark).hasMatch(), Web = Mark == QStringLiteral("웹툰");
            Out.chapters_ = Out.chapters_ || Serial; Out.set_ = Out.set_ || Bundle; Out.webtoon_ = Out.webtoon_ || Web;
            if (Serial || Bundle || Web || Shop.match(Mark).hasMatch()) { Text.remove(At.capturedStart(), At.capturedLength()); From = At.capturedStart(); }
            else From = At.capturedEnd();
        }
        // "제목 (상)" is "제목 상" in the name of a file.
        static const QRegularExpression Part(QStringLiteral(R"([(（]\s*(상|중|하|전|후)(?:권)?\s*[)）]\s*$)"));
        Text = Text.replace(Part, QStringLiteral(" \\1")).simplified();
        if (Set.match(Text).hasMatch()) { Out.set_ = true; Text.remove(QRegularExpression(QStringLiteral(R"(\s*(?:세트|박스\s*세트|전\s*\d+\s*권).*$)"))); }
        const auto Name = ParseComicName(Text);
        Out.series_ = Name.title_.isEmpty() ? Text.simplified() : Name.title_;
        // A bracket at the front of a file name is the author. Here it belongs to the title.
        if (!Name.authors_.isEmpty() && Text.startsWith('[')) Out.series_ = QStringLiteral("[%1] %2").arg(Name.authors_.join(QStringLiteral(", ")), Out.series_);
        if (!Name.edition_.isEmpty() && EditionMarks(Out.series_).isEmpty()) Out.series_ += ' ' + Name.edition_;
        if (Name.unit_ == BookName::Unit::Chapter && !Name.unmarked_) Out.chapters_ = true;
        if (Name.first_ && Name.last_) Out.set_ = true;
        else if (Name.volume_) Out.volume_ = Name.volume_;
        else if (bool Good = false; !Name.number_.isEmpty()) { const int Number = Name.number_.toInt(&Good); if (Good) Out.volume_ = Number; }
        Out.complete_ = Out.complete_ || Name.complete_; Out.webtoon_ = Out.webtoon_ || Name.webtoon_;
    }

    QString AgeRatingOf(const QString& Text, bool Adult)
    {
        if (Adult || Text.contains(QStringLiteral("19")) || Text.contains(QStringLiteral("18")) || Text.contains(QStringLiteral("성인")) || Text.contains(QStringLiteral("청소년 이용불가")) || Text.contains(QStringLiteral("청소년이용불가"))) return QStringLiteral("Adults Only 18+");
        if (Text.contains(QStringLiteral("15"))) return QStringLiteral("MA15+");
        if (Text.contains(QStringLiteral("12"))) return QStringLiteral("Teen");
        return Text.contains(QStringLiteral("전체")) || Text.contains(QStringLiteral("모든")) ? QStringLiteral("Everyone") : QString{};
    }
    QString DateOf(const QString& Text)
    {
        static const QRegularExpression Pattern(QStringLiteral(R"((\d{4})\s*[-./년]?\s*(\d{1,2})\s*[-./월]?\s*(\d{1,2}))"));
        const auto Found = Pattern.match(Text);
        const QDate Date(Found.captured(1).toInt(), Found.captured(2).toInt(), Found.captured(3).toInt());
        return Date.isValid() && Date.year() > 1800 ? Date.toString(Qt::ISODate) : QString{};
    }
    QString PlainSummary(const QString& Html)
    {
        auto Text = Html; Text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        Text.replace(QRegularExpression(QStringLiteral(R"(<\s*(?:br\s*/?|/p|/div|/li)\s*>)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral("\n"));
        Text.remove(QRegularExpression(QStringLiteral(R"(<(?:script|style)\b.*?</(?:script|style)\s*>)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption));
        Text.remove(QRegularExpression(QStringLiteral("<[a-zA-Z/!][^>]*>")));
        static const QList<std::pair<QString, QString>> Entities{{"&nbsp;", " "}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"}, {"&hellip;", QStringLiteral("…")}, {"&lsquo;", QStringLiteral("‘")}, {"&rsquo;", QStringLiteral("’")},
            {"&ldquo;", QStringLiteral("“")}, {"&rdquo;", QStringLiteral("”")}, {"&middot;", QStringLiteral("·")}, {"&amp;", "&"}};
        for (const auto& [From, To] : Entities) Text.replace(From, To);
        QStringList Lines;
        for (const auto& Line : Text.split('\n')) { const auto One = Line.simplified(); if (!One.isEmpty() || (!Lines.isEmpty() && !Lines.last().isEmpty())) Lines << One; }
        while (!Lines.isEmpty() && Lines.last().isEmpty()) Lines.removeLast();
        return Lines.join('\n').left(20000);
    }
    bool IsSalesTag(const QString& Tag)
    {
        static const QRegularExpression Sales(QStringLiteral(R"(^#?(?:별점|평점|리뷰|조회|판매|\d+권\s*이[상하]|\d+원|\d+화\s*이[상하]|무료|할인|대여|이벤트|신간|완결|연재중|단행본|독점|선공개|기다리면|쿠폰|리다무|.*이벤트|RIDI|리디).*$)"), QRegularExpression::CaseInsensitiveOption);
        return Sales.match(Tag.simplified()).hasMatch();
    }

    ServiceReply ParseKmas(const QByteArray& Bytes)
    {
        ServiceReply Out; const auto Json = QJsonDocument::fromJson(Bytes);
        if (!Json.isObject()) { Out.error_ = QStringLiteral("comic-online-response"); return Out; }
        const auto Root = Json.object(), Result = Root["result"].toObject();
        if (Result["resultState"].toString().compare(QStringLiteral("success"), Qt::CaseInsensitive)) {
            // The service answers every failure with 200; a wrong key is told only by its text.
            const auto Reason = Result["resultMessage"].toString();
            Out.error_ = Reason.contains(QStringLiteral("키")) || Reason.contains(QStringLiteral("인증")) ? QStringLiteral("comic-online-key")
                : Reason.contains(QStringLiteral("초과")) || Reason.contains(QStringLiteral("트래픽")) ? QStringLiteral("comic-online-limit") : QStringLiteral("comic-online-response");
            return Out;
        }
        // The document does not show whether the list is inside the result.
        auto Items = ListIn(Result, QStringLiteral("itemList")); if (Items.isEmpty()) Items = ListIn(Root, QStringLiteral("itemList"));
        Out.total_ = TextOf(Result["totalCount"]).toInt();
        for (const auto& Value : Items) {
            const auto Item = Value.toObject(); const auto Get = [&](const char* Name) { return TextOf(Item[QLatin1StringView(Name)]); };
            const auto Kind = Get("listSeCd"); if (!Kind.isEmpty() && Kind != "1" && Kind != "2") continue;
            FoundBook Book; Book.service_ = Kmas; Book.id_ = Get("mastrId");
            SplitShopTitle(Get("title").isEmpty() ? Get("prdctNm") : Get("title"), Book); if (Book.title_.isEmpty()) continue;
            // The name of the work is the better series, unless it is the name of the volume again.
            if (const auto Work = Get("prdctNm"); !Work.isEmpty()) { FoundBook Named; SplitShopTitle(Work, Named); if (!Named.series_.isEmpty()) Book.series_ = Named.series_; if (!Book.volume_) Book.volume_ = Named.volume_; }
            const auto Story = ParsePeople(Get("sntncWritrNm")), Art = ParsePeople(Get("pictrWritrNm"), true);
            Book.writers_ = Story.writers_; Append(Book.writers_, Story.pencillers_); Book.pencillers_ = Art.pencillers_; Append(Book.pencillers_, Art.writers_); Book.translators_ = Story.translators_;
            Book.publisher_ = Get("plscmpnIdNm"); Book.genre_ = Get("mainGenreCdNm"); Book.summary_ = PlainSummary(Item["outline"].toString()); Book.age_ = AgeRatingOf(Get("ageGradCdNm"));
            Book.date_ = DateOf(Get("pblicteDe")); Book.isbn_ = Get("isbn").remove('-'); Book.webtoon_ = Book.webtoon_ || Kind == "1" || Get("webtoonPusryYn") == "Y"; Book.chapters_ = Book.chapters_ || Book.webtoon_;
            Book.complete_ = Book.complete_ || Get("fnshYn") == "Y"; if (const auto Country = Get("orginlNationCd"); !Country.isEmpty()) Book.country_ = Country == "KOR" ? QStringLiteral("KR") : Country.left(3);
            if (const QUrl Cover(Get("imageDownloadUrl")); Cover.isValid() && Cover.scheme() == "https") Book.cover_ = Cover.toString();
            Out.books_ << Book;
        }
        return Out;
    }
    ServiceReply ParseYes24(const QByteArray& Bytes)
    {
        ServiceReply Out; const auto Json = QJsonDocument::fromJson(Bytes);
        if (!Json.isObject()) { Out.error_ = QStringLiteral("comic-online-response"); return Out; }
        const auto Root = Json.object(), Data = Root["data"].toObject();
        if (!Root["success"].toBool()) {
            const auto Code = Root["errorCode"].toString();
            if (Code != "SEARCH_001" && Code != "GOODS_001" && Code != "GOODS_002") Out.error_ = Code.startsWith("AUTH") ? QStringLiteral("comic-online-key") : Code.startsWith("RATE") ? QStringLiteral("comic-online-limit") : QStringLiteral("comic-online-response");
            return Out;
        }
        Out.total_ = Data["totalCount"].toInt();
        for (const auto& Value : Data["items"].toArray()) {
            const auto Item = Value.toObject(); const auto Get = [&](const char* Name) { return TextOf(Item[QLatin1StringView(Name)]); };
            const auto Kind = Get("goodsType") + ' ' + Get("goodsSortNm");
            if (!Kind.contains(QStringLiteral("도서")) && !Kind.contains(QStringLiteral("책")) && !Kind.contains(QStringLiteral("만화")) && !Kind.contains(QStringLiteral("book"), Qt::CaseInsensitive)) continue;
            FoundBook Book; Book.service_ = Yes24; Book.id_ = Get("itemId"); SplitShopTitle(Get("title"), Book); if (Book.title_.isEmpty()) continue;
            const auto People = ParsePeople(Get("author")); Book.writers_ = People.writers_; Book.pencillers_ = People.pencillers_; Book.translators_ = People.translators_;
            Book.publisher_ = Get("publisher"); Book.date_ = DateOf(Get("publishDate")); Book.isbn_ = Get("isbn13").remove('-'); Book.age_ = AgeRatingOf({}, Get("adultYn") == "Y");
            Book.summary_ = PlainSummary(Item["contentDetail"].toObject()["bookIntroduction"].toString()); Book.rating_ = Item["starScore"].toDouble() / 2;
            if (const auto Translation = Get("originalTranslation"); !Translation.isEmpty()) Book.country_ = Translation == "N" || Translation == QStringLiteral("아니오") ? QStringLiteral("KR") : QStringLiteral("XX");
            else if (!Book.translators_.isEmpty() || !Get("originalTitle").isEmpty()) Book.country_ = QStringLiteral("XX");
            if (const QUrl Link(Get("link")); Link.scheme() == "https" && (Link.host() == "yes24.com" || Link.host().endsWith(".yes24.com"))) Book.url_ = Link.toString();
            if (const QUrl Cover(Get("cover")); Cover.scheme() == "https" && Cover.host().endsWith(".yes24.com")) Book.cover_ = Cover.toString();
            Out.books_ << Book;
        }
        return Out;
    }

    FoundValue FoundWork::ValueOf(int Volume, Key Id) const
    {
        for (const auto& Book : volumes_.value(Volume)) {
            QString Text;
            switch (Id) {
            case Key::Title: Text = Book.title_; break;
            case Key::Date: Text = Book.date_; break;
            case Key::Gtin: Text = Book.isbn_; break;
            case Key::Web: Text = Book.url_; break;
            case Key::Summary: Text = Book.summary_; break;
            case Key::Rating: Text = Book.rating_ > 0 ? QString::number(Book.rating_, 'g', 3) : QString{}; break;
            default: break;
            }
            if (!Text.isEmpty()) return {Text, QObject::tr("%1 · %2").arg(Book.service_, chapters_ ? QObject::tr("%1화").arg(Volume) : QObject::tr("%1권").arg(Volume))};
        }
        return {};
    }
    QString FoundWork::Detail(bool Publisher) const
    {
        QStringList Out{authors_.isEmpty() ? QObject::tr("작가 모름") : authors_.join(QStringLiteral(", "))};
        if (Publisher && !publisher_.isEmpty()) Out << publisher_;
        const int Count = count_.value_or(highest_);
        if (Count > 0) Out << (chapters_ ? QObject::tr("%1화").arg(Count) : QObject::tr("%1권").arg(Count)) + (complete_ ? QObject::tr(" 완결") : QString{});
        else if (webtoon_) Out << QObject::tr("웹툰");
        return Out.join(QStringLiteral(" · "));
    }
    QString FoundWork::Address(const std::optional<int>& Volume) const
    {
        if (Volume) if (const auto One = ValueOf(*Volume, Key::Web); !One.text_.isEmpty()) return One.text_;
        return values_.value(Key::Web).text_;
    }

    QList<FoundWork> GroupWorks(const QList<FoundBook>& Books)
    {
        QList<FoundWork> Out;
        const auto Same = [](const FoundWork& Work, const FoundBook& Book) {
            // Different people: two works with one title. Unknown people can be the same.
            const auto A = Comparable(Work.authors_), B = Comparable(Book.writers_ + Book.pencillers_);
            return A.isEmpty() || B.isEmpty() || std::ranges::any_of(A, [&](const auto& Name) { return B.contains(Name); });
        };
        const auto Name = [](const QString& Title, bool Chapters) { auto Marks = EditionMarks(Title); Marks.sort(); return ComparableTitle(Title) + '|' + Marks.join('|') + (Chapters ? "|c" : "|v"); };
        for (const auto& Book : Books) {
            const auto Id = Name(Book.series_, Book.chapters_);
            qsizetype At = -1;
            for (qsizetype I = 0; I < Out.size() && At < 0; ++I) if (Name(Out[I].title_, Out[I].chapters_) == Id && Same(Out[I], Book)) At = I;
            if (At < 0) { At = Out.size(); Out << FoundWork{}; Out[At].title_ = Book.series_; Out[At].chapters_ = Book.chapters_; }
            auto& Work = Out[At];
            const auto Put = [&](Key Id, const QString& Text) { if (!Text.isEmpty() && !Work.values_.contains(Id)) Work.values_[Id] = {Text, Book.service_}; };
            if (!Work.services_.contains(Book.service_)) Work.services_ << Book.service_;
            if (Work.authors_.isEmpty()) { Append(Work.authors_, Book.writers_); Append(Work.authors_, Book.pencillers_); }
            if (Work.publisher_.isEmpty()) Work.publisher_ = Book.publisher_;
            if (Work.country_.isEmpty()) Work.country_ = Book.country_;
            // The first volume shows the work best.
            if (Work.cover_.isEmpty() || (Book.volume_ == 1 && !Book.cover_.isEmpty() && !Work.volumes_.contains(1))) Work.cover_ = Book.cover_;
            Put(Key::Series, Book.series_); Put(Key::Writer, Joined(Book.writers_)); Put(Key::Penciller, Joined(Book.pencillers_)); Put(Key::Translator, Joined(Book.translators_)); Put(Key::Publisher, Book.publisher_);
            Put(Key::Genre, Book.genre_); Put(Key::Tags, Joined(Book.tags_)); Put(Key::AgeRating, Book.age_);
            if (!Book.volume_) { Put(Key::Web, Book.url_); Put(Key::Summary, Book.summary_); if (Book.rating_ > 0) Put(Key::Rating, QString::number(Book.rating_, 'g', 3)); }
            Work.complete_ = Work.complete_ || Book.complete_; Work.webtoon_ = Work.webtoon_ || Book.webtoon_; if (Book.count_) Work.count_ = std::max(*Book.count_, Work.count_.value_or(0));
            if (Book.volume_ && !Book.set_) { Work.highest_ = std::max(Work.highest_, *Book.volume_); Work.volumes_[*Book.volume_] << Book; }
        }
        // One person for both is told once by YES24 ("지음").
        for (auto& Work : Out) if (const auto Writer = Work.values_.value(Key::Writer); !Writer.text_.isEmpty() && !Work.values_.contains(Key::Penciller) && Writer.label_ == Yes24) Work.values_[Key::Penciller] = Writer;
        return Out;
    }

    QString WantedWork::Query() const { return authors_.isEmpty() ? title_ : title_ + ' ' + authors_.first(); }
    QString WantedWork::Id() const { return ComparableTitle(title_) + '|' + Comparable(authors_).join(',') + (chapters_ ? "|c" : "|v"); }
    WantedWork WantedOf(const QList<BookName>& Names)
    {
        WantedWork Out;
        for (const auto& Name : Names) {
            if (Out.title_.isEmpty()) Out.title_ = Name.title_;
            if (Out.authors_.isEmpty()) Out.authors_ = Name.authors_;
            Out.complete_ = Out.complete_ || Name.complete_;
            const bool Chapter = Name.unit_ == BookName::Unit::Chapter && !Name.unmarked_;
            Out.chapters_ = Out.chapters_ || Chapter;
            bool Good = false; const int Number = Name.volume_ && !Chapter ? *Name.volume_ : Name.number_.toInt(&Good);
            if ((Good || (Name.volume_ && !Chapter)) && !Out.volumes_.contains(Number)) Out.volumes_ << Number;
            // The folder of a finished series tells how many there are.
            if (Name.last_ && Name.complete_) Out.count_ = std::max(Out.count_.value_or(0), *Name.last_);
        }
        std::ranges::sort(Out.volumes_);
        return Out;
    }

    void Compare(FoundWork& Work, const WantedWork& Wanted)
    {
        const auto A = ComparableTitle(Wanted.title_), B = ComparableTitle(Work.title_);
        const auto Marks = [](const QString& Title) { auto Out = EditionMarks(Title); Out.sort(); return Out; };
        const auto Mine = Marks(Wanted.title_), Theirs = Marks(Work.title_);
        // The mark of an edition is not in the comparable title: it costs its own points.
        const double Title = Likeness(A, B);
        double Points = TitlePoints * Title; double Whole = TitlePoints;
        QStringList SameParts, Notes; if (Title > 0.999) SameParts << QObject::tr("제목"); else Notes << (Title >= 0.6 ? QObject::tr("제목 비슷함") : QObject::tr("제목 다름"));
        const auto Names = Comparable(Wanted.authors_), Known = Comparable(Work.authors_);
        if (!Names.isEmpty()) {
            Whole += AuthorPoints;
            const auto Hits = std::ranges::count_if(Names, [&](const auto& Name) { return Known.contains(Name); });
            if (Hits) { Points += Hits == Names.size() ? AuthorPoints : AuthorPoints * 0.8; SameParts << QObject::tr("작가"); }
            // The service does not know: neither the same nor another one.
            else if (Known.isEmpty()) { Points += AuthorPoints * 0.5; Notes << QObject::tr("작가 모름"); }
            else Notes << QObject::tr("작가 다름");
        }
        Whole += VolumePoints;
        const int Count = Work.count_.value_or(Work.highest_), Last = Wanted.volumes_.isEmpty() ? 0 : Wanted.volumes_.last(), Own = int(Wanted.volumes_.size());
        const auto Unit = [&](int Number) { return Work.chapters_ ? QObject::tr("%1화").arg(Number) : QObject::tr("%1권").arg(Number); };
        if (Work.chapters_ != Wanted.chapters_ && (Own || Wanted.count_)) Notes << QObject::tr("단위 다름");
        else if (!Count) Points += SomeVolumes;
        else if (Last > Count || Wanted.count_.value_or(0) > Count) Notes << QObject::tr("%1까지만 있음").arg(Unit(Count));
        else if (Own == Count || Wanted.count_ == Count) { Points += VolumePoints; SameParts << (Work.chapters_ ? QObject::tr("화수") : QObject::tr("권수")); }
        else { Points += SomeVolumes; if (Own) Notes << QObject::tr("%1 중 %2").arg(Unit(Count), Unit(Own)); }
        if (Mine != Theirs) { Points -= EditionPoints; Notes << QObject::tr("“%1” 표시").arg((Theirs.isEmpty() ? Mine : Theirs).join(QStringLiteral(", "))); }
        Work.score_ = std::clamp(int(std::lround(Points * 100 / Whole)), 0, 100);
        Work.reason_ = (SameParts.isEmpty() ? QString{} : QObject::tr("%1 같음").arg(SameParts.join(QStringLiteral(" · ")))) + (SameParts.isEmpty() || Notes.isEmpty() ? QString{} : QStringLiteral(", ")) + Notes.join(QStringLiteral(", "));
    }
    QList<FoundWork> RankWorks(QList<FoundWork> Works, const WantedWork& Wanted)
    {
        for (auto& Work : Works) Compare(Work, Wanted);
        Works.removeIf([](const FoundWork& Work) { return Work.score_ < Relevant; });
        std::ranges::stable_sort(Works, std::ranges::greater{}, &FoundWork::score_);
        return Works.mid(0, 20);
    }
    QString FilesText(const WantedWork& Files, bool Padded)
    {
        const auto Two = [Padded](int Number) { return QStringLiteral("%1").arg(Number, Padded ? 2 : 0, 10, QChar('0')); };
        if (Files.volumes_.isEmpty()) return Files.title_;
        const auto Range = Files.volumes_.size() == 1 ? Two(Files.volumes_.first()) : Files.volumes_.last() - Files.volumes_.first() + 1 == Files.volumes_.size() ? Two(Files.volumes_.first()) + QStringLiteral("–") + Two(Files.volumes_.last()) : [&] {
            QStringList Out; for (const int One : Files.volumes_) Out << QString::number(One); return Out.size() > 8 ? Out.mid(0, 8).join(QStringLiteral(", ")) + QStringLiteral("…") : Out.join(QStringLiteral(", ")); }();
        return Files.title_ + ' ' + (Files.chapters_ ? QObject::tr("%1화") : QObject::tr("%1권")).arg(Range);
    }

    bool IsCertain(const QList<FoundWork>& Works, int Certain)
    {
        return !Works.isEmpty() && Works[0].score_ >= Certain && AlikeCount(Works) == 1;
    }
    int AlikeCount(const QList<FoundWork>& Works)
    {
        return int(std::ranges::count_if(Works, [&](const FoundWork& Work) { return Works[0].score_ - Work.score_ < Apart; }));
    }
}
