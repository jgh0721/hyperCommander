#pragma once
#include "comicHostFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicFinder.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

DECLARE_CMNLIBSV2_NAMESPACE

namespace comicFixture
{
    // Answers with what the test put in, on the next turn like the network.
    class Port final : public LookupPort
    {
    public:
        struct Call { Service service_; QString path_; bool image_ = false; };
        bool kmas_ = true, yes24_ = true, hold_ = false;
        QByteArray kmasReply_, yes24Reply_, picture_;
        QString error_;
        // Another answer for some of the addresses.
        std::function<QByteArray(Service Id, const QString& Path)> answer_;
        QList<Call> calls_;
        int cancelled_ = 0;
        bool Ready(Service Id) const override { return Id == Service::Kmas ? kmas_ : yes24_; }
        void Request(Service Id, const QString& Path, bool Image, QObject* Owner, Handler Done) override
        {
            calls_ << Call{Id, Path, Image};
            if (hold_) return;
            const auto Other = answer_ && !Image ? answer_(Id, Path) : QByteArray{};
            QTimer::singleShot(0, Owner, [this, Id, Image, Other, Done = std::move(Done)] { Done(!error_.isEmpty() ? QByteArray{} : !Other.isEmpty() ? Other : Image ? picture_ : Id == Service::Kmas ? kmasReply_ : yes24Reply_, error_); });
        }
        void Cancel(QObject*) override { ++cancelled_; }
        int Count(Service Id, bool Image = false) const { return int(std::ranges::count_if(calls_, [&](const Call& One) { return One.service_ == Id && One.image_ == Image; })); }
    };
    inline const QString Name = QStringLiteral("별빛 서점의 고양이");
    inline QByteArray kmasList(const QJsonArray& Items) { return QJsonDocument(QJsonObject{{"result", QJsonObject{{"resultState", "success"}, {"totalCount", Items.size()}, {"itemList", Items}}}}).toJson(); }
    inline QJsonObject kmasItem(const QString& Title, bool Webtoon = false, const QString& Writer = QStringLiteral("한여울"))
    {
        return {{"prdctNm", Name}, {"title", Title}, {"pictrWritrNm", Writer}, {"sntncWritrNm", Writer}, {"plscmpnIdNm", QStringLiteral("예시출판")}, {"mainGenreCdNm", QStringLiteral("판타지")}, {"outline", QStringLiteral("밤에만 문을 여는 서점")},
            {"ageGradCdNm", QStringLiteral("전체연령")}, {"orginlNationCd", "KOR"}, {"listSeCd", Webtoon ? "1" : "2"}};
    }
    inline QByteArray yes24List(int Volumes, const QString& Series = Name, const QString& Writer = QStringLiteral("한여울"))
    {
        QJsonArray Items;
        for (int I = 1; I <= Volumes; ++I) Items << QJsonObject{{"itemId", 1000 + I}, {"title", QStringLiteral("%1 %2").arg(Series).arg(I)}, {"author", Writer + QStringLiteral(" 글그림")}, {"goodsType", QStringLiteral("국내도서")}, {"adultYn", "N"}, {"publisher", QStringLiteral("예시출판")},
            {"publishDate", QStringLiteral("2024-%1-15").arg(I, 2, 10, QChar('0'))}, {"cover", QStringLiteral("https://image.yes24.com/goods/%1/L").arg(1000 + I)}, {"link", QStringLiteral("https://www.yes24.com/product/goods/%1").arg(1000 + I)}};
        return QJsonDocument(QJsonObject{{"success", true}, {"data", QJsonObject{{"totalCount", Volumes}, {"items", Items}}}}).toJson();
    }
    inline QByteArray picture(QSize Size) { QImage Image(Size, QImage::Format_RGB32); Image.fill(QColor(40, 60, 100)); QBuffer Out; Out.open(QIODevice::WriteOnly); Image.save(&Out, "PNG"); return Out.data(); }
}
