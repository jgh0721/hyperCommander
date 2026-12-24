#include "stdafx.h"
#include "tstTagOnline.hpp"
#include "UniqueLibs/tag/online/lyricsLookup.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/backend/heifModule.hpp"
#include "commonLibs/layout/productLayout.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/tag/online/lookupClient.hpp"
#include "UniqueLibs/tag/online/musicBrainz.hpp"
#include "UniqueLibs/tag/online/workExport.hpp"
#include <QImage>
#include <QBuffer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTstTagOnline, "hc.tag.online.tstTagOnline")

using namespace hc::tag::online;
namespace {
    struct Mock final : QTcpServer {
        QList<int> codes_;
        QList<QByteArray> bodies_;
        QList<QByteArray> requests_;
        QList<qint64> times_;
        QElapsedTimer elapsed_;
        QByteArray body_="{\"items\":[]}";
        Mock()
        {
            elapsed_.start();
            connect(this,&QTcpServer::newConnection,this,[this] {
                auto* Socket=nextPendingConnection();
                connect(Socket,&QTcpSocket::readyRead,Socket,[this,Socket] {
                    auto Bytes=Socket->property("buffer").toByteArray()+Socket->readAll();
                    Socket->setProperty("buffer",Bytes);
                    if (!Bytes.contains("\r\n\r\n")) return;
                    requests_.append(Bytes);
                    times_.append(elapsed_.elapsed());
                    const auto Code=codes_.isEmpty() ? 200 : codes_.takeFirst();
                    if (!Code) return;
                    if (!bodies_.isEmpty()) body_=bodies_.takeFirst();
                    const QByteArray Location=Code==302 ? "Location: /target\r\n" : "";
                    Socket->write("HTTP/1.1 "+QByteArray::number(Code)+" Result\r\n"+Location+
                        (Code==429 ? "Retry-After: 1\r\n" : "")+
                        "Content-Type: application/json\r\nConnection: close\r\nContent-Length: "+
                        QByteArray::number(body_.size())+"\r\n\r\n"+body_);
                    Socket->disconnectFromHost();
                });
            });
            if (!listen(QHostAddress::LocalHost)) qFatal("Loopback listen failed");
        }
    };
    Reply get(LookupClient& Client,Query Input)
    {
        QEventLoop Loop;
        Reply Out{{},"timeout"};
        Client.Request(Input,&Loop,[&](Reply R){Out=R; Loop.quit();});
        QTimer::singleShot(8000,&Loop,&QEventLoop::quit);
        Loop.exec();
        return Out;
    }
}

