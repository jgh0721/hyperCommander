#include "stdafx.h"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicRidi.hpp"
#include "UniqueLibs/document/markdownProcessView.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcSiteBrowserTests, "hc.tests.siteBrowser")

namespace
{
    // A small shop on this computer. Nothing here leaves it.
    struct Shop final : QTcpServer
    {
        QList<QByteArray> requests_;
        QHash<QByteArray, QByteArray> pages_;
        Shop()
        {
            connect(this, &QTcpServer::newConnection, this, [this] {
                auto* Socket = nextPendingConnection();
                connect(Socket, &QTcpSocket::readyRead, Socket, [this, Socket] {
                    const auto Head = Socket->readAll(); if (!Head.contains("\r\n\r\n")) return;
                    requests_ << Head; const auto Path = Head.split(' ').value(1); const auto Body = pages_.value(Path);
                    Socket->write("HTTP/1.1 " + QByteArray(Body.isEmpty() ? "404 Missing" : "200 OK") + "\r\nContent-Type: text/html; charset=utf-8\r\nSet-Cookie: visit=1\r\nConnection: close\r\nContent-Length: " + QByteArray::number(Body.size()) + "\r\n\r\n" + Body);
                    Socket->disconnectFromHost();
                });
            });
            if (!listen(QHostAddress::LocalHost)) qFatal("Loopback listen failed");
        }
        QString Address(const QString& Path) const { return QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(Path); }
        int Count(const QByteArray& Path) const { return int(std::ranges::count_if(requests_, [&](const QByteArray& One) { return One.split(' ').value(1) == Path; })); }
    };
    QByteArray book(const char* Id, const QString& Title, const QByteArray& More = {})
    {
        const QJsonArray Cells{QJsonObject{{"cell__BookDetailHomeHeader", QJsonObject{{"information", QJsonObject{{"bookId", Id}, {"title", QJsonObject{{"title", Title}}}}}}}}};
        const auto Next = QJsonDocument(QJsonObject{{"props", QJsonObject{{"pageProps", QJsonObject{{"sectionProps", QJsonObject{{"gridQuery", QJsonObject{{"riGrid", QJsonObject{{"grid", QJsonObject{{"cells", Cells}}}}}}}}}}}}}}).toJson(QJsonDocument::Compact);
        return "<!doctype html><html><head><meta charset=\"utf-8\"><title>x</title><script id=\"__NEXT_DATA__\" type=\"application/json\">" + Next + "</script></head><body style=\"margin:0\">" + More + "</body></html>";
    }
}

// The helper with the site, as the lookup of comics uses it: a real process and a real page.
class SiteBrowserTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void readsPages();
    void movesAndStays();
    void addressAlone();
    void refusesOthers();
private:
    std::optional<QJsonObject> next(const QString& Type, const std::function<bool(const QJsonObject&)>& Fits = {});
    Shop shop_;
    std::unique_ptr<QWidget> window_;
    hc::document::MarkdownProcessView* view_ = nullptr;
    QList<QJsonObject> reports_;
};

std::optional<QJsonObject> SiteBrowserTests::next(const QString& Type, const std::function<bool(const QJsonObject&)>& Fits)
{
    std::optional<QJsonObject> Out;
    (void)QTest::qWaitFor([&] { while (!reports_.isEmpty()) { const auto One = reports_.takeFirst(); if (One["type"] == Type && (!Fits || Fits(One))) { Out = One; return true; } } return false; }, 20000);
    return Out;
}

