#include "stdafx.h"
#include "indexServer.hpp"
#include "compat/sdk2.hpp"
#include "content/extract.hpp"
#include "content/extractWorker.hpp"
#include "UniqueLibs/remote/peer/view/render.hpp"
#ifdef HC_TAG_METRICS
#include "content/tagMetrics.hpp"
#endif
#include "indexDataStorage.hpp"
#include "service/serviceAccess.hpp"
#include "service/indexService.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "UniqueLibs/indexStartup.hpp"
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include <QCommandLineParser>
#include <QLockFile>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <QCryptographicHash>
#include <QJsonArray>

int main(int argc, char** argv)
{
    QCoreApplication App(argc, argv);
    QCoreApplication::setApplicationName("hc-indexd");
    if (argc == 4 && App.arguments().at(1) == "--view-render") {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        return hc::remote::peer::view::Render(reinterpret_cast<HANDLE>(App.arguments().at(2).toULongLong()),
            reinterpret_cast<HANDLE>(App.arguments().at(3).toULongLong()));
    }
    QCommandLineParser Parser;
    Parser.addHelpOption();
    Parser.addPositionalArgument("command", "user | service | install | uninstall | service-check | evbridge | stop | stats | ping | query | bench");
    Parser.addOption({QStringLiteral("accept-writable-install-risk"),
        QStringLiteral("일반 사용자가 쓸 수 있는 설치 폴더도 서비스로 등록한다. 이 폴더에 쓸 수 있는 프로그램이 SYSTEM 권한을 얻을 수 있다")});
    Parser.addOption({QStringLiteral("instance"), QStringLiteral("evbridge의 Everything 인스턴스 이름"), QStringLiteral("name")});
    Parser.addOption({QStringLiteral("pipe"), QStringLiteral("사용자 모드 파이프 이름"), QStringLiteral("name")});
    Parser.addOption({QStringLiteral("data"), QStringLiteral("사용자 색인 데이터 폴더"), QStringLiteral("directory")});
    Parser.addOption({QStringLiteral("config"), QStringLiteral("설정 파일(사용자 모드, 시험·측정용). 없으면 실행 파일 옆 HyperIndexer.json"), QStringLiteral("file")});
    Parser.addOption({QStringLiteral("on-demand"), QStringLiteral("마지막 HC가 닫힌 뒤 유휴 종료")});
    Parser.addOption({QStringLiteral("idle-ms"), QStringLiteral("유휴 확인 간격"), QStringLiteral("milliseconds"),
        QString::number(hc::index::DefaultIdleTimeoutMs)});
    Parser.addOption({QStringLiteral("root"), QStringLiteral("색인할 로컬 폴더"), QStringLiteral("directory")});
    Parser.addOption({QStringLiteral("query"), QStringLiteral("검색할 이름 또는 질의식"), QStringLiteral("text")});
    Parser.addOption({QStringLiteral("match"), QStringLiteral("이름·초성·문법·본문 검색 방식"), QStringLiteral("kind"), QStringLiteral("syntax")});
    Parser.addOption({QStringLiteral("scope"), QStringLiteral("검색 범위 폴더"), QStringLiteral("directory")});
    Parser.addOption({QStringLiteral("offset"), QStringLiteral("결과 시작 위치"), QStringLiteral("count"), QStringLiteral("0")});
    Parser.addOption({QStringLiteral("limit"), QStringLiteral("결과 행 수"), QStringLiteral("count"), QStringLiteral("50")});
    Parser.addOption({QStringLiteral("repeat"), QStringLiteral("측정 반복 횟수"), QStringLiteral("count"), QStringLiteral("5")});
    Parser.addOption({QStringLiteral("queries"), QStringLiteral("한 줄에 한 질의를 담은 UTF-8 파일 (bench에서 -는 표준 입력)"), QStringLiteral("file")});
    Parser.addOption({QStringLiteral("sort"), QStringLiteral("정렬 기준 (name, path, size, modified)"), QStringLiteral("column"), QStringLiteral("name")});
    Parser.addOption({QStringLiteral("descending"), QStringLiteral("내림차순 정렬")});
    Parser.addOption({QStringLiteral("exact"), QStringLiteral("bench: 첫 페이지가 근사 건수면 같은 커서로 다시 물어 정확 건수가 나올 때까지 시간을 잰다")});
    Parser.addOption({QStringLiteral("section"), QStringLiteral("추출용 공유 메모리 핸들"), QStringLiteral("handle")});
    Parser.addOption({QStringLiteral("bytes"), QStringLiteral("추출 입력 길이"), QStringLiteral("length")});
    Parser.addOption({QStringLiteral("format"), QStringLiteral("추출할 문서 형식"), QStringLiteral("extension")});
    Parser.addOption({QStringLiteral("worker"), QStringLiteral("상주 추출 워커로 요청을 계속 받는다")});
    Parser.addOption({"hcxw", "추출 프로토콜 판", "version"});
    Parser.addOption({QStringLiteral("request"), QStringLiteral("추출 워커 요청 이벤트 핸들"), QStringLiteral("handle")});
    Parser.addOption({QStringLiteral("response"), QStringLiteral("추출 워커 응답 이벤트 핸들"), QStringLiteral("handle")});
    Parser.addOption({QStringLiteral("test-hooks"), QStringLiteral("시험 빌드 전용 고장 주입을 켠다")});
#ifdef HC_TAG_METRICS
    Parser.addOption({"strata","표본 추출 후 읽을 확장자-크기 구간 목록","ids"});
    Parser.addOption({"config-dir","태그 점검 전용 빈 임시 설정 경로","directory"});
#endif
    Parser.process(App);
    const auto Args = Parser.positionalArguments();
    if (Args.size() != 1) return 2;
#ifdef HC_TAG_METRICS
    if (Args.front()=="tag-metrics")
        return hc::index::content::RunTagMetrics(Parser.value("root"),Parser.value("config-dir"),Parser.value("limit").toInt(),Parser.value("strata"));
#endif
    if (Args.front() == "extract") {
        if (Parser.isSet("worker"))
            return hc::index::content::RunExtractWorker(Parser.value("section").toULongLong(), Parser.value("request").toULongLong(),
                Parser.value("response").toULongLong(), Parser.isSet("test-hooks"), Parser.value("hcxw").toUInt());
        return hc::index::RunExtract(Parser.value("section").toULongLong(), Parser.value("bytes").toUInt(), Parser.value("format"));
    }
    if (Args.front() == "service") return hc::index::service::RunService();
    if (Args.front() == "install" || Args.front() == "uninstall")
        return hc::index::service::ChangeRegistration(Args.front() == "install", Parser.isSet("accept-writable-install-risk"));
    if (Args.front() == "evbridge") {
        static const QRegularExpression InstanceName(QStringLiteral("\\A[A-Za-z0-9_.-]{0,64}\\z"));
        if (!InstanceName.match(Parser.value("instance")).hasMatch()) return 2;
        return hc::index::compat::RunBridge(Parser.value("instance"));
    }
    const auto Pipe = Parser.value("pipe").isEmpty() ? hc::index::UserPipeName() : Parser.value("pipe");
    if (Args.front() == "user") {
        if (!hc::index::UserCanLaunch()) return 5;
        const bool OverrideData = Parser.isSet("data");
        const auto Data = OverrideData ? Parser.value("data") : hc::index::UserDataDirectory();
        if (!QDir::isAbsolutePath(Data) || !QDir().mkpath(Data)) return 3;
        const auto Hash = QCryptographicHash::hash(Pipe.toUtf8(), QCryptographicHash::Sha256).toHex();
        QLockFile Lock(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("hc-indexd-" + QString::fromLatin1(Hash) + ".lock"));
        Lock.setStaleLockTime(0);
        if (!Lock.tryLock()) return 3;
        QLockFile Writer(QDir(Data).filePath("writer.lock"));
        Writer.setStaleLockTime(0);
        if (!Writer.tryLock()) return 3;
        if (!OverrideData && hc::index::UserDataDirectory().compare(Data, Qt::CaseInsensitive)) return 3;
        // --config는 개발 빌드를 설치본과 따로 띄워 재는 용도다(설치본 설정·데이터를 건드리지 않게). --data와 --pipe를 함께 준다.
        const auto ConfigFile = Parser.isSet("config") ? QDir::cleanPath(QDir::fromNativeSeparators(Parser.value("config")))
            : QDir(App.applicationDirPath()).filePath("HyperIndexer.json");
        if (Parser.isSet("config") && (!QDir::isAbsolutePath(ConfigFile) || !OverrideData)) return 2;
        hc::index::IndexConfig Config(ConfigFile);
        if (!Config.Load()) return 6;
        hc::index::IndexCatalog Catalog;
        hc::index::IndexServer Server(Catalog, Config);
        if (!Server.listen(Pipe)) return 3;
        Catalog.Start(Parser.values("root"), Data, Config.Value());
        QTimer Idle;
        if (Parser.isSet("on-demand")) {
            bool Ok = false;
            const int Interval = Parser.value("idle-ms").toInt(&Ok);
            if (!Ok || Interval < 100 || Interval > 3600000) return 2;
            const auto Name = hc::index::ClientLifetimeName(Pipe);
            QObject::connect(&Idle, &QTimer::timeout, &App, [&App, Name] {
                const auto Handle = OpenMutexW(SYNCHRONIZE, FALSE, Name.c_str());
                if (Handle) CloseHandle(Handle);
                else if (GetLastError() == ERROR_FILE_NOT_FOUND) App.quit();
            });
            Idle.start(Interval);
        }
        return App.exec();
    }
    if (Args.front() == "service-check") {
        using namespace hc::index::service;
        const auto Root = NativeInstallRoot(App.applicationDirPath());
        const auto Report = ReportInstallation(Root);
        const bool Protected = !Report.reason_;
        const bool Overridable = Report.reason_ && Report.overridable_;
        const auto Result = QJsonDocument(QJsonObject{{"protected", Protected},
            {"path", QDir::fromNativeSeparators(QString::fromStdWString(Report.failed_.wstring()))},
            {"reason", Report.reason_ ? QString::fromLatin1(Report.reason_) : QString{}},
            {"overridable", Overridable}, {"accepted", Overridable && WritableInstallAccepted(Root)},
            {"message", Protected ? QStringLiteral("설치 경로의 관리자 보호를 확인했습니다.")
                : Overridable ? QStringLiteral("일반 사용자가 바꿀 수 있는 설치입니다(쓰기 권한 또는 소유자). 위험을 확인한 경우에만 서비스로 등록할 수 있습니다.")
                : QStringLiteral("서비스로 등록할 수 없습니다. 정션·심볼릭 링크, 해석할 수 없는 권한, 고정 볼륨이 아닌 경로 등 reason의 사유를 확인하십시오.")}});
        puts(Result.toJson(QJsonDocument::Compact).constData());
        return Protected ? 0 : 5;
    }
    if (Args.front() == "query" || Args.front() == "bench") {
        const bool Bench = Args.front() == "bench";
        bool OffsetOk, LimitOk, RepsOk;
        const auto Offset = Parser.value("offset").toUInt(&OffsetOk), Limit = Parser.value("limit").toUInt(&LimitOk);
        const auto Reps = Parser.value("repeat").toUInt(&RepsOk);
        if (!OffsetOk || !LimitOk || Limit == 0 || Limit > 1000 || !RepsOk || Reps == 0 || Reps > 1000) return 2;
        auto Queries = Parser.values("query");
        const bool StreamQueries = Bench && Parser.value("queries") == "-";
        QFile Input;
        if (StreamQueries && !Input.open(stdin, QIODevice::ReadOnly | QIODevice::Text)) return 2;
        if (!StreamQueries && Parser.isSet("queries")) {
            QFile File(Parser.value("queries"));
            if (!File.open(QIODevice::ReadOnly | QIODevice::Text)) return 2;
            while (!File.atEnd()) {
                const auto Line = QString::fromUtf8(File.readLine()).trimmed();
                if (!Line.isEmpty()) Queries.append(Line);
            }
        }
        if (Queries.empty() && !StreamQueries) Queries.append(QString{});
        std::optional<QTemporaryDir> Work;
        std::vector<std::shared_ptr<const hc::index::VolumeView>> Views;
        std::atomic_bool Stop = false;
        if (Bench && Parser.isSet("root")) {
            Work.emplace();
            if (!Work->isValid()) return 3;
            for (const auto& Root : Parser.values("root")) {
                const auto Path = Work->filePath(QString::number(Views.size()) + ".hcix");
                hc::index::ScopeRules Rules({"System Volume Information", Work->path()}, true, 16);
                QElapsedTimer Timer;
                Timer.start();
                if (!hc::index::NameIndex::Build(Root, Path, Rules, Stop, true)) return 3;
                const auto Elapsed = Timer.elapsed();
                auto Base = std::make_shared<hc::index::NameIndex>();
                Timer.restart();
                if (!Base->Open(Path, Root)) return 3;
                const auto Ms = double(Timer.nsecsElapsed()) / 1e6;
                puts(QJsonDocument(QJsonObject{{"volume", Root}, {"entries", qint64(Base->Count())}, {"buildMs", Elapsed},
                    {"openMs", Ms}, {"segmentBytes", QFileInfo(Path).size()}}).toJson(QJsonDocument::Compact).constData());
                fflush(stdout);
                auto View = std::make_shared<hc::index::VolumeView>();
                View->base_ = std::move(Base);
                Views.push_back(std::move(View));
            }
        }
        hc::index::IndexClient Client(Pipe);
        for (qsizetype At = 0; At < Queries.size() || StreamQueries; ++At) {
            QString Text;
            if (At < Queries.size()) Text = Queries[At];
            else {
                const auto Line = Input.readLine();
                if (Line.isNull()) break;
                Text = QString::fromUtf8(Line).trimmed();
                if (Text.isEmpty()) continue;
            }
            // The PoC query corpus includes a folder-size operation alongside its text queries.
            if (!Views.empty() && Text.startsWith("folder-size::")) {
                const auto Path = Text.sliced(13);
                QList<double> Times;
                std::optional<quint64> Size;
                for (uint I = 0; I < Reps; ++I) {
                    QElapsedTimer Timer;
                    Timer.start();
                    for (const auto& V : Views) {
                        Size = V->Folder(Path);
                        if (Size) break;
                    }
                    Times.append(double(Timer.nsecsElapsed()) / 1e6);
                }
                std::sort(Times.begin(), Times.end());
                const QJsonObject Result{{"query", Text}, {"folderBytes", Size ? QJsonValue(QString::number(*Size)) : QJsonValue(QJsonValue::Null)},
                    {"medianMs", Times[Times.size() / 2]}};
                puts(QJsonDocument(Result).toJson(QJsonDocument::Compact).constData());
                fflush(stdout);
                continue;
            }
            hc::index::SearchRequest Query{Text, Parser.value("match"), Parser.value("scope"), Offset, Limit};
            const auto Sort = QStringList{"name", "path", "size", "modified"}.indexOf(Parser.value("sort"));
            if (Sort < 0) return 2;
            Query.sort_ = hc::index::SortColumn(Sort);
            Query.descending_ = Parser.isSet("descending");
            QList<double> Times;
            hc::index::SearchPage Page;
            for (uint I = 0; I < (Bench ? Reps : 1); ++I) {
                QElapsedTimer Timer;
                Timer.start();
                if (Views.empty()) {
                    const auto Reply = Client.Request(hc::index::Message::Query, hc::index::wire::Encode(Query), 30000);
                    const auto Parsed = Reply ? hc::index::wire::DecodePage(*Reply) : std::nullopt;
                    if (!Parsed) return 4;
                    Page = *Parsed;
                } else Page = hc::index::SearchVolumes(Views, Query, Stop);
                Times.append(double(Timer.nsecsElapsed()) / 1000000.0);
            }
            QJsonObject Output{{"query", Text}, {"count", qint64(Page.total_)}, {"returned", Page.rows_.size()}};
            if (Views.empty()) Output["approximate"] = Page.approximate_;
            // 정확 건수 확정 시간: 새 커서로 첫 페이지를 받고, 근사면 같은 연결·같은 커서로 1행 페이지를 다시 물어 근사 표시가 꺼질 때까지 잰다.
            if (Bench && Views.empty() && Parser.isSet("exact")) {
                hc::index::IndexClient::Connection Session;
                QElapsedTimer Timer;
                Timer.start();
                auto Reply = Client.Request(Session, hc::index::Message::Query, hc::index::wire::Encode(Query), 30000);
                auto Current = Reply ? hc::index::wire::DecodePage(*Reply) : std::nullopt;
                auto Next = Query;
                Next.offset_ = 0;
                Next.limit_ = 1;
                while (Current && Current->approximate_ && Timer.elapsed() < 600000) {
                    QThread::msleep(20);
                    Next.revision_ = Current->revision_;
                    Reply = Client.Request(Session, hc::index::Message::Page, hc::index::wire::Encode(Next), 30000);
                    Current = Reply ? hc::index::wire::DecodePage(*Reply) : std::nullopt;
                }
                if (Current && !Current->approximate_) {
                    Output["exactMs"] = double(Timer.nsecsElapsed()) / 1000000.0;
                    Output["exactCount"] = qint64(Current->total_);
                } else Output["exactMs"] = QJsonValue::Null;
                // 연결(Session)이 닫히면 서버가 그 커서를 지운다.
            }
            if (Bench) {
                QCryptographicHash Digest(QCryptographicHash::Sha256);
                for (const auto& Row : Page.rows_) {
                    Digest.addData(Row.path_.toUtf8());
                    Digest.addData(QByteArrayView("\0", 1));
                }
                Output["pageSha256"] = QString::fromLatin1(Digest.result().toHex());
                std::sort(Times.begin(), Times.end());
                Output["medianMs"] = Times[Times.size() / 2]; Output["minMs"] = Times.front(); Output["maxMs"] = Times.back();
            } else {
                QJsonArray Rows;
                for (const auto& Row : Page.rows_) Rows.append(QJsonObject{{"path", Row.path_}, {"size", QString::number(Row.size_)}});
                Output["rows"] = Rows;
            }
            puts(QJsonDocument(Output).toJson(QJsonDocument::Compact).constData());
            if (StreamQueries) fflush(stdout);
        }
        return 0;
    }
    hc::index::Message Type;
    if (Args.front() == "stop") Type = hc::index::Message::Shutdown;
    else if (Args.front() == "stats") Type = hc::index::Message::Stats;
    else if (Args.front() == "ping") Type = hc::index::Message::Ping;
    else return 2;
    const auto Response = hc::index::IndexClient(Pipe).Request(Type, {}, 2000);
    if (!Response) return 4;
    if (!Response->isEmpty()) puts(Response->constData());
    return 0;
}
