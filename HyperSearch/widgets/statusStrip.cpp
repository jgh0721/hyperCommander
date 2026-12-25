#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "refineBar.hpp"
#include "previewPane.hpp"
#include "peerText.hpp"
#include "resultView.hpp"
#include "searchStyle.hpp"
#include "core/searchText.hpp"

/// 외부 라이브러리
#include <fmwidgets/StatusDot.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/MenuIcons.h>
#include <QPlainTextEdit>
#include <QGridLayout>

namespace hc::search
{
    namespace
    {
        using State = IndexSession::State;

        QString drive(const QJsonObject& Volume)
        {
            const auto Path = Volume["root"].toString();
            return Path.size() > 1 && Path[1] == ':' ? Path.left(2) : Path;
        }

        QString number(quint64 N) { return QLocale(QLocale::Korean).toString(N); }

        void label(QPainter& P, const QWidget* W, QRect R, const QString& Value, QColor Ink, int Px = 15, bool Bold = false)
        {
            P.setPen(Ink);
            P.setFont(face(W,Px,Bold));
            P.drawText(R,Qt::AlignVCenter,P.fontMetrics().elidedText(Value,Qt::ElideRight,R.width()));
        }
    }

    void SearchWindow::buildStatus(QVBoxLayout* Layout)
    {
        auto* Area = new Strip(this,"bannerArea",50);
        Layout->addWidget(Area);
        auto* Slot = Area->Row();
        Slot->setContentsMargins(8,0,8,8);
        banner_ = new Strip(Area,"banner",42,[this](QPainter& P,const Colors& C,QRect R) {
            const auto Tone = T(banner_->property("tone").toInt());
            const bool Warn = Tone == T::Warn;
            const auto Accent = C[Warn && !C.isDark() ? T::Shield : Tone];
            frame(P,R,mix(C[T::Surface],Accent,Warn ? 16 : 9),
                mix(C[T::Line],Accent,Warn ? 55 : Tone == T::Danger ? 45 : 40));
            P.save();
            P.translate(33,29);
            P.rotate(180);
            paintGlyph(&P,G::Info,QRect(0,0,16,16),C[T::Fg]);
            P.restore();
            const auto Title = banner_->property("title").toString();
            int Space = 9;
            for (auto* Button : {buttons_["notice"],buttons_["notice2"]}) if (!Button->isHidden()) Space += Button->width()+12;
            const auto Line = R.adjusted(45,0,-Space,0);
            label(P,this,Line,Title,C[T::Fg],14,true);
            const auto Start = P.fontMetrics().horizontalAdvance(Title)+5;
            if (Start < Line.width()) label(P,this,Line.adjusted(Start,0,0,0),banner_->property("message").toString(),C[T::Fg2],14);
        });
        Slot->addWidget(banner_);
        auto* NoticeRow = banner_->Row(0,9);
        NoticeRow->setSpacing(12);
        NoticeRow->addStretch();
        for (auto Id : {"notice","notice2"}) {
            auto* Notice = new BarButton(banner_,Id,{},87,24);
            NoticeRow->addWidget(Notice);
            buttons_[Id] = Notice;
            connect(Notice,&QToolButton::clicked,this,[this,Notice] { run(Notice->property("command").toString()); });
        }
        Area->hide();

        refine_ = new RefineBar(this);
        Layout->addWidget(refine_);
        body_ = new Strip(this,"body",0);
        Layout->addWidget(body_,1);
        auto* Panes = body_->Row();
        Panes->setContentsMargins(8,0,8,8);
        auto* Center = new QWidget(body_);
        auto* Stack = new QGridLayout(Center);
        Stack->setContentsMargins(0,0,0,0);
        results_ = new ResultView(session_,prefs_.pages_,services_.product_,Center);
        Stack->addWidget(results_,0,0);
        buildDocks(Center);
        connect(results_,&ResultView::selectionChanged,this,[this] {
            selected_ = results_->Current();
            collapseFilter();
            updateBar();
            updateStatus();
        });
        connect(results_,&ResultView::preferencesChanged,this,[this](const QJsonObject& Values) { changePage("list",Values); });
        connect(results_,&ResultView::sortRequested,this,&SearchWindow::sortBy);
        connect(results_,&ResultView::command,this,&SearchWindow::run);
        connect(results_,&ResultView::contextRequested,this,&SearchWindow::context);
        auto* Overlay = new QWidget(Center);
        Overlay->setObjectName("resultMessage");
        Stack->addWidget(Overlay,0,0);
        auto* Body = new QVBoxLayout(Overlay);
        Body->setContentsMargins(0,25,0,48);
        Body->setSpacing(0);
        auto* Error = new Strip(Overlay,"errorPanel",276,[this](QPainter& P,const Colors& C,QRect R) {
            frame(P,R,C[T::Surface],C[T::Line],8);
            frame(P,QRect(17,21,32,32),mix(C[T::Surface],C[T::Danger],12),Qt::transparent);
            P.save();
            P.translate(41,45);
            P.rotate(180);
            paintGlyph(&P,G::Info,QRect(0,0,16,16),C[T::Danger]);
            P.restore();
            label(P,this,{61,17,680,22},text::Service,C[T::Fg],16,true);
            if (session_->Status() == State::Retry)
                label(P,this,{61,41,680,16},text::Reconnect.arg(session_->Attempt()).arg(session_->Seconds()),C[T::Fg2],12);
            P.fillRect(1,73,R.width()-2,1,C[T::Line]);
            const QStringList Labels{"무엇","왜","영향","다음 행동"};
            const QStringList Values{text::What,text::Why,text::Impact};
            for (int I = 0; I < Labels.size(); ++I) {
                label(P,this,{17,82+36*I,96,I == 3 ? 32 : 20},Labels[I],C[T::Fg3],14);
                if (I < 3) label(P,this,{125,82+36*I,624,20},Values[I],C[T::Fg],14);
            }
            P.fillRect(1,230,R.width()-2,1,C[T::Line]);
            P.setFont(searchMono());
            P.setPen(C[T::Fg2]);
            P.drawText(QRect(125,243,624,20),Qt::AlignVCenter,P.fontMetrics().elidedText(
                session_->Detail().isEmpty() ? text::Service : session_->Detail(),Qt::ElideRight,624));
        });
        Error->setFixedWidth(766);
        Error->setAccessibleName(text::Service);
        Body->addWidget(Error,0,Qt::AlignTop|Qt::AlignHCenter);
        auto Action = [&](QString Id, QString Caption, int X, int Width, BarButton::Kind Type) {
            auto* B = new BarButton(Error,Id,Caption,Width,32,Type);
            B->move(X,190);
            buttons_[Id] = B;
            connect(B,&QToolButton::clicked,this,[this,Id] { run(Id == "indexSettings" ? "index" : Id); });
        };
        Action("start",text::Start,125,109,BarButton::Primary);
        Action("indexSettings",text::Settings,242,128,BarButton::Normal);
        Action("fallback",text::Fallback,378,167,BarButton::Flat);
        auto* Detail = new BarButton(Error,"detail","세부 정보 ▸",102,32,BarButton::Flat);
        Detail->setFont(face(this,14));
        Detail->move(9,237);
        Detail->setCheckable(true);
        auto* Details = new QPlainTextEdit(Error);
        Details->setReadOnly(true);
        Details->setGeometry(17,276,732,72);
        Details->hide();
        connect(Detail,&QToolButton::toggled,this,[this,Details,Error,Detail](bool Show) {
            Detail->setText(Show ? "세부 정보 ▾" : "세부 정보 ▸");
            Error->setFixedHeight(Show ? 364 : 276);
            Details->setPlainText(session_->Detail().isEmpty() ? text::Service : session_->Detail());
            Details->setVisible(Show);
        });
        Body->addStretch();
        auto* Empty = new Strip(Overlay,"empty",178,[this](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(R,C[T::Surface]);
            fm::style::paintMenuIcon(&P,u"zoomout",QRect(219,3,42,42),C[T::Fg3]);
            P.setFont(face(this,16,true));
            P.setPen(C[T::Fg]);
            P.drawText(QRect(0,60,480,22),Qt::AlignCenter,P.fontMetrics().elidedText(text::Empty.arg(query_),Qt::ElideMiddle,480));
            P.setFont(face(this,15));
            P.setPen(C[T::Fg2]);
            P.drawText(QRect(10,94,460,44), Qt::AlignHCenter | Qt::TextWordWrap,
                chips_.empty() ? text::EmptyName : text::EmptyFiltered.arg(chips_.size()));
        });
        Empty->setFixedWidth(480);
        Body->addWidget(Empty,0,Qt::AlignCenter);
        Body->addStretch();
        auto* TryPath = new BarButton(Empty,"tryPath","경로까지 찾기",175,32);
        TryPath->hint_ = "Alt+P";
        TryPath->move(0,146);
        auto* Unfilter = new BarButton(Empty,"unfilter","조건 지우기",114,32);
        Unfilter->move(183,146);
        auto* TryContent = new BarButton(Empty,"tryContent","내용에서 찾기",175,32);
        TryContent->hint_ = "Alt+2";
        TryContent->move(305,146);
        connect(TryPath,&QToolButton::clicked,this,[this] { options_ |= index::MatchPath; search(true); });
        connect(Unfilter,&QToolButton::clicked,this,[this] { SetConditions({}); });
        connect(TryContent,&QToolButton::clicked,this,[this] { run("content"); });

        status_ = new Strip(this,"status",24,[this](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(0,0,R.width(),1,C[T::Line]);
            const auto Left = status_->property("left").toString();
            label(P,this,R.adjusted(16,0,-R.width()/2,0),Left,C[T::Fg2],12);
            const int Start = 16 + P.fontMetrics().horizontalAdvance(Left);
            int Right = R.width()-16;
            for (qsizetype I = marks_.size(); I-- > 0;) {
                const auto& Mark = marks_.at(I);
                const int Width = P.fontMetrics().horizontalAdvance(Mark.text_) + 16;
                // 자리가 모자라면 앞의 PC부터 줄인다. 전체는 도구 설명에 있다.
                if (Right-Width < Start+16) break;
                Right -= Width;
                P.drawText(QRect(Right+16,1,Width-16,23),Qt::AlignVCenter,Mark.text_);
                fm::ui::paintStatusDot(P,QPointF(Right+4,13),fm::ui::statusColor(this,T(Mark.tone_)),Mark.hollow_);
                Right -= 16;
            }
            const auto Volumes = session_->Many() ? QJsonArray{} : services_.volumes_;
            for (qsizetype I = Volumes.size(); I-- > 0;) {
                const auto V = Volumes[I].toObject();
                const auto State = status_->property("serviceError").toBool() ? QString("error") : V["state"].toString();
                const auto Text = drive(V) + (State == "offline" ? tr(" 연결 끊김") : QString{});
                const auto Width = P.fontMetrics().horizontalAdvance(Text) + 12;
                Right -= Width;
                P.drawText(QRect(Right+12,1,Width-12,23),Qt::AlignVCenter,Text);
                P.save();
                P.setRenderHint(QPainter::Antialiasing);
                P.setPen(Qt::NoPen);
                P.setBrush(C[State == "ready" ? T::Ok : State == "offline" ? T::Fg3 :
                    State == "error" ? T::Danger : C.isDark() ? T::Warn : T::Shield]);
                P.drawEllipse(Right,9,8,8);
                P.restore();
                Right -= 12;
            }
            P.setFont(searchMono());
            const int Width = std::min(560,Right-Start-12);
            if (Width > 0) P.drawText(QRect(Start,1,Right-Start+12,23),Qt::AlignCenter,
                P.fontMetrics().elidedText(status_->property("expression").toString(),Qt::ElideRight,Width));
        });
        Layout->addWidget(status_);
        updateBar();
        updateStatus();
    }