void TagOnlineTests::fingerprint()
{
    using namespace hc::tag;
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Key=(QStringLiteral("Software\\hc-fingerprint-test-")+QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
    HKEY Hive=nullptr;
    QCOMPARE(RegCreateKeyExW(HKEY_CURRENT_USER,Key.c_str(),0,nullptr,0,KEY_ALL_ACCESS,nullptr,&Hive,nullptr),ERROR_SUCCESS);
    const auto Restore=qScopeGuard([&] {
        RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
        RegCloseKey(Hive);
        RegDeleteTreeW(HKEY_CURRENT_USER,Key.c_str());
    });
    QCOMPARE(RegOverridePredefKey(HKEY_CURRENT_USER,Hive),ERROR_SUCCESS);
    QFile Wave(Dir.filePath("tone.wav"));
    QVERIFY(Wave.open(QIODevice::WriteOnly));
    QDataStream Out(&Wave);
    Out.setByteOrder(QDataStream::LittleEndian);
    constexpr quint32 Rate=11025,Seconds=12,Bytes=Rate*Seconds*2;
    Out.writeRawData("RIFF",4);
    Out << quint32(36+Bytes);
    Out.writeRawData("WAVEfmt ",8);
    Out << quint32(16) << quint16(1) << quint16(1) << Rate << quint32(Rate*2) << quint16(2) << quint16(16);
    Out.writeRawData("data",4);
    Out << Bytes;
    for (quint32 I=0;I<Rate*Seconds;++I) Out << qint16(12000*std::sin(I*(0.2+0.01*(I/Rate))));
    Wave.close();
    QVERIFY(Fingerprint(Dir.filePath("absent.flac")).code_.isEmpty());
    const auto First=Fingerprint(Wave.fileName());
    QCOMPARE(First.engine_,FingerprintEngine::Bundled);
    QVERIFY(First.code_.size()>8);
    QCOMPARE(First.duration_,Seconds);
    QCOMPARE(Fingerprint(Wave.fileName()).code_,First.code_);
    Mock Server;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::AcoustID});
    QVERIFY(Client.SetAppKey(Service::AcoustID,"test") && Client.SetKey(Service::AcoustID,"test"));
    QVERIFY(get(Client,{Service::AcoustID,"/v2/lookup","ko-KR",0,First.LookupFields()}).error_.isEmpty());
    QCOMPARE(Server.requests_.size(),1);
    QVERIFY(Server.requests_.first().startsWith("POST /v2/lookup "));
    QVERIFY(Server.requests_.first().endsWith("duration=12&fingerprint="+First.code_.toUtf8().toPercentEncoding()));

    const auto Fixed=QCoreApplication::applicationDirPath()+"/"+QString::fromLatin1(hc::layout::ChromaprintLibraries)+"/chromaprint.dll";
    const auto Copy=Dir.filePath("other.dll");
    QVERIFY(QFile::copy(Fixed,Copy));
    const auto Choice=EngineApproval::Review(Copy);
    QVERIFY(Choice && EngineApproval::SaveChanges({},Choice));
    QVERIFY(EngineApproval::Current().path_.isEmpty());
    const auto Replaced=Fingerprint(Wave.fileName());
    QCOMPARE(Replaced.engine_,FingerprintEngine::Replacement);
    QCOMPARE(Replaced.code_,First.code_);
    QFile Extra(Dir.filePath("dependent.dll"));
    QVERIFY(Extra.open(QIODevice::WriteOnly));
    Extra.write("changed");
    Extra.close();
    QCOMPARE(Fingerprint(Wave.fileName()).engine_,FingerprintEngine::Bundled);
    QVERIFY(Extra.remove());
    QFile Tampered(Copy);
    QVERIFY(Tampered.open(QIODevice::Append));
    Tampered.write("changed");
    Tampered.close();
    EngineLibrary Rejected;
    QVERIFY(!Rejected.Load(Copy,Choice->sha256_));
    const auto Fallback=Fingerprint(Wave.fileName());
    QCOMPARE(Fallback.engine_,FingerprintEngine::Bundled);
    QCOMPARE(Fallback.code_,First.code_);
    QVERIFY(!EngineApproval::SaveChanges({},Choice));
    QVERIFY(EngineApproval::SaveChanges({},EngineApproval{}));
    QVERIFY(EngineApproval::Current(TagEngine::Chromaprint).path_.isEmpty());
}

void TagOnlineTests::policy()
{
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    for (const auto& P : Policies()) {
        QVERIFY(!P.built_);
        QVERIFY(!Client.SetKey(P.id_,"fixture"));
        QCOMPARE(get(Client,{P.id_,"/x"}).error_,QString("tag-online-disabled"));
    }
    Mock Server;
    Client.Fixture(Server.serverPort(),{Service::TMDB});
    QVERIFY(Client.SetKey(Service::TMDB,"stored-fixture"));
    LookupClient Disabled(Dir.path());
    QVERIFY(!Disabled.Available(Service::TMDB) && !Disabled.Connected(Service::TMDB));
    QVERIFY(Disabled.Key(Service::TMDB).isEmpty());
    QCOMPARE(get(Disabled,{Service::TMDB,"/test"}).error_,QString("tag-online-disabled"));
    QVERIFY(Server.requests_.isEmpty());
    QVERIFY(!AllowedHost(Service::TMDB,QUrl("https://api.themoviedb.org.example.org")));
    QVERIFY(Credit(Service::TMDB).contains("not endorsed"));
    QVERIFY(!Agent().contains('@'));
    QVERIFY(Agent().contains("github.com/jgh0721/hyperCommander"));
}

