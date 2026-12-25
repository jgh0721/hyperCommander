#include "stdafx.h"
#include "peerFixture.hpp"

/// 공통 라이브러리
#include "commonLibs/index/nameOrder.hpp"

/// 외부 라이브러리
#include <fmdock/DockManager.h>

namespace hc::search::test
{
    index::SearchRow Entry(const QString& Path, quint64 Size, const QString& Modified, bool Folder)
    {
        const auto Time = QDateTime::fromString(Modified,"yyyy-MM-dd HH:mm:ss");
        return {Path,Size,quint64(Time.toMSecsSinceEpoch()+11644473600000LL)*10000,
            quint32(Folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE)};
    }

    QString FakePc::Uri(const QString& Path) const { return PeerUri(id_,Path); }

    OpenIndex FakePc::Open(const std::shared_ptr<FakePc>& Self) const
    {
        return [Self] {
            return [Self](Operation Action, const SearchInput& Input, ResultCache::Ticket Ticket, std::stop_token Stop) {
                IndexReply Reply;
                ++Self->calls_;
                QElapsedTimer Clock;
                Clock.start();
                while (Clock.elapsed() < Self->delayMs_ && !Stop.stop_requested()) QThread::msleep(1);
                if (!Self->online_) {
                    Reply.error_ = IndexReply::Error::Disconnected;
                    return Reply;
                }
                QJsonArray Volumes;
                for (const auto& Root : Self->drives_)
                    Volumes.append(QJsonObject{{"root",Root},{"state","ready"},{"publication",int(Self->publication_)},{"filesystem","NTFS"},
                        {"label",!Self->id_.isEmpty() ? "" : Root == "C:/" ? "시스템" : Root == "D:/" ? "작업" : "보관"}});
                Reply.stats_ = {{"volumes",Volumes},{"mode",Self->service_ ? "service" : "user"},
                    {"nameOrderVersion",QString::number(index::order::KeyVersion())},
                    {"content",QJsonObject{{"documents",10},{"state",Self->service_ || !Self->content_ ? "disabled" : "ready"}}}};
                if (Action == Operation::Stats) return Reply;
                Reply.caps_ = index::SearchCapabilities{index::QueryOptions,true,bool(Self->service_),15};
                if (Action == Operation::Snippets) {
                    const std::scoped_lock Guard(Self->lock_);
                    QStringList Files;
                    Reply.snippets_.status_ = index::SnippetStatus::Ok;
                    for (const auto& File : Input.snippet_.files_) {
                        Files << File.path_;
                        Reply.snippets_.page_.rows_.append(index::SnippetRow{Self->name_ + "의 견적서",1,quint32(Self->name_.size()+2),3});
                    }
                    Self->snippets_.append(Files);
                    return Reply;
                }
                if (Input.query_.content_ && (Self->service_ || !Self->content_)) {
                    Reply.error_ = IndexReply::Error::Rejected;
                    return Reply;
                }
                ++Self->pages_;
                {
                    const std::scoped_lock Guard(Self->lock_);
                    Self->scopes_ << Input.scope_;
                }
                if (Self->large_) {
                    index::SearchPage Page{quint64(Self->large_),{},1};
                    const int End = int(std::min<quint64>(Self->large_,quint64(Ticket.offset_)+Ticket.limit_));
                    for (int I = int(Ticket.offset_); I < End; ++I) {
                        const int N = Input.descending_ ? Self->large_-1-I : I;
                        Page.rows_.append(index::SearchRow{QString("D:/자료/항목 %1.txt").arg(N,6,10,QChar('0')),quint64(N),quint64(N+1),32});
                    }
                    Reply.page_ = std::move(Page);
                    return Reply;
                }
                QList<index::SearchRow> Hits;
                const index::SearchExpression Test(Input.query_.content_ ? QString{} : Input.query_.expression_,true,{},Input.query_.options_);
                for (const auto& Row : Self->rows_) {
                    const auto Name = FileName(Row.path_);
                    if (!Input.scope_.isEmpty() && !Row.path_.startsWith(Input.scope_,Qt::CaseInsensitive)) continue;
                    if (Test.Matches(Name,Row) && std::all_of(Input.conditions_.cbegin(),Input.conditions_.cend(),
                        [&](const QString& Rule) { return index::SearchExpression(Rule,true).Matches(Name,Row); })) Hits.append(Row);
                }
                std::stable_sort(Hits.begin(),Hits.end(),[&](const auto& A, const auto& B) {
                    int C = index::order::Primary(A,B,Input.sort_);
                    if (!C) C = index::order::FullName(A.path_,B.path_);
                    return Input.descending_ ? C > 0 : C < 0;
                });
                Reply.page_ = index::SearchPage{quint64(Hits.size()),Hits.mid(Ticket.offset_,Ticket.limit_),1};
                return Reply;
            };
        };
    }