void SiteBrowserTests::initTestCase()
{
    if (QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("The window of the helper needs a real screen.");
    if (!QFileInfo::exists(QCoreApplication::applicationDirPath() + "/hc-rst-preview.exe")) QSKIP("hc-rst-preview.exe is not beside the test.");
    qputenv("HC_SITE_BROWSER_LOCAL", "1");
    shop_.pages_["/books/101"] = book("101", QStringLiteral("별빛 서점의 고양이 1권"), "<a href=\"/books/102\" style=\"display:block;height:200px;background:#dde\">next</a><script>document.body.dataset.agent=navigator.userAgent</script>");
    shop_.pages_["/books/102"] = book("102", QStringLiteral("별빛 서점의 고양이 2권"));
    shop_.pages_["/move"] = book("101", QStringLiteral("별빛 서점의 고양이 1권"), "<script>setTimeout(()=>history.pushState({},'','/books/777'),900)</script>");
    window_ = std::make_unique<QWidget>(); window_->resize(700, 500); auto* Box = new QVBoxLayout(window_.get()); Box->setContentsMargins(0, 0, 0, 0);
    view_ = new hc::document::MarkdownProcessView(QStringLiteral("hc-rst-preview"), {"reader", "open"}); view_->SetArguments({"--site"}); Box->addWidget(view_);
    connect(view_, &hc::document::MarkdownProcessView::Reported, this, [this](const QJsonObject& One) { reports_ << One; });
    window_->setAttribute(Qt::WA_ShowWithoutActivating); window_->show(); QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
}

void SiteBrowserTests::readsPages()
{
    view_->Send({{"type", "reader"}, {"script", hc::comic::RidiReader()}}); view_->Send({{"type", "open"}, {"url", shop_.Address("/books/101")}});
    const auto Page = next("page"); QVERIFY(Page); QCOMPARE((*Page)["url"].toString(), shop_.Address("/books/101")); QVERIFY((*Page)["ok"].toBool()); QVERIFY(!(*Page)["back"].toBool());
    const auto Read = hc::comic::ParseRidi(QUrl("https://ridibooks.com/books/101"), (*Page)["values"].toObject()); QCOMPARE(Read.kind_, hc::comic::RidiPage::Kind::Work); QCOMPARE(Read.id_, "101");
    // The browser says what it is, and asks for Korean pages.
    const auto Head = shop_.requests_.first(); QVERIFY2(Head.contains("QtWebEngine/"), Head.constData()); QVERIFY(Head.contains("Accept-Language: ko-KR"));
}

void SiteBrowserTests::movesAndStays()
{
    view_->Send({{"type", "open"}, {"url", shop_.Address("/books/102")}}); auto Page = next("page"); QVERIFY(Page); QVERIFY((*Page)["back"].toBool());
    view_->Send({{"type", "back"}}); Page = next("page", [&](const QJsonObject& One) { return One["url"] == shop_.Address("/books/101"); }); QVERIFY(Page); QVERIFY((*Page)["forward"].toBool());
    const auto Before = shop_.Count("/books/101"); view_->Send({{"type", "reload"}}); QVERIFY(next("page")); QCOMPARE(shop_.Count("/books/101"), Before + 1);
    // Cookies live as long as the window.
    QVERIFY(shop_.requests_.last().contains("Cookie: visit=1")); view_->Restart(); reports_.clear(); Page = next("page"); QVERIFY(Page); QCOMPARE((*Page)["url"].toString(), shop_.Address("/books/102")); QVERIFY(!shop_.requests_.last().contains("Cookie:"));
}

void SiteBrowserTests::addressAlone()
{
    // The site changes the address and keeps the document: the host is told, and sees that the data is old.
    view_->Send({{"type", "open"}, {"url", shop_.Address("/move")}}); QVERIFY(next("page")); const auto Url = next("url", [&](const QJsonObject& One) { return One["url"] == shop_.Address("/books/777"); }); QVERIFY(Url);
    const auto Page = next("page"); QVERIFY(Page); QCOMPARE((*Page)["url"].toString(), shop_.Address("/books/777")); QVERIFY(hc::comic::ParseRidi(QUrl("https://ridibooks.com/books/777"), (*Page)["values"].toObject()).stale_);
}

void SiteBrowserTests::refusesOthers()
{
    const auto Before = shop_.requests_.size(); reports_.clear();
    for (const auto& Url : {QStringLiteral("file:///C:/Windows/win.ini"), QStringLiteral("javascript:alert(1)"), QStringLiteral("http://localhost:%1/books/101").arg(shop_.serverPort())}) view_->Send({{"type", "open"}, {"url", Url}});
    QTest::qWait(1500); QCOMPARE(shop_.requests_.size(), Before); QVERIFY(std::ranges::none_of(reports_, [](const QJsonObject& One) { return One["type"] == "page"; }));
}

QTEST_MAIN(SiteBrowserTests)
#include "tstSiteBrowser.moc"
