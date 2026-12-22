#include "stdafx.h"
#include "windowFixture.hpp"

/// 모듈
#include "runtime/countRequests.hpp"

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/indexSnippetClient.hpp"
#include "UniqueLibs/indexSearchSession.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPdfWriter>
#include <QPainter>
#include <QtCore/private/qzipwriter_p.h>
#include <io.h>
#include <winioctl.h>

using namespace hc;
using namespace hc::search;

WindowServices WindowFixture::Services(QString State)
{
    const auto Data = Example({});
    settings_.Load();
    settings_.Draft().history_ = Data.history_;
    // 1440px 시안 비교에는 필터를 고정하고 미리 보기를 360px로 둔 저장 배치를 쓴다.
    if (!State.isEmpty()) {
        const QByteArray Saved = R"({"format":"fmdock","version":2,"user":1,"focus":"matches","main":{"tree":{"split":"h","sizes":[232,816,360],"children":[{"area":["filtersFrame"],"current":"filtersFrame"},{"central":true,"split":"h","sizes":[816],"children":[{"area":["matches"],"current":"matches"}]},{"area":["previewFrame"],"current":"previewFrame"}]}}})";
        auto Layout = settings_.Draft().pages_["layout"].toObject();
        Layout["state"] = QString::fromLatin1(Saved.toBase64());
        settings_.Draft().pages_["layout"] = Layout;
    }
    auto Search = settings_.Draft().pages_["search"].toObject();
    Search["everythingFallback"] = true;
    if (State.startsWith("ac-")) Search["hideInaccessible"] = false;
    Search["content"] = State.startsWith("state-content");
    settings_.Draft().pages_["search"] = Search;
    auto List = settings_.Draft().pages_["list"].toObject();
    List["lines"] = State.endsWith("-2line") ? 2 : 1;
    settings_.Draft().pages_["list"] = List;
    if (State == "main-listfont-screen") {
        auto Font = settings_.Draft().pages_["font"].toObject();
        auto Choice = Font["list"].toObject();
        Choice["mode"] = "screen";
        Font["list"] = Choice;
        settings_.Draft().pages_["font"] = Font;
    }
    settings_.Apply();
    InstallSearchTheme({{"general",QJsonObject{{"themeMode", State == "main-dark" ? "dark" : "light"}}}},
        settings_.Current().pages_["font"].toObject());
    auto Open = [State,Rows = Data.rows_,Values = Data.tagValues_,Pub = publication_,Reads = reads_] {
        return [=](Operation Action,const SearchInput& Input,ResultCache::Ticket Ticket,std::stop_token) {
            IndexReply Reply;
            ++*Reads;
            if (Action == Operation::Snippets) return Reply;
            if (Action == Operation::Values) {
                Reply.page_ = index::SearchPage{};
                for (const auto& Value : Values.value(Input.field_)) {
                    Reply.values_.append(QList<meta::TagValue>{meta::TagValue{Value}});
                    Reply.page_->rows_.append(index::SearchRow{Value});
                    ++Reply.page_->total_;
                }
                return Reply;
            }
            if (State == "state-service") {
                Reply.error_ = IndexReply::Error::Disconnected;
                Reply.detail_ = QStringLiteral(R"(\\.\pipe\HyperCommander.Index.User.… 연결 실패 · 오류 2 (지정된 파일을 찾을 수 없습니다))");
                return Reply;
            }
            QJsonArray Volumes;
            for (auto Root : {"C:/","D:/","E:/"}) {
                const auto Letter = QLatin1Char(Root[0]);
                const bool Building = State == "state-indexing" && Letter == 'D';
                const bool Offline = State == "state-offline" && Letter == 'E';
                Volumes.append(QJsonObject{{"root",Root},{"state",Offline ? "offline" : Building ? "stale" : "ready"},
                    {"label",Letter == 'E' ? "보관" : Letter == 'D' ? "작업" : ""},{"publication",Pub->load()},{"filesystem",Letter == 'D' ? "ReFS" : "NTFS"}});
            }
            Reply.stats_ = {{"volumes",Volumes},{"content",QJsonObject{{"documents",3410},{"state","ready"}}}};
            if (Action == Operation::Stats) return Reply;
            Reply.caps_ = index::SearchCapabilities{index::QueryOptions,true,false,15};
            QList<index::SearchRow> Hits;
            const index::SearchExpression Test(Input.query_.expression_,true,{},Input.query_.options_);
            for (const auto& Row : Rows) {
                if (State == "state-offline" && Row.path_.startsWith("E:")) continue;
                const auto Name = FileName(Row.path_);
                if (Input.query_.content_) {
                    if (!QStringList{"2026 상반기 보고서.pdf","2026 하반기 보고서.pdf","회의록 2026-12-18.docx",
                        "searchWindow.cpp","README.rst","메모.txt"}.contains(Name)) continue;
                } else if (!Test.Matches(Name,Row)) continue;
                if (std::all_of(Input.conditions_.cbegin(),Input.conditions_.cend(),[&](const QString& Rule) {
                    return index::SearchExpression(Rule,true).Matches(Name,Row);
                })) Hits.append(Row);
            }
            QCollator Collator(QLocale{QLocale::Korean});
            Collator.setCaseSensitivity(Qt::CaseInsensitive);
            std::stable_sort(Hits.begin(),Hits.end(),[&](const auto& A,const auto& B) {
                const auto By = Input.sort_;
                const auto Compare = By == index::SortColumn::Name ? Collator.compare(FileName(A.path_),FileName(B.path_)) :
                    By == index::SortColumn::Path ? Collator.compare(A.path_,B.path_) : By == index::SortColumn::Size ?
                    int(A.size_ > B.size_)-int(A.size_ < B.size_) : int(A.modified_ > B.modified_)-int(A.modified_ < B.modified_);
                return Input.descending_ ? Compare > 0 : Compare < 0;
            });
            Reply.page_ = index::SearchPage{quint64(Hits.size()),Hits.mid(Ticket.offset_,Ticket.limit_),1};
            return Reply;
        };
    };
    return {Open,&bridge_,&settings_,{"D:/Projects"},true,
        {QJsonObject{{"root","C:/"}},QJsonObject{{"root","D:/"}},QJsonObject{{"root","E:/"}}},{},{},Data.fields_};
}