void TagOnlineTests::lyrics()
{
    QTemporaryDir Dir;
    Mock Server;
    LookupClient Client(Dir.path());
    const auto Id=Service::LRCLIB;
    QCOMPARE(int(Service::Plex),7);
    QCOMPARE(int(Id),8);
    for (const auto& P : Policies()) QCOMPARE(Rules(P.id_).id_,P.id_);
    Client.Fixture(Server.serverPort(),{Id});
    QVERIFY(Client.Connected(Id) && !Client.SetKey(Id,"fixture"));
    QVERIFY(!QFileInfo::exists(Dir.filePath("meta/credentials/8.bin")));
    QVERIFY(AllowedHost(Id,QUrl("https://lrclib.net/api/get")));
    QVERIFY(!AllowedHost(Id,QUrl("https://lrclib.net.example/api/get")));
    const auto Find=[&](bool Single,int Days=30) {
        QEventLoop Loop;
        QList<Lyrics> Results;
        FindLyrics(&Client,&Loop,{"A&B","김 +","A#1",221000},Single,Days,[&](auto Items,QString Error) {
            Loop.quit();
            QVERIFY(Error.isEmpty());
            Results=Items;
        });
        QTimer::singleShot(6000,&Loop,&QEventLoop::quit);
        Loop.exec();
        return Results;
    };
    const QByteArray Hit=R"({"duration":223,"plainLyrics":"line","syncedLyrics":"[00:01] line"})";
    Server.body_=Hit;
    QCOMPARE(Find(true).value(0).synced_,QString("[00:01] line"));
    QCOMPARE(Find(false).size(),1);
    QCOMPARE(Server.requests_.size(),1);
    const auto First=Server.requests_.first();
    QVERIFY(First.contains("GET /api/get?track_name=A%26B&artist_name=%EA%B9%80%20%2B&album_name=A%231&duration=221 "));
    QVERIFY(First.contains("User-Agent: "+Agent()));
    Server.codes_={404,429,200};
    Server.bodies_={"{}","{}",R"([{"duration":223.1,"plainLyrics":"late"},{"duration":219,"plainLyrics":"early"}])"};
    const auto List=Find(true,0);
    QCOMPARE(List.size(),2);
    QVERIFY(!List.first().Matches() && List.last().Matches());
    QCOMPARE(Server.requests_.size(),4);
    QVERIFY(Server.requests_.at(2).startsWith("GET /api/search?"));
    QVERIFY(Server.times_.at(3)-Server.times_.at(2)>=1020);
    for (int I=1;I<4;++I) QVERIFY(Server.times_[I]-Server.times_[I-1]>=290);
    Server.codes_={404};
    QVERIFY(Find(false,0).isEmpty());
    QCOMPARE(Server.requests_.size(),5);
    Server.body_="[]";
    Query Search{Id,"/api/search?track_name=x"};
    QVERIFY(get(Client,Search).error_.isEmpty());
    QVERIFY(get(Client,Search).cached_);
}