    PeerFixture::PeerFixture()
    {
        mine_ = std::make_shared<FakePc>();
        work_ = std::make_shared<FakePc>();
        note_ = std::make_shared<FakePc>();
        mine_->name_ = "내 PC";
        work_->id_ = "11111111-1111-4111-8111-111111111111";
        work_->name_ = "작업실 PC";
        note_->id_ = "22222222-2222-4222-8222-222222222222";
        note_->name_ = "노트북";
        mine_->rows_ = {
            Entry("D:/문서/견적서 모음",0,"2026-12-22 09:14:32",true),
            Entry("D:/문서/서식/견적서 서식.docx",39014,"2026-03-11 10:22:54"),
            Entry("D:/문서/견적서 모음/견적서_최종.pdf",1174405,"2026-12-22 09:14:32"),
            Entry("D:/내려받기/견적서.xlsx",48026,"2026-12-18 13:47:09"),
            Entry("D:/문서/견적서 모음/설비 견적서.xlsx",63898,"2026-08-13 17:55:20")};
        work_->rows_ = {
            Entry("D:/프로젝트/납품/원본/견적서 v2.xlsx",52941,"2026-12-19 18:05:40"),
            Entry("E:/보관/2026/견적서 모음.zip",88290099,"2026-12-05 17:30:11"),
            Entry("D:/프로젝트/서식/견적서 서식.docx",39014,"2026-03-11 10:22:54"),
            Entry("D:/프로젝트/납품/견적서_검토.pdf",2474640,"2026-12-23 15:02:18"),
            Entry("D:/프로젝트/납품/견적서.xlsx",49357,"2026-12-23 11:20:55"),
            Entry("D:/프로젝트/납품/원본/납품 견적서.pdf",1929380,"2026-12-20 16:38:27"),
            Entry("E:/보관/2026/설비/설비 견적서.pdf",3219128,"2026-08-14 11:09:45"),
            Entry("D:/프로젝트/운송/운송 견적서.docx",30310,"2026-11-27 14:21:03")};
        registered_ = {work_,note_};
        folders_ = {"D:/내려받기",PeerUri(work_->id_,"D:/프로젝트")};
        const auto Root = dir_.path();
        receiver_ = std::make_unique<settings::OpenReceiver>(nullptr,[] { return 1; },
            [this](const settings::OpenRequest& Request) { sent_.append(Request); });
        receiver_->Listen(settings::OpenScope(Root,Root));
        bridge_ = std::make_unique<HcBridge>(HcBridge::Target{Root,Root,[](const QString&) { return GetCurrentProcessId(); },{}});
    }

    QString PeerFixture::All() const
    {
        SearchScope Scope{true,{ScopePlace{}}};
        Scope.places_.append(ScopePlace{work_->id_,{}});
        return Scope.Text();
    }

    WindowServices PeerFixture::Services(bool Dark)
    {
        settings_.Load();
        const QByteArray Saved = R"({"format":"fmdock","version":2,"user":1,"focus":"matches","main":{"tree":{"split":"h","sizes":[232,976,360],"children":[{"area":["filtersFrame"],"current":"filtersFrame"},{"central":true,"split":"h","sizes":[976],"children":[{"area":["matches"],"current":"matches"}]},{"area":["previewFrame"],"current":"previewFrame"}]}}})";
        auto Layout = settings_.Draft().pages_["layout"].toObject();
        Layout["state"] = QString::fromLatin1(Saved.toBase64());
        settings_.Draft().pages_["layout"] = Layout;
        auto List = settings_.Draft().pages_["list"].toObject();
        List["lines"] = 1;
        settings_.Draft().pages_["list"] = List;
        settings_.Apply();
        InstallSearchTheme({{"general",QJsonObject{{"themeMode",Dark ? "dark" : "light"}}}},
            settings_.Current().pages_["font"].toObject());
        WindowServices Services;
        Services.open_ = mine_->Open(mine_);
        Services.bridge_ = bridge_.get();
        Services.settings_ = &settings_;
        Services.folders_ = folders_;
        Services.automatic_ = true;
        Services.volumes_ = {QJsonObject{{"root","C:/"}},QJsonObject{{"root","D:/"}},QJsonObject{{"root","E:/"}}};
        Services.fileAction_ = [this](QString Verb, QStringList Paths) {
            actions_.append({Verb,Paths});
            return true;
        };
        Services.openPeer_ = [this](const QString& Uri) { if (viewer_) opened_ << Uri; return viewer_; };
        auto& Peers = Services.peers_;
        Peers.checkMs_ = 100;
        Peers.computers_ = [this] {
            QList<PeerComputer> List;
            for (const auto& Pc : registered_) List.append({Pc->id_,Pc->name_});
            return List;
        };
        Peers.open_ = [this](const QString& Id) {
            for (const auto& Pc : {work_,note_}) if (Pc->id_ == Id) return Pc->Open(Pc);
            return OpenIndex{};
        };
        Peers.explain_ = [this](const QString& Id, std::stop_token) {
            ++explains_;
            return Id == work_->id_ ? work_->fault_.load() : note_->fault_.load();
        };
        Peers.connected_ = [this] { return connected_; };
        return Services;
    }

    bool Settle(SearchWindow& Window, IndexSession::State State)
    {
        const auto Done = [&] {
            const auto* Session = Window.Session();
            if (Session->Status() != State) return false;
            return std::none_of(Session->Computers().cbegin(),Session->Computers().cend(),
                [](const auto& Pc) { return Pc.link_ == SearchSession::Pc::Link::Connecting; });
        };
        return QTest::qWaitFor(Done,5000);
    }
}