namespace
{
    QByteArray photo(QByteArray Model, int Year, int Rating)
    {
        QImage Image(24,24,QImage::Format_RGB32);
        Image.fill(Qt::white);
        QBuffer Jpeg;
        Jpeg.open(QIODevice::WriteOnly);
        if (!Image.save(&Jpeg,"JPEG")) return {};
        const auto Time = QByteArray::number(Year) + ":12:12 08:15:00";
        Model.append('\0');
        QBuffer Exif;
        Exif.open(QIODevice::WriteOnly);
        QDataStream Out(&Exif);
        Out.setByteOrder(QDataStream::LittleEndian);
        const int Count = Rating ? 4 : 3;
        const int Directory = 8 + 2 + Count * 12 + 4;
        const int Start = Directory + 18;
        Out << quint16(0x4949) << quint16(42) << quint32(8) << quint16(Count)
            << quint16(272) << quint16(2) << quint32(Model.size()) << quint32(Start)
            << quint16(306) << quint16(2) << quint32(20) << quint32(Start+Model.size());
        if (Rating) Out << quint16(18246) << quint16(3) << quint32(1) << quint32(Rating);
        // 촬영 시각은 Exif 하위 디렉터리의 DateTimeOriginal이다. IFD0의 수정 시각과 구분한다.
        Out << quint16(34665) << quint16(4) << quint32(1) << quint32(Directory) << quint32(0)
            << quint16(1) << quint16(36867) << quint16(2) << quint32(20) << quint32(Start+Model.size()) << quint32(0);
        const auto Payload = QByteArray("Exif\0\0",6)+Exif.data()+Model+Time+'\0';
        return Jpeg.data().left(2) + QByteArray::fromHex("ffe100") + char(Payload.size()+2) + Payload + Jpeg.data().mid(2);
    }