void TagOnlineTests::appKeys()
{
    Mock Server;
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Audio=Service::AcoustID;
    const auto Video=Service::TVDB;
    const QList<Service> Enabled{Audio,Video,Service::TMDB};
    LookupClient Client(Dir.path());
    QVERIFY(!Client.SetAppKey(Audio,"disabled"));
    Client.Fixture(Server.serverPort(),Enabled);
    QVERIFY(!Client.SetAppKey(Service::TMDB,"unsupported"));
    QVERIFY(Client.NeedsAppKey(Audio));
    QVERIFY(Client.SetKey(Audio,"listener"));
    QVERIFY(!Client.Connected(Audio));
    const auto Secret=QUuid::createUuid().toByteArray();
    QVERIFY(Client.SetAppKey(Audio,Secret));
    QVERIFY(Client.Connected(Audio));
    QVERIFY(Client.AppKey(Video).isEmpty());
    QFile Stored(Dir.filePath("meta/credentials/1.app.bin"));
    QVERIFY(Stored.open(QIODevice::ReadOnly));
    const auto Bytes=Stored.readAll();
    Stored.close();
    QVERIFY(!Bytes.isEmpty() && !Bytes.contains(Secret));
    LookupClient Reloaded(Dir.path());
    Reloaded.Fixture(Server.serverPort(),Enabled,{{Audio,"embedded"}});
    QVERIFY(Reloaded.AppKey(Audio)=="embedded");
    QVERIFY(!Reloaded.SetAppKey(Audio,"replacement"));
    Reloaded.Fixture(Server.serverPort(),Enabled);
    QVERIFY(Reloaded.AppKey(Audio)==Secret && Reloaded.Key(Audio)=="listener");
    QVERIFY(Reloaded.Disconnect(Audio));
    QVERIFY(Reloaded.AppKey(Audio)==Secret && !Reloaded.HasUserKey(Audio));
    QVERIFY(Reloaded.SetKey(Audio,"listener"));
    QVERIFY(Reloaded.SetAppKey(Audio,{}));
    QVERIFY(!Stored.exists() && Reloaded.HasUserKey(Audio) && !Reloaded.Connected(Audio));
    QVERIFY(Reloaded.SetAppKey(Audio,Secret));
    Server.body_=R"({"error":{"code":4}})";
    Server.codes_={400};
    QCOMPARE(get(Reloaded,{Audio,"/v2/lookup","ko-KR",0,"test=fixture"}).error_,QString("tag-online-app-key"));
    QVERIFY(Reloaded.AppKeyRejected(Audio) && !Reloaded.Connected(Audio));
    QVERIFY(Reloaded.SetAppKey(Audio,"replacement") && Reloaded.Connected(Audio));
    QVERIFY(Reloaded.SetAppKey(Video,"project") && !Reloaded.Connected(Video));
    QVERIFY(Reloaded.SetKey(Video,"pin"));
    Server.body_="{}";
    Server.codes_={401,401};
    QCOMPARE(get(Reloaded,{Video,"/v4/login","ko-KR",0,"{}",false,true}).error_,QString("tag-online-app-key"));
    QVERIFY(Reloaded.AppKeyRejected(Video) && Reloaded.HasUserKey(Video));
    QVERIFY(Reloaded.SetAppKey(Video,"replacement") && Reloaded.Connected(Video));
    Server.codes_.prepend(200);
    Query Lookup{Video,"/v4/search"};
    QVERIFY(get(Reloaded,Lookup).error_.isEmpty());
    QVERIFY(get(Reloaded,Lookup).cached_);
    QVERIFY(Reloaded.SetAppKey(Video,"changed"));
    Server.codes_.prepend(200);
    const auto NewAccount=get(Reloaded,Lookup);
    QVERIFY(NewAccount.error_.isEmpty() && !NewAccount.cached_);
    QCOMPARE(get(Reloaded,{Video,"/v4/search","ko-KR",0}).error_,QString("tag-online-reconnect"));
    QVERIFY(!Reloaded.AppKeyRejected(Video));
    QVERIFY(Reloaded.Disconnect(Video) && !Reloaded.AppKey(Video).isEmpty());
}