    void SearchWindow::updateStatus()
    {
        const auto StateNow = session_->Status();
        const auto Stats = session_->Stats();
        const auto Volumes = Stats["volumes"].toArray();
        const auto& Cache = session_->Cache();
        const auto Content = Stats["content"].toObject();
        const bool BodySearch = input_.query_.content_;
        const bool ServiceMode = Stats["mode"] == "service" ||
            (session_->Capabilities() && session_->Capabilities()->service_);
        const bool Failed = StateNow == State::Failed;
        // 여러 PC를 찾을 때는 색인기 하나가 멈춰도 다른 PC의 결과를 가리지 않고 띠로 알린다.
        const bool Many = session_->Many();
        const auto* Mine = Many ? session_->Find(0) : nullptr;
        const bool Service = !Many && (StateNow == State::Retry || (Failed && Stats.isEmpty() && !session_->Everything()));
        const bool Down = Service || (Mine && Mine->Lost());
        QString Title, Message, Building, Offline, Label;
        QStringList Tips;
        for (const auto& Entry : Volumes) {
            const auto Volume = Entry.toObject();
            const auto State = Volume["state"].toString();
            const auto Root = drive(Volume);
            if (State == "building" || State == "stale" || State == "catching-up") Building = Root;
            if (State == "offline") {
                Offline = Root;
                Label = Volume["label"].toString();
            }
            QString Tip = Root + ' ' + Volume["filesystem"].toString();
            if (Volume.contains("entries")) Tip += " · " + text::Count.arg(number(Volume["entries"].toInteger()));
            Tips << Tip + " · " + (State == "ready" ? tr("최신") : State == "offline" ? tr("연결 끊김") : tr("갱신 중"));
        }
        auto* Index = static_cast<BarButton*>(buttons_["index"]);
        Index->dot_ = Down ? T::Danger : Building.isEmpty() ? T::Ok : themeColorsFor(this).isDark() ? T::Warn : T::Shield;
        Index->setText(Down ? tr("색인 · 연결 안 됨") : !Building.isEmpty() ? tr("색인 · %1 갱신 중").arg(Building) : tr("색인 · 최신"));
        Index->setFixedWidth(Index->fontMetrics().horizontalAdvance(Index->text()) + 50);
        auto Tone = T::Accent;
        auto* Action = buttons_["notice"];
        QString Caption = text::Retry;
        int Width = 87;
        QStringList Pending;
        const auto BodyVolumes = Content["volumes"].toArray();
        const auto Peer = peerBanner();
        if (Many || !Peer.title_.isEmpty()) {
            Title = Peer.title_;
            Message = Peer.message_;
            Tone = T(Peer.tone_);
            Caption.clear();
        } else if (BodySearch && !Service && ServiceMode) {
            if (query_.trimmed().startsWith("content:",Qt::CaseInsensitive))
                Title = tr("서비스 모드에서는 내용 검색을 쓸 수 없습니다");
            Caption.clear();
        } else if (BodySearch && !Service && Content["state"] == "disabled") {
            Title = tr("내용 색인이 꺼져 있습니다");
            Caption = text::ContentSettings;
            Width = 98;
        } else if (BodySearch && Content["state"] == "building" && !Service &&
            (Failed || (StateNow == State::Results && scope_.isEmpty()))) {
            Title = Failed ? (scope_.isEmpty() ? tr("아직 검색할 수 있는 내용 색인이 없습니다") :
                tr("선택한 범위의 내용 색인이 아직 준비되지 않았습니다")) : tr("내용 색인이 준비된 볼륨만 검색했습니다");
            for (const auto& Item : BodyVolumes) {
                const auto V = Item.toObject();
                if (V["state"] != "ready" && !V["root"].toString().isEmpty() && scope_.isEmpty()) Pending << drive(V);
            }
            if (!Pending.empty()) Message = tr("검색에서 제외됨 · %1").arg(Pending.join(' '));
            if (Failed && scope_.isEmpty() && std::any_of(BodyVolumes.begin(),BodyVolumes.end(),
                [](const QJsonValue& V) { return V.toObject()["state"] == "ready"; })) {
                Title = tr("내용 검색 결과를 받지 못했습니다");
                Message = session_->Detail();
            }
            Tone = T::Warn;
        } else if (StateNow == State::Changed) {
            Title = text::Changed;
            Message = text::ChangedBody;
        } else if (!Service && !Building.isEmpty() && !input_.query_.content_) {
            Title = text::Building.arg(Building);
            Message = text::BuildingBody.arg(Building);
            Tone = T::Warn;
            Caption = text::Progress;
            Width = 70;
        } else if (!Service && !Offline.isEmpty() && !BodySearch) {
            Title = text::Offline.arg(Offline,Label);
            if (Label.isEmpty()) Title.replace(" ()가","가");
            Message = text::OfflineBody;
        } else if (Failed && !Service) {
            Title = session_->Detail().isEmpty() ? tr("HC 색인기의 검색 응답을 읽지 못했습니다. 검색을 다시 실행하세요.") : session_->Detail();
            Tone = T::Danger;
        } else if (!Service && input_.query_.content_) {
            Title = text::ContentTitle;
            Message = Content.contains("documents") ? text::ContentBody.arg(number(Content["documents"].toInteger())) :
                text::ContentBody.section(" · ",0,-2) + '.';
            Caption = text::ContentSettings;
            Width = 98;
        }
        Action->setVisible(!Caption.isEmpty());
        Action->setText(Caption);
        Action->setFixedWidth(Width);
        Action->setProperty("command", Caption == text::Retry ? "refresh" : "index");
        buttons_["notice2"]->hide();
        for (int I = 0; I < std::min<qsizetype>(Peer.actions_.size(),2); ++I) {
            auto* Button = buttons_[I ? "notice2" : "notice"];
            Button->setText(Peer.actions_[I].first);
            Button->setFixedWidth(Button->fontMetrics().horizontalAdvance(Button->text())+18);
            Button->setProperty("command",Peer.actions_[I].second);
            Button->show();
        }
        banner_->setProperty("tone",int(Tone));
        banner_->setProperty("title",Title);
        banner_->setProperty("message",Message);
        banner_->setAccessibleName(Title + ' ' + Message);
        banner_->setToolTip(Pending.empty() ? (Title + ' ' + Message).trimmed() : Title + " · " + Pending.join(' '));
        banner_->parentWidget()->setVisible(!Title.isEmpty());
        banner_->update();
        auto* Error = buttons_["start"]->parentWidget();
        Error->setVisible(Service);
        Error->update();
        buttons_["fallback"]->setVisible(session_->CanFallback());
        auto* Empty = body_->findChild<QWidget*>("empty");
        const bool NoHits = StateNow == State::Results && Cache.Complete() && !Cache.Total();
        Empty->setVisible(NoHits);
        Empty->parentWidget()->setVisible(Service || NoHits);
        results_->Sync(input_,Service,refine_->Stack().Steps().size());
        // 목록을 다시 만들며 선택이 다른 행 번호로 옮겨 갔을 수 있다.
        if (std::exchange(selected_,results_->Current()) != results_->Current()) updateBar();
        preview_->Select(selected(),input_.query_.content_ ? input_.query_.expression_ : QString{},Service,originOf(selected()));
        Empty->findChild<QToolButton*>("tryPath")->setEnabled(buttons_["path"]->isEnabled());
        Empty->findChild<QToolButton*>("tryContent")->setEnabled(buttons_["content"]->isEnabled());
        Empty->findChild<QToolButton*>("unfilter")->setEnabled(!chips_.empty());
        Empty->update();
        updatePeers();
        auto Engine = session_->Everything() ? Many ? tr("Everything · HC 색인기") : tr("Everything") : input_.query_.content_ ? tr("내용 검색") :
            input_.query_.Media() ? tr("HC 색인기 · 미디어 태그") : tr("HC 색인기");
        const auto Rows = results_->Selected();
        quint64 Bytes = 0;
        for (const auto I : Rows) Bytes += Cache.Rows().at(I).size_;
        const auto Selection = Rows.empty() ? tr("선택 없음") : tr("선택 %1개 · %2").arg(number(Rows.size()),ResultSize(Bytes));
        const auto Timing = !input_.query_.Valid() ? text::Invalid : Many ? timing_ : QString::number(session_->Elapsed()) + " ms";
        auto Left = Engine + " · " + Selection + (Timing.isEmpty() ? QString{} : " · " + Timing);
        if (Service) Left = StateNow == State::Retry ? tr("색인기에 연결할 수 없음 · 다시 연결 중") : tr("색인기에 연결할 수 없음");
        auto Expression = combined();
        for (const auto& Step : refine_->Stack().Steps()) Expression += " ‹"+Step+"›";
        status_->setProperty("expression",Expression.trimmed());
        status_->setProperty("serviceError",Service);
        status_->setProperty("left",Left);
        QStringList Peers;
        for (const auto& Mark : std::as_const(marks_)) {
            Peers << Mark.text_;
            Tips << Mark.text_ + (Mark.tip_.isEmpty() ? QString{} : "\n  " + Mark.tip_);
        }
        status_->setAccessibleName((Left + ' ' + Expression.trimmed() + ' ' + Peers.join(", ")).trimmed());
        status_->setToolTip(Tips.join('\n'));
        status_->update();
    }
}