    QByteArray document(QString Name, QString Body)
    {
        if (!Name.endsWith(".pdf") && !Name.endsWith(".docx")) return Body.toUtf8();
        QBuffer Data;
        Data.open(QIODevice::WriteOnly);
        if (Name.endsWith(".pdf")) {
            QPdfWriter Writer(&Data);
            Writer.setResolution(96);
            QPainter Painter(&Writer);
            Painter.setFont(QFont("Malgun Gothic",11));
            Painter.drawText(QRect(20,20,690,950),Qt::TextWordWrap,Body);
        } else {
            QZipWriter Zip(&Data);
            Zip.addFile("[Content_Types].xml",R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>)");
            Zip.addFile("_rels/.rels",R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>)");
            Zip.addFile("word/document.xml",QByteArray(R"(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>)")
                + Body.toHtmlEscaped().toUtf8() + "</w:t></w:r></w:p></w:body></w:document>");
            Zip.close();
        }
        return Data.data();
    }

    QByteArray media(const QString& Name)
    {
        const auto Extension = QFileInfo(Name).suffix();
        const auto Media = qEnvironmentVariable("HC_SRH_MEDIA");
        const auto Id = Extension == "mp3" ? "music" : Extension == "flac" ? "record" : Name.startsWith("회의") ? "meeting" : "plan";
        QFile Sample((Media.isEmpty() ? QCoreApplication::applicationDirPath()+"/tag-data/core/sample" : Media+'/'+Id)+'.'+Extension);
        if (!Sample.open(QIODevice::ReadOnly)) return {};
        auto Bytes = Sample.readAll();
        if (!Media.isEmpty() && Extension == "mp3" && Bytes.startsWith("ID3")) {
            // ID3v2.3의 첫 프레임에 POPM(4/5)을 추가하고 syncsafe 태그 길이를 고친다.
            const auto Frame = QByteArray::fromHex("504f504d000000080000686300c000000000");
            int Size = 0;
            for (int I = 6; I <= 9; ++I) Size = Size*128 + Bytes.at(I);
            Size += Frame.size();
            for (int I = 9; I >= 6; --I) { Bytes[I] = char(Size & 127); Size >>= 7; }
            Bytes.insert(10,Frame);
        }
        return Bytes;
    }
}

void WindowTests::daemon() { runDaemon(false); }

void WindowTests::contentBoards()
{
    if (QGuiApplication::platformName() != "windows") QSKIP("Native viewer requires a Windows desktop");
    runDaemon(true);
}