void TagOnlineTests::video()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::TMDB,Service::Plex});
    QVERIFY(Client.SetKey(Service::TMDB,"fake"));
    QVERIFY(Client.SetKey(Service::Plex,"fake"));
    const auto Estimate=Guess("Northern.Lights.S01E03.1080p.mkv");
    QCOMPARE(Estimate.title_,QString("Northern Lights"));
    const auto Movie=Guess("The.Quiet.Harbor.2021.1080p.WEB-DL.mkv");
    QCOMPARE(Movie.year_,QString("2021"));
    QCOMPARE(Movie.ignored_,QStringList({"1080p","WEB-DL"}));
    QVERIFY(Guess("가족여행_2023-07.mp4").personal_);
    QCOMPARE(Estimate.episode_,3);
    QCOMPARE(Estimate.season_,1);
    QVERIFY(Guess("1080p.mkv").title_.isEmpty());
    Server.body_=R"json({"id":880421,"title":"조용한 항구","original_title":"The Quiet Harbor","release_date":"2021-10-01","runtime":118,"vote_average":7.4,"overview":"폐항을 앞둔 바닷가 마을, 마지막 등대지기와 그를 찾아온 기록 사진가가 한 계절을 함께 보내며 마을의 기억을 정리한다.","genres":[{"name":"드라마"}],"production_countries":[{"name":"대한민국"},{"name":"캐나다"}],"credits":{"crew":[{"job":"Director","name":"한지석"}],"cast":[{"name":"윤서하"},{"name":"마틴 레이크"},{"name":"오정민"}]},"imdb_id":"tt1543210"})json";
    auto Items=Works(Service::TMDB,get(Client,{Service::TMDB,SearchPath(Service::TMDB,Movie,"ko-KR")}).data_);
    QCOMPARE(Items.size(),1);
    auto A=Items.first();
    QCOMPARE(A.title_,QString("조용한 항구"));
    QVERIFY(WorkFields(A,{"title"}).size()==1);
    QVERIFY(Nfo(A).contains("한지석"));
    A.tv_=true;
    QVERIFY(DetailPath(A,Estimate,"en-US").contains("/season/1/episode/3?language=en-US"));
    A.tv_=false;
    QFile Video(Dir.filePath("test.mkv"));
    QVERIFY(Video.open(QIODevice::WriteOnly));
    Video.close();
    QVERIFY(Export(A,Video.fileName(),false));
    QVERIFY(!Export(A,Video.fileName(),false));
    QVERIFY(!Export(A,Video.fileName(),true,"invalid"));
    A.poster_="https://image.tmdb.org/t/p/original/image.jpg";
    QByteArray Bytes;
    QBuffer Buffer(&Bytes);
    QVERIFY(Buffer.open(QIODevice::WriteOnly));
    QImage Poster(30,40,QImage::Format_RGB32);
    Poster.fill(Qt::blue);
    QVERIFY(Poster.save(&Buffer,"PNG"));
    Buffer.close();
    QVERIFY(AllowedHost(A.source_,QUrl(A.poster_)));
    QVERIFY(!Export(A,Video.fileName(),true,Bytes,true));
    A.fanart_="https://image.tmdb.org/t/p/original/back.jpg";
    QVERIFY(Export(A,Video.fileName(),true,Bytes,true));
    QVERIFY(!Export(A,Video.fileName(),true,Bytes,true));
    QVERIFY(QFileInfo::exists(Dir.filePath("fanart.jpg")));
    QVERIFY(!QImage::fromData(Bytes,"png").isNull());
    QVERIFY(Poster.save(Dir.filePath("test.jpg"),"jpeg"));
    QVERIFY(Export(A,Video.fileName(),true,Bytes));
    QVERIFY(!QImage(Dir.filePath("poster.jpg")).isNull());
    QCOMPARE(Works(Service::TVDB,R"({"data":{"episodes":[{"name":"항구","id":3,"seasonNumber":1,"number":3}]}})").value(0).episode_,3);
    QCOMPARE(Works(Service::KMDb,R"({"Data":[{"Result":[{"DOCID":"A","title":"!HS 항구 !HE"}]}]})").value(0).title_,QString("항구"));
    Server.body_=R"({"MediaContainer":{"SearchResults":[{"id":"external","SearchResult":[{"Metadata":{"ratingKey":"r","type":"movie","title":"항구","Guid":[{"id":"tmdb://880421"}]}}]}]}})";
    const auto Plex=Works(Service::Plex,get(Client,{Service::Plex,SearchPath(Service::Plex,Movie,"ko-KR")}).data_).value(0);
    QCOMPARE(Plex.tmdb_,QString("880421"));
    QVERIFY(Nfo(Plex).isEmpty());
    Server.body_=R"({"MediaContainer":{"viewCount":1,"watchlistedAt":4}})";
    Query State{Service::Plex,"/userState"};
    QVERIFY(!WatchState(get(Client,State).data_).isEmpty());
    Server.body_=R"({"MediaContainer":{}})";
    QVERIFY(WatchState(get(Client,State).data_).isEmpty());
    Server.codes_={429};
    QCOMPARE(get(Client,{Service::Plex,"/limited"}).error_,QString("tag-online-limit"));
    QVERIFY(!Client.Connected(Service::Plex) && Client.Connected(Service::TMDB));
    QVERIFY(Client.SetKey(Service::Plex,"fixture-again"));
    Client.Suspend(Service::Plex);
    QVERIFY(!Client.Connected(Service::Plex));
}

void TagOnlineTests::comics()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    const QList<Service> Both{Service::KMAS,Service::YES24};
    for (const auto Id : Both) QVERIFY(!Client.Available(Id));
    Client.Fixture(Server.serverPort(),Both);
    for (const auto Id : Both) QVERIFY(!Client.Connected(Id) && Client.SetKey(Id,"a+b/c="));
    // Each service takes the key its own way. The key is no part of the address the program keeps.
    Server.body_=R"({"result":{"resultState":"success","totalCount":0}})";
    auto Out=get(Client,{Service::KMAS,"/openapi/search/bookAndWebtoonList?title=%EA%B0%80&pageNo=0"});
    QVERIFY2(Out.error_.isEmpty(),qPrintable(Out.error_));
    QVERIFY(Server.requests_.last().startsWith("GET /openapi/search/bookAndWebtoonList?title=%EA%B0%80&pageNo=0&prvKey=a%2Bb%2Fc%3D HTTP"));
    Server.body_=R"({"success":true,"data":{"totalCount":0,"items":[]}})";
    Out=get(Client,{Service::YES24,"/v1/goods/itemList?query=%EA%B0%80"});
    QVERIFY2(Out.error_.isEmpty(),qPrintable(Out.error_));
    QVERIFY(Server.requests_.last().toLower().contains("x-api-key: a+b/c="));
    QVERIFY(!Server.requests_.last().contains("prvKey"));
    // Nothing found is no failure of the service.
    Server.codes_={404};
    Server.body_=R"({"success":false,"errorCode":"SEARCH_001"})";
    QCOMPARE(get(Client,{Service::YES24,"/v1/goods/itemList?query=b"}).error_,QString("tag-online-missing"));
    QVERIFY(Client.Connected(Service::YES24));
    // KMAS answers a wrong key with the code 200: the reply is not kept, and the key is asked for again.
    QSignalSpy Changed(&Client,&LookupClient::accountChanged);
    Server.body_=QStringLiteral(R"({"result":{"resultState":"error","resultMessage":"잘못된 키 값 입니다. "}})").toUtf8();
    Query Wrong{Service::KMAS,"/openapi/search/bookAndWebtoonList?title=c"};
    Wrong.days_=30;
    QCOMPARE(get(Client,Wrong).error_,QString("tag-online-reconnect"));
    QVERIFY(!Changed.isEmpty());
    QVERIFY(Client.SetKey(Service::KMAS,"new"));
    Server.body_=R"({"result":{"resultState":"success","totalCount":0}})";
    const auto Before=Server.requests_.size();
    QVERIFY(get(Client,Wrong).error_.isEmpty());
    QCOMPARE(Server.requests_.size(),Before+1);
    // Pictures go without the key.
    Server.body_="picture";
    Query Picture{Service::YES24,"/goods/1/L"};
    Picture.image_=true;
    get(Client,Picture);
    QVERIFY(!Server.requests_.last().toLower().contains("x-api-key"));
}