void WindowTests::runDaemon(bool Boards)
{
    using namespace index;
    QTemporaryDir Temp(QDir::current().filePath("search-data-XXXXXX"));
    QVERIFY(Temp.isValid());
    const auto Root = Temp.filePath("sample");
    auto Rows = Example({}).rows_;
    QCOMPARE(Rows.size(),43);
    const QHash<QString,QString> Bodies{
        {"2026 상반기 보고서.pdf","상반기 색인 서비스 도입 검토 결과를 정리했다.\n검색 지연은 평균 3 ms 안쪽이다."},
        {"2026 하반기 보고서.pdf","하반기에는 색인 서비스를 모든 볼륨으로 넓혔다.\nReFS 볼륨은 디렉터리 변경을 따로 추적한다.\n내용 색인은 문서 3,410개를 담았다.\n색인 서비스 장애 때 대응 절차를 정리했다."},
        {"회의록 2026-12-18.docx","안건 1. 파일 검색 창 시안 검토\n안건 2. 색인 서비스 설정 화면 정리\n결정: 결과 안에서 찾기는 Ctrl+S 를 그대로 쓴다."},
        {"searchWindow.cpp","/// 색인 서비스에 검색어를 보내고 첫 페이지를 받는다\nrequest_.match_ = \"everything\";"},
        {"README.rst","HC 색인 서비스 hc-indexd 는 로그온할 때 시작한다.\n설정은 HyperIndexer.json 에 있다.\n색인 서비스를 멈추려면 HC 설정 › 파일 색인에서 실행 방식을 바꾼다."},
        {"메모.txt","장보기: 우유, 사과\n색인 서비스 재시작 확인할 것"}
    };
    if (qEnvironmentVariableIsSet("HC_SRH_TAG_BOARDS") && !Boards)
        for (auto& Row : Rows) Row.modified_ += QDate::currentDate().daysTo(QDate(2026,12,20))*864000000000LL;
    if (Boards) {
        Rows.removeIf([&](const auto& Row) { return !Bodies.contains(FileName(Row.path_)); });
        for (auto& Row : Rows) Row.modified_ += QDate::currentDate().daysTo(QDate(2026,12,20))*864000000000LL;
        QVERIFY(QDir().mkpath(Root+"/other"));
        for (int I = 0; I < 3410-Rows.size(); ++I) {
            QFile Other(Root+"/other/"+QString::number(I)+".txt");
            QVERIFY(Other.open(QIODevice::WriteOnly));
            QVERIFY(Other.write("another document") > 0);
        }
    }
    auto Local = [Root](const SearchRow& Row) { return Root + '/' + QString(Row.path_).remove(1,1); };
    const auto Attributes = qScopeGuard([&] {
        for (const auto& Row : Rows) if (!(Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY))
            SetFileAttributesW(reinterpret_cast<LPCWSTR>(Local(Row).utf16()),FILE_ATTRIBUTE_NORMAL);
    });
    for (const auto& Row : Rows) {
        const auto Path = Local(Row);
        const QFileInfo Info(Path);
        const auto Name = Info.fileName();
        if (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY) { QVERIFY(QDir().mkpath(Path)); continue; }
        QVERIFY(QDir().mkpath(Info.path()));
        QByteArray Bytes;
        if (Bodies.contains(Name)) Bytes = document(Name,Bodies[Name]);
        const bool Photo = Name.endsWith(".jpg");
        const bool Clip = QStringList{"mp3","flac","mp4"}.contains(Info.suffix());
        if (Photo) Bytes = photo(Name.startsWith("IMG_20261212") ? "Galaxy S26" : "Sony A7 IV",
            Name.startsWith("IMG") ? 2026 : 2025, Name.contains("0816") ? 0 : Name.contains("2102") ? 4 : 5);
        if (Clip) Bytes = media(Name);
        if (Clip || Photo || Bodies.contains(Name)) QVERIFY2(!Bytes.isEmpty(),qPrintable(Name));
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        DWORD Returned = 0;
        if (Row.size_ > 1048576) QVERIFY(DeviceIoControl(reinterpret_cast<HANDLE>(_get_osfhandle(File.handle())),
            FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&Returned,nullptr));
        QVERIFY(quint64(Bytes.size()) <= Row.size_);
        if (Bodies.contains(Name) && !Name.endsWith(".pdf") && !Name.endsWith(".docx"))
            Bytes += QByteArray(Row.size_ - Bytes.size(),' ');
        if (Boards && Name.endsWith(".pdf")) {
            const auto At = Bytes.lastIndexOf("startxref");
            QVERIFY(At > 0);
            Bytes.insert(At,QByteArray(Row.size_-Bytes.size(),'\n'));
        }
        QCOMPARE(File.write(Bytes),Bytes.size());
        QVERIFY(File.resize(Row.size_));
        if (Boards) QVERIFY(File.setFileTime(QDateTime(QDate(2026,11,2),QTime(9,10)),QFile::FileBirthTime));
        File.close();
        QCOMPARE(quint64(QFileInfo(Path).size()),Row.size_);
        QVERIFY(SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()),Row.attributes_));
    }
    for (const auto& Row : Rows) {
        const auto Path = Local(Row);
        const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()),FILE_WRITE_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        QVERIFY(File != INVALID_HANDLE_VALUE);
        FILETIME Time{DWORD(Row.modified_),DWORD(Row.modified_ >> 32)};
        const auto Changed = SetFileTime(File,nullptr,nullptr,&Time);
        CloseHandle(File);
        QVERIFY(Changed);
        WIN32_FILE_ATTRIBUTE_DATA Data{};
        QVERIFY(GetFileAttributesExW(reinterpret_cast<LPCWSTR>(Path.utf16()),GetFileExInfoStandard,&Data));
        QCOMPARE((quint64(Data.ftLastWriteTime.dwHighDateTime)<<32) | Data.ftLastWriteTime.dwLowDateTime,Row.modified_);
        QCOMPARE(Data.dwFileAttributes & 55u,Row.attributes_);
    }

    auto Config = DefaultIndexerConfig();
    auto Content = Config["content"].toObject();
    Content["enabled"] = true;
    Content["office"] = true;
    Content["roots"] = QJsonArray{Root};
    Content["maxFileKb"] = 4096;
    Content["exclude"] = QJsonArray{};
    Config["content"] = Content;
    QFile File(Temp.filePath("index.json"));
    QVERIFY(File.open(QIODevice::WriteOnly));
    QVERIFY(File.write(QJsonDocument(Config).toJson()) > 0);
    File.close();
    const auto Pipe = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QProcess Daemon;
    Daemon.start(QCoreApplication::applicationDirPath()+"/hc-indexd.exe",
        {"user","--root",Root,"--pipe",Pipe,"--data",Temp.filePath("index"),"--config",File.fileName()});
    QVERIFY(Daemon.waitForStarted());
    IndexClient Client(Pipe);
    const auto Close = qScopeGuard([&] {
        Client.Request(Message::Shutdown,{},3000);
        if (Daemon.state() != QProcess::NotRunning) Daemon.waitForFinished(5000);
    });
    auto Stats = [&] {
        const auto Bytes = Client.Request(Message::Stats,{},500);
        return QJsonDocument::fromJson(Bytes.value_or(QByteArray{})).object();
    };
    QTRY_VERIFY_WITH_TIMEOUT(Stats()["volumes"].toArray().at(0).toObject()["state"] == "ready",20000);
    if (Boards) {
        QTRY_VERIFY_WITH_TIMEOUT(Stats()["content"].toObject()["state"] == "ready",60000);
        QCOMPARE(Stats()["content"].toObject()["documents"].toInt(),3410);
        verifyContent(Pipe,Root);
        return;
    }
    IndexSession Session(NativeIndex(Pipe));
    SearchInput Input{ParseQuery("2026")};
    Input.limit_ = 7;
    Session.Search(Input,0);
    QTRY_VERIFY(Session.Status() != IndexSession::State::Reading);
    QCOMPARE(Session.Status(),IndexSession::State::Results);
    QVERIFY(Session.Capabilities() && Session.Capabilities()->snippet_);
    QCOMPARE(Session.Cache().Received(),7u);
    CountRequests Counts(NativeIndex(Pipe));
    QSignalSpy Totals(&Counts,&CountRequests::counted);
    const auto Plan = Suggest(Example("2026 ext:")).counts_;
    Counts.Start(Plan,Input);
    Session.Next();
    QTRY_COMPARE(Session.Status(),IndexSession::State::Results);
    QCOMPARE(Session.Cache().Received(),14u);
    QTRY_COMPARE_WITH_TIMEOUT(Totals.size(),7,10000);
    for (const auto& Row : Totals)
        qInfo() << "native count" << Plan.candidates_[Row[1].toInt()].query_.expression_
            << "limit" << Plan.Limit << Row[2].toString() << "main" << Session.Cache().Received();
    QCOMPARE(Totals.first()[2].toString(),"6개");
    while (Session.Cache().Next()) {
        Session.Next();
        QTRY_COMPARE(Session.Status(),IndexSession::State::Results);
    }
    QVERIFY(Session.Cache().Complete());
    qInfo() << "fixture 43/name 2026" << Session.Cache().Total();
    QVERIFY(Session.Cache().Total() >= 24);
    for (const auto& Entry : Session.Cache().Rows())
        if (std::none_of(Rows.begin(),Rows.end(),[&](const auto& Row) { return Entry.path_ == Local(Row); }))
            qInfo() << "extra folder" << Entry.path_.mid(Root.size());
    QSet<QString> Seen;
    Session.Search({ParseQuery("")},0);
    QTRY_COMPARE(Session.Status(),IndexSession::State::Results);
    for (const auto& Row : Session.Cache().Rows()) Seen.insert(Row.path_);
    for (const auto& Row : Rows) QVERIFY2(Seen.contains(Local(Row)),qPrintable(Local(Row)));
    Session.SetVisible(true);
    const auto Publication = Stats()["volumes"].toArray().at(0).toObject()["publication"].toInteger();
    QVERIFY(Publication > 0);
    QFile Added(Root+"/new.txt");
    QVERIFY(Added.open(QIODevice::WriteOnly));
    Added.close();
    QTRY_VERIFY_WITH_TIMEOUT(Stats()["volumes"].toArray().at(0).toObject()["publication"].toInteger() > Publication,12000);
    Session.CheckPublication();
    QTRY_COMPARE(Session.Status(),IndexSession::State::Changed);
    QCOMPARE(Session.Cache().Rows().size(),Seen.size());
    QTRY_VERIFY_WITH_TIMEOUT(Stats()["content"].toObject()["state"] == "ready",30000);
    Session.Search({ParseQuery("색인 서비스",0,true)},0);
    QTRY_COMPARE_WITH_TIMEOUT(Session.Status(),IndexSession::State::Results,12000);
    const auto Matches = Session.Cache().Rows();
    qInfo() << "content count" << Matches.size();
    QCOMPARE(Matches.size(),Bodies.size());
    SnippetRequest Snippets{"색인 서비스",{}};
    for (const auto& Row : Matches) {
        qInfo() << "content" << FileName(Row.path_);
        Snippets.files_.append({Row.path_,Row.modified_});
    }
    {
        IndexClient::Connection Connection;
        const auto Result = ReadSnippets(Client,Connection,Snippets);
        QCOMPARE(Result.status_,SnippetStatus::Ok);
        // 전체 상태만 building으로 주입한다. 부분 검색을 허용한 호출은 전체 범위도 서버가 판정한다.
        auto Partial = Stats();
        Partial["content"] = QJsonObject{{"state","building"}};
        const auto Known = QJsonDocument(Partial).toJson();
        IndexClient::Connection Scoped;
        SearchRequest Query{"색인 서비스","content",{}};
        QVERIFY(!ReadIndexPage(Scoped,Query,{},Client,Known).page_);
        const auto All = ReadIndexPage(Scoped,Query,{},Client,Known,true);
        QVERIFY(All.page_);
        QCOMPARE(All.page_->rows_.size(),6);
        Query.scope_ = Root;
        QVERIFY(!ReadIndexPage(Scoped,Query,{},Client,Known).page_);
        const auto Within = ReadIndexPage(Scoped,Query,{},Client,Known,true);
        QVERIFY(Within.page_);
        QCOMPARE(Within.page_->rows_.size(),6);
        auto Stale = Snippets;
        ++Stale.files_[0].modified_;
        const auto Changed = ReadSnippets(Client,Connection,Stale);
        QCOMPARE(Changed.status_,SnippetStatus::Ok);
        QVERIFY(!Changed.page_.rows_.first().hits_ && Changed.page_.rows_.first().text_.isEmpty());
        QVERIFY(std::all_of(Result.page_.rows_.cbegin(),Result.page_.rows_.cend(),[](const auto& Row) { return Row.hits_ > 0; }));
    }
    if (!qEnvironmentVariableIsEmpty("HC_SRH_MEDIA")) {
        for (const auto& Pair : QList<QPair<QString,int>>{{"artist:공유",1},{"artist:현장",1},
            {"tag.photo.camera:Galaxy",2},{"tag.photo.camera:Sony",2},{"tag.video.codec:AVC",1},{"tag.video.codec:HEVC",1}}) {
            auto Read = [&] {
                Session.Search({ParseQuery(Pair.first)},0);
                QElapsedTimer Wait;
                Wait.start();
                while (Session.Status() == IndexSession::State::Reading && Wait.elapsed()<5000) QTest::qWait(20);
                return int(Session.Cache().Total());
            };
            qInfo() << "native metadata" << Pair.first;
            QTRY_COMPARE_WITH_TIMEOUT(Read(),Pair.second,5000);
            qInfo() << Pair.first << Pair.second;
        }
        QSignalSpy Values(&Counts,&CountRequests::valuesReady);
        Input.query_ = ParseQuery("");
        Input.field_ = "tag.artist";
        Counts.Start({},Input);
        QTRY_COMPARE_WITH_TIMEOUT(Values.size(),1,10000);
        const auto Artists = Values.first()[1].toStringList();
        qInfo() << "native artist values" << Artists;
        QVERIFY(Artists.contains("공유 음악단"));
        QVERIFY(Artists.contains("현장 팀"));
        verifyTags(Pipe,Root);
        if (qEnvironmentVariableIsSet("HC_SRH_TAG_BOARDS")) {
            for (const auto& Suffix : QStringList{"","-dark"}) {
                verifyCompletion("ac-tag-prefix"+Suffix,"tag.p",1,Pipe,Root);
                verifyCompletion("ac-tag-id"+Suffix,"tag.photo.camera:",2,Pipe,Root);
                verifyCompletion("ac-tag-artist"+Suffix,"artist:",2,Pipe,Root);
            }
        }
    }
}