void TagOnlineTests::music()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::MusicBrainz,Service::AcoustID});
    Server.body_=R"json({"releases":[{"id":"sample","artist-credit":[{"name":"하늘색 우체통"}],"title":"여름의 끝에서 (재발매)","country":"KR","date":"2025-05-10","media":[{"position":1,"tracks":[{"title":"여름의 끝에서","position":1,"length":215000,"recording":{"id":"abc"}},{"title":"파도 소리","position":2,"length":202000}]},{"position":2,"tracks":[{"title":"Lost and Found","position":1,"length":231000}]}]}]})json";
    auto Albums=MusicBrainz(get(Client,{Service::MusicBrainz,"/album"}).data_);
    QCOMPARE(Albums.size(),1);
    auto& A=Albums.first();
    QCOMPARE(A.discs_,2);
    QCOMPARE(A.count_,3);
    const auto Matches=Align(A,{{"Lost and Found"},{"여름의 끝에서"},{"파도 소리"}});
    QCOMPARE(Matches.at(0).index_,1);
    QCOMPARE(Matches.at(2).index_,0);
    LocalSong Identified;
    Identified.recording_="abc";
    Identified.fingerprintScore_=97;
    LocalSong Timed;
    Timed.ms_=203000;
    auto Evidence=Align(A,{Identified,Timed});
    QCOMPARE(Evidence.at(0).reason_,QString("지문 97%"));
    QCOMPARE(Evidence.at(1).reason_,QString("길이 ±1초"));
    QVERIFY(Evidence.at(1).lengthDiff_);
    QCOMPARE(Evidence.at(2).index_,-1);
    QCOMPARE(Evidence.at(2).reason_,QString("파일 없음"));
    LocalSong Alternate;
    Alternate.title_="Another song";
    Alternate.number_=1;
    Alternate.ms_=231000;
    const auto Different=Align(A,{Alternate});
    QCOMPARE(Different.first().index_,-1);
    QCOMPARE(Different.last().index_,0);
    const auto Fields=Adopt(A,A.songs_.last(),{"title","track"});
    QVERIFY(!Fields.contains("tag.artist") && Fields.contains("tag.disc"));
    QVERIFY(MusicBrainz(R"({"releases":[]})").isEmpty());
    QVERIFY(MusicBrainz(R"({"releases":[{"id":"only"}]})").isEmpty());
    QCOMPARE(Covers(R"({"images":[{"image":"https://archive.org/a"},{"front":true,"image":"https://archive.org/b"},{"image":"https://other.invalid/c"}]})"),
        QStringList({"https://archive.org/b","https://archive.org/a"}));
    QCOMPARE(Discogs(R"({"id":42,"title":"판본","tracklist":[{"position":"2-4","title":"노래"}]})").first().discs_,2);
    QCOMPARE(RecordingIds(R"({"results":[{"recordings":[{"id":"abc"}]}]})"),QStringList{"abc"});
    QCOMPARE(get(Client,{Service::AcoustID,"/v2/lookup"}).error_,QString("tag-online-reconnect"));
    QVERIFY(Client.SetAppKey(Service::AcoustID,"application-fixture"));
    for (const int Error : {6,21}) {
        QVERIFY(Client.SetKey(Service::AcoustID,"local-fixture"));
        QVERIFY(Client.Connected(Service::AcoustID));
        Server.body_=QByteArray(R"({"error":{"code":)")+QByteArray::number(Error)+"}}";
        QCOMPARE(get(Client,{Service::AcoustID,"/v2/lookup","ko-KR",0,"test=fixture"}).error_,QString("tag-online-reconnect"));
        QVERIFY(!Client.Connected(Service::AcoustID));
        QVERIFY(!Client.AppKeyRejected(Service::AcoustID));
    }
}

void TagOnlineTests::cache()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::TMDB});
    Query Q{Service::TMDB,"/movie","ko-KR",365};
    QVERIFY(Client.SetKey(Q.service_,"fixture-one"));
    QVERIFY(get(Client,Q).error_.isEmpty());
    QVERIFY(get(Client,Q).cached_);
    Q.lang_="en-US";
    Server.body_=R"({"id":12,"title":"English title"})";
    const auto English=get(Client,Q);
    QVERIFY(!English.cached_);
    QCOMPARE(Works(Service::TMDB,English.data_).value(0).title_,QString("English title"));
    QVERIFY(Server.requests_.last().contains("Accept-Language: en-US"));
    Q.lang_="ko-KR";
    const auto Korean=get(Client,Q);
    QVERIFY(Korean.cached_ && !Korean.data_.contains("English title"));
    Q.lang_="en-US";
    Client.offset_=181*86400;
    QVERIFY(!get(Client,Q).cached_);
    QVERIFY(Client.SetKey(Q.service_,"fixture-two"));
    QVERIFY(!get(Client,Q).cached_);
    QCOMPARE(Server.requests_.size(),4);
    Client.Disconnect(Q.service_);
    QCOMPARE(get(Client,Q).error_,QString("tag-online-reconnect"));
    QCOMPARE(Server.requests_.size(),4);
}

void TagOnlineTests::retry()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::MusicBrainz,Service::Discogs});
    Server.codes_={429,503,200,401};
    QVERIFY(get(Client,{Service::MusicBrainz,"/lookup"}).error_.isEmpty());
    QCOMPARE(Server.times_.size(),3);
    QVERIFY(Server.times_[1]-Server.times_[0]>=975);
    QVERIFY(Server.times_[2]-Server.times_[1]>=1975);
    QVERIFY(Client.SetKey(Service::Discogs,"fixture-secret"));
    const auto Result=get(Client,{Service::Discogs,"/lookup"});
    QCOMPARE(Result.error_,QString("tag-online-reconnect"));
    QVERIFY(Result.data_.isEmpty() && !Client.Connected(Service::Discogs));
    Server.body_="not JSON";
    QCOMPARE(get(Client,{Service::MusicBrainz,"/other"}).error_,QString("tag-online-response"));
}

void TagOnlineTests::redirect()
{
    static std::atomic_bool Leaked=false;
    const auto Previous=qInstallMessageHandler([](QtMsgType,const QMessageLogContext&,const QString& Text) {
        if (Text.contains("fixture-secret") || Text.contains("private-query")) Leaked=true;
    });
    const auto Restore=qScopeGuard([Previous]{qInstallMessageHandler(Previous);});
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::Discogs});
    QVERIFY(Client.SetKey(Service::Discogs,"fixture-secret"));
    Server.codes_={302,200};
    QVERIFY(get(Client,{Service::Discogs,"/first?q=private-query"}).error_.isEmpty());
    QCOMPARE(Server.requests_.size(),2);
    QVERIFY(Server.requests_.first().contains("fixture-secret"));
    QVERIFY(!Server.requests_.last().contains("fixture-secret"));
    QVERIFY(!Server.requests_.last().toLower().contains("authorization"));
    Server.codes_={401};
    Server.body_="fixture-secret";
    const auto Error=get(Client,{Service::Discogs,"/again?q=private-query"});
    QVERIFY(Error.data_.isEmpty() && Error.error_=="tag-online-reconnect");
    QVERIFY(!Leaked.load());
}

void TagOnlineTests::cancelled()
{
    Mock Server;
    QTemporaryDir Dir;
    LookupClient Client(Dir.path());
    Client.Fixture(Server.serverPort(),{Service::TMDB});
    QVERIFY(Client.SetKey(Service::TMDB,"fake"));
    Server.codes_={0};
    bool Late=false;
    const auto Ticket=Client.Request({Service::TMDB,"/delay"},this,[&](Reply){Late=true;});
    QTRY_COMPARE(Server.requests_.size(),1);
    Client.Cancel(Ticket);
    QVERIFY(get(Client,{Service::TMDB,"/next"}).error_.isEmpty());
    QVERIFY(!Late);
}

QTEST_GUILESS_MAIN(TagOnlineTests)
