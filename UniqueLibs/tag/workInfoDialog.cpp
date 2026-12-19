#include "stdafx.h"
#include "workInfoDialog.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "tagTransformDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmstyle/StylePaint.h>
#include <QBoxLayout>
#include <QScrollArea>
#include <QMessageBox>
#include <QBuffer>
#include <QImageReader>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QSpinBox>
#include <QIntValidator>
#include <QRegularExpression>
#include <QFileInfo>
#include <QShortcut>
#include <QScrollBar>
#include "tagFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DialogWidgets.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkInfoDialog, "hc.tag.online.workInfoDialog")

namespace hc::tag
{
    using namespace online;
    using namespace fm::ui;
    namespace {
        class WorkCard final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            static int Height(const QFont& Font) { return qMax(76,2*(QFontMetrics(Font).height()+5)+12); }
            QSize sizeHint(const QStyleOptionViewItem& O,const QModelIndex&) const override { return {186,Height(O.font)}; }
            void paint(QPainter* Painter,const QStyleOptionViewItem& O,const QModelIndex& Index) const override
            {
                using fm::style::Token;
                const auto& Colors=fm::style::themeColorsFor(O.widget);
                const bool Selected=O.state.testFlag(QStyle::State_Selected);
                const auto R=O.rect.adjusted(2,2,-2,-2);
                Painter->save();
                Painter->setRenderHint(QPainter::Antialiasing);
                Painter->setPen(QPen(Colors[Selected ? Token::Accent : Token::Line],Selected ? 2 : 1));
                Painter->setBrush(Colors[Selected ? Token::AccentSoft : Token::Surface]);
                Painter->drawRoundedRect(R,7,7);
                const QRect Poster(R.topLeft()+QPoint(7,6),QSize(40,60));
                const auto Pixmap=Index.data(Qt::DecorationRole).value<QPixmap>();
                if (Pixmap.isNull()) {
                    Painter->fillRect(Poster,Colors[Token::Alt]);
                    Painter->setPen(Colors[Token::Fg3]);
                    Painter->drawText(Poster,Qt::AlignCenter,"—");
                } else Painter->drawPixmap(Poster,Pixmap);
                const auto Lines=Index.data().toString().split('\n');
                for (int I=0;I<2;++I) {
                    Painter->setFont(fm::style::pixelFont(O.font,I ? 12 : 13,I ? QFont::Normal : QFont::DemiBold));
                    Painter->setPen(Colors[I ? Token::Fg2 : Token::Fg]);
                    const int Line=qMax(22,O.fontMetrics.height()+5);
                    const QRect Text(R.left()+55,R.center().y()+(I-1)*Line+1,R.width()-62,Line-1);
                    Painter->drawText(Text,Qt::AlignLeft|Qt::AlignVCenter,
                        Painter->fontMetrics().elidedText(Lines.value(I),Qt::ElideRight,Text.width()));
                }
                Painter->restore();
            }
        };

        ChipButton* workChip(const QString& Text,bool Editable=false)
        {
            auto* Chip=new ChipButton(Text);
            Chip->setGlyph(glyph::None);
            Chip->setFilterStyle(true);
            Chip->setCheckable(Editable);
            Chip->setChecked(Editable);
            if (!Editable) {
                Chip->setFocusPolicy(Qt::NoFocus);
                Chip->setAttribute(Qt::WA_TransparentForMouseEvents);
            }
            return Chip;
        }
    }

    WorkInfoDialog::WorkInfoDialog(TagView* View,QWidget* Parent)
        : QWidget(Parent),view_(View),client_(LookupClient::Shared(settings::Paths().directory_))
    {
        BindScreenFont(this,12.5);
        targets_=new LookupTargets(this);
        auto* Root=new QVBoxLayout(targets_->content_);
        videos_=new QComboBox;
        videos_->setObjectName("tagWorkFiles");
        videos_->hide();
        Root->addWidget(videos_);
        connect(videos_,&QComboBox::activated,this,[this]{Bind();});
        connect(View->Model(),&QAbstractItemModel::modelAboutToBeReset,this,[this]{++generation_; row_=-1; path_.clear();});
        Root->setContentsMargins(8,6,8,6);
        Root->setSpacing(6);
        auto* Top=new QHBoxLayout;
        Top->setSpacing(5);
        Root->addLayout(Top);
        Top->addWidget(new Label(tr("추정"),Label::Meta));
        title_=workChip({},true);
        year_=workChip({},true);
        season_=workChip({},true);
        ignored_=workChip({});
        ignored_->setEnabled(false);
        for (auto* B : {title_,year_,season_}) {
            Top->addWidget(B);
            connect(B,&QAbstractButton::clicked,this,[this,B]{B->setChecked(true); editEstimate();});
        }
        Top->addWidget(ignored_);
        Top->addStretch();
        source_=new SegmentedControl;
        source_->setSegmentSize(SegmentedControl::Compact);
        source_->setAccessibleName(tr("출처"));
        lang_=new QComboBox;
        lang_->addItems({"ko-KR","en-US","ja-JP"});
        lang_->setCurrentIndex(qBound(0,LookupOptions()["language"].toInt(),2));
        lang_->setAccessibleName(tr("언어"));
        go_=new Button(tr("검색"));
        go_->setObjectName("tagWorkSearch");
        Top->addWidget(source_);
        Top->addWidget(lang_);
        Top->addWidget(go_);
        notice_=OfflineNotice(this,client_,Service::TVDB);
        Root->addWidget(notice_);
        candidates_=new QListWidget;
        candidates_->setObjectName("tagWorkResults");
        candidates_->setAccessibleName(tr("작품 제목"));
        candidates_->setItemDelegate(new WorkCard(candidates_));
        candidates_->setFlow(QListView::LeftToRight);
        candidates_->setFrameShape(QFrame::NoFrame);
        candidates_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        candidates_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        BindScreenFont(candidates_,13);
        const auto FitCards=[this] {
            candidates_->setFixedHeight(WorkCard::Height(candidates_->font())+2+candidates_->horizontalScrollBar()->sizeHint().height());
            candidates_->doItemsLayout();
        };
        FitCards();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,FitCards);
        Root->addWidget(candidates_);
        auto* Scroll=new QScrollArea;
        Scroll->setObjectName("tagWorkScroll");
        Scroll->setWidgetResizable(true);
        Scroll->setFrameShape(QFrame::NoFrame);
        body_=new QWidget;
        auto* Detail=new QHBoxLayout(body_);
        Detail->setContentsMargins(4,3,6,3);
        Detail->setSpacing(16);
        picture_=new Label({},Label::Meta);
        picture_->setObjectName("tagWorkPoster");
        picture_->setFixedSize(150,225);
        picture_->setWordWrap(true);
        picture_->setAlignment(Qt::AlignCenter);
        picture_->setTextFormat(Qt::PlainText);
        Detail->addWidget(picture_,0,Qt::AlignTop);
        auto* Layout=new QVBoxLayout;
        Layout->setSpacing(8);
        Detail->addLayout(Layout,1);
        auto* Head=new QHBoxLayout;
        heading_=new QLabel;
        heading_->setObjectName("tagWorkTitle");
        BindScreenFont(heading_,20,QFont::DemiBold);
        original_=new Label({},Label::Meta);
        for (auto* Text : {heading_,original_}) {
            Text->setTextFormat(Qt::PlainText);
            Text->setWordWrap(true);
            Head->addWidget(Text);
        }
        Head->addStretch();
        Layout->addLayout(Head);
        details_=new QGridLayout;
        details_->setHorizontalSpacing(16);
        details_->setVerticalSpacing(5);
        details_->setColumnStretch(1,1);
        Layout->addLayout(details_);
        auto* FieldRow=new QHBoxLayout;
        tags_=new QCheckBox;
        FieldRow->addWidget(tags_);
        auto* Expand=new Button(tr("필드 고르기…"));
        Expand->setRole(Button::Link);
        Expand->setCheckable(true);
        FieldRow->addWidget(Expand);
        FieldRow->addStretch();
        Layout->addLayout(FieldRow);
        options_=new QWidget;
        auto* Options=new QGridLayout(options_);
        Options->setContentsMargins(18,0,0,0);
        Layout->addWidget(options_);
        options_->hide();
        connect(Expand,&Button::toggled,options_,&QWidget::setVisible);
        int N=0;
        for (const QString Id : {"title","year","genre","comment","episode","ids","nfo","poster","rename"}) {
            auto* Box=new QCheckBox(Id=="episode" ? tr("프로그램 · 시즌 · 회차") :
                Id=="ids" ? tr("TMDB · IMDb ID") : Id=="comment" ? tr("개요") : Caption(Id));
            BindScreenFont(Box,12.5);
            Box->setChecked(N<5);
            fields_[Id]=Box;
            if (Id=="nfo") Box->setObjectName("tagWorkNfo");
            if (N<6) {
                Options->addWidget(Box,N/2,N%2);
                connect(Box,&QCheckBox::toggled,this,&WorkInfoDialog::updateFields);
            } else Layout->addWidget(Box);
            ++N;
        }
        tags_->setChecked(true);
        connect(tags_,&QCheckBox::toggled,options_,&QWidget::setEnabled);
        apply_=new Button(tr("미리보기 → 적용"));
        apply_->setObjectName("tagWorkApply");
        static_cast<Button*>(apply_)->setRole(Button::Primary);
        Layout->addWidget(apply_,0,Qt::AlignLeft);
        Layout->addStretch();
        Scroll->setWidget(body_);
        Root->addWidget(Scroll,1);
        auto* CreditRow=new QHBoxLayout;
        auto* Logo=new QLabel("TMDB");
        Logo->setObjectName("tagTmdbLogo");
        if (Rules(Service::TMDB).built_) Logo->setPixmap(QPixmap(":/tag/tmdb-logo").scaledToWidth(60,Qt::SmoothTransformation));
        CreditRow->addWidget(Logo);
        auto* CreditText=new Label(Credit(Service::TMDB),Label::Meta);
        CreditText->setWordWrap(true);
        CreditRow->addWidget(CreditText,1);
        Root->addLayout(CreditRow);
        status_=new Label({},Label::Meta);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        Root->addWidget(status_);
        connect(client_,&LookupClient::accountChanged,this,[this]{reset(); sources();});
        connect(go_,&QAbstractButton::clicked,this,[this] {
            const int Index=source_->currentIndex();
            if (Index>=0 && Index<services_.size()) search(services_[Index]);
        });
        for (const auto Key : {Qt::Key_Return,Qt::Key_Enter}) {
            auto* Enter=new QShortcut(Key,this);
            Enter->setContext(Qt::WidgetWithChildrenShortcut);
            connect(Enter,&QShortcut::activated,this,[this] {
                if (candidates_->hasFocus()) choose(candidates_->currentRow());
                else if (body_->isAncestorOf(QApplication::focusWidget())) {
                    if (auto* B=qobject_cast<QAbstractButton*>(QApplication::focusWidget())) B->click();
                } else go_->click();
            });
        }
        connect(candidates_,&QListWidget::currentRowChanged,this,&WorkInfoDialog::choose);
        connect(apply_,&QAbstractButton::clicked,this,&WorkInfoDialog::apply);
        connect(lang_,&QComboBox::currentIndexChanged,this,&WorkInfoDialog::reset);
        connect(source_,&SegmentedControl::currentIndexChanged,this,&WorkInfoDialog::reset);
        sources();
        reset();
    }

    void WorkInfoDialog::sources()
    {
        const auto Previous=services_.value(source_->currentIndex(),Service::TMDB);
        QStringList Names;
        services_.clear();
        for (auto Id : {Service::TMDB,Service::Plex,Service::TVDB,Service::KMDb})
            if (client_->Connected(Id) && (Id!=Service::Plex || LookupOptions()["plex"].toBool())) {
                services_.append(Id);
                Names.append(Id==Service::TVDB ? QString("TVDB") : Rules(Id).name_);
            }
        source_->setItems(Names);
        source_->setVisible(!Names.isEmpty());
        if (!Names.isEmpty()) source_->setCurrentIndex(qMax(0,int(services_.indexOf(Previous))));
        notice_->setVisible(Names.isEmpty() || client_->NeedsAppKey(Service::TVDB));
        updateEstimate();
    }

    void WorkInfoDialog::clearDetail()
    {
        item_={};
        apply_->setEnabled(false);
        body_->hide();
        picture_->clear();
        heading_->clear();
        credit_.clear();
        emit statusChanged();
        while (details_->count()) {
            auto* Entry=details_->takeAt(0);
            delete Entry->widget();
            delete Entry;
        }
    }

    void WorkInfoDialog::reset()
    {
        ++generation_;
        client_->CancelAll(this);
        bearer_.clear();
        candidates_->clear();
        results_.clear();
        clearDetail();
        status_->clear();
    }

    void WorkInfoDialog::updateEstimate()
    {
        const auto Title=what_.title_.isEmpty() ? tr("제목 입력…") : tr("제목 %1").arg(what_.title_);
        title_->setText(title_->fontMetrics().elidedText(Title,Qt::ElideRight,164));
        title_->setToolTip(Title);
        year_->setText(what_.year_);
        year_->setVisible(!what_.year_.isEmpty());
        season_->setText(tr("시즌 %1 · 회차 %2").arg(what_.season_).arg(what_.episode_));
        season_->setVisible(what_.episode_>0);
        ignored_->setText(tr("%1 무시").arg(what_.ignored_.join(" · ")));
        ignored_->setVisible(!what_.ignored_.isEmpty());
        go_->setEnabled(row_>=0 && !services_.isEmpty() && !what_.title_.isEmpty());
    }

    void WorkInfoDialog::editEstimate()
    {
        QDialog Dialog(this);
        Dialog.setWindowTitle(tr("작품 검색 조건"));
        auto* Form=new QFormLayout(&Dialog);
        auto* Title=new QLineEdit(what_.title_);
        auto* Year=new QLineEdit(what_.year_);
        Year->setValidator(new QIntValidator(1000,2999,Year));
        auto* Tv=new QCheckBox(tr("TV 시리즈"));
        Tv->setChecked(what_.episode_>0);
        auto* Season=new QSpinBox;
        auto* Episode=new QSpinBox;
        Season->setRange(0,99);
        Episode->setRange(1,999);
        Season->setValue(what_.season_);
        Episode->setValue(what_.episode_);
        Form->addRow(tr("작품 제목"),Title);
        Form->addRow(tr("연도"),Year);
        Form->addRow(Tv);
        Form->addRow(tr("시즌"),Season);
        Form->addRow(tr("회차"),Episode);
        auto Toggle=[=] {Form->setRowVisible(Season,Tv->isChecked()); Form->setRowVisible(Episode,Tv->isChecked());};
        Toggle();
        connect(Tv,&QCheckBox::toggled,&Dialog,Toggle);
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("확인"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
        Form->addRow(Buttons);
        connect(Buttons,&QDialogButtonBox::accepted,&Dialog,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Dialog,&QDialog::reject);
        const auto G=generation_;
        if (Dialog.exec()!=QDialog::Accepted || G!=generation_) return;
        reset();
        what_.title_=Title->text().simplified();
        what_.year_=Year->hasAcceptableInput() ? Year->text() : QString();
        what_.season_=Tv->isChecked() ? Season->value() : 0;
        what_.episode_=Tv->isChecked() ? Episode->value() : 0;
        updateEstimate();
    }

    void WorkInfoDialog::Bind()
    {
        if (!view_) return;
        const auto Rows=view_->Targets(Kind::Video);
        targets_->Bind(view_,Kind::Video,Rows);
        const auto Previous=videos_->currentData().toString();
        videos_->clear();
        for (int I : Rows) {
            const auto& R=view_->Model()->Row(I);
            videos_->addItem(R.name_,R.path_);
        }
        videos_->setVisible(Rows.size()>1);
        if (!Rows.isEmpty()) videos_->setCurrentIndex(qMax(0,videos_->findData(Previous)));
        const auto Row=Rows.value(videos_->currentIndex(),-1);
        const auto Path=Row>=0 ? view_->Model()->Row(Row).path_ : QString();
        if (Row==row_ && Path==path_) {
            const bool Plex=client_->Connected(Service::Plex) && LookupOptions()["plex"].toBool();
            if (Plex!=services_.contains(Service::Plex)) { reset(); sources(); }
            return;
        }
        reset();
        row_=Row;
        path_=Path;
        what_=Guess(Path);
        sources();
        if (Row<0) status_->setText(tr("영상 파일 한 개를 선택하세요."));
        else if (what_.personal_) status_->setText(tr("개인 영상 · 조회 안 함"));
        else if (what_.title_.isEmpty()) status_->setText(tr("제목을 추정할 수 없습니다."));
    }

    void WorkInfoDialog::request(Query Q,std::function<void(QByteArray)> Done)
    {
        Q.lang_=lang_->currentText();
        Q.days_=LookupOptions()["days"].toInt(30);
        if (Q.service_==Service::TVDB) Q.bearer_=bearer_;
        client_->Request(Q,this,[this,G=generation_,Id=Q.service_,Done=std::move(Done)](Reply R) {
            if (G!=generation_ || !view_ || !view_->Targets(Kind::Video).contains(row_) || view_->Model()->Row(row_).path_!=path_) return;
            if (!R.error_.isEmpty()) {
                if (Id==Service::Plex) return fallback();
                status_->setText(R.error_=="tag-online-reconnect" ? tr("온라인 서비스 설정에서 다시 연결하세요.") : tr("조회할 수 없습니다."));
                return;
            }
            Done(R.data_);
        });
    }
    void WorkInfoDialog::fallback()
    {
        client_->Suspend(Service::Plex);
        sources();
        const int Index=int(services_.indexOf(Service::TMDB));
        if (Index<0) { reset(); status_->setText(tr("Plex를 사용할 수 없습니다.")); return; }
        source_->setCurrentIndex(Index);
        search(Service::TMDB);
    }
    void WorkInfoDialog::search(Service Id)
    {
        if (row_<0 || what_.title_.isEmpty() || !client_->Connected(Id)) return;
        reset();
        status_->setText(tr("조회 중…"));
        const auto Lookup=[this,Id] {
            request({Id,SearchPath(Id,what_,lang_->currentText())},[this,Id](auto Data) {
                results_=Works(Id,Data);
                if (Id==Service::Plex && !QJsonDocument::fromJson(Data).object()["MediaContainer"].toObject()["SearchResults"].isArray())
                    return fallback();
                if (results_.isEmpty()) { status_->setText(tr("검색 결과가 없습니다.")); return; }
                std::stable_partition(results_.begin(),results_.end(),[this](const Work& W){return W.year_==what_.year_;});
                if (what_.episode_>0)
                    std::stable_partition(results_.begin(),results_.end(),[](const Work& W){return W.tv_;});
                for (const auto& A : results_) {
                    auto* Card=new QListWidgetItem(A.title_+"\n"+A.year_+(A.tv_ ? tr(" · TV 시리즈") : tr(" · 영화")),candidates_);
                    Card->setToolTip(A.title_+" · "+A.original_+" · "+A.year_);
                }
                candidates_->setCurrentRow(0);
            });
        };
        if (Id!=Service::TVDB) return Lookup();
        const auto Body=QJsonDocument(QJsonObject{{"apikey",QString::fromUtf8(client_->AppKey(Id))},{"pin",QString::fromUtf8(client_->Key(Id))}}).toJson();
        request({Id,"/v4/login",{},0,Body,false,true},[this,Lookup](auto Data) {
            bearer_=QJsonDocument::fromJson(Data).object()["data"].toObject()["token"].toString().toLatin1();
            if (!bearer_.isEmpty() && !bearer_.contains('\r') && !bearer_.contains('\n')) Lookup();
            else status_->setText(tr("다시 연결하세요."));
        });
    }
    void WorkInfoDialog::choose(int Row)
    {
        if (Row<0 || Row>=results_.size()) return;
        findChild<QScrollArea*>("tagWorkScroll")->verticalScrollBar()->setValue(0);
        ++generation_;
        client_->CancelAll(this);
        clearDetail();
        status_->setText(tr("조회 중…"));
        detail(results_[Row]);
        for (int I=0;I<results_.size();++I) thumbnail(I);
    }

    void WorkInfoDialog::thumbnail(int Row)
    {
        const auto& A=results_.at(Row);
        auto* Card=candidates_->item(Row);
        if (A.source_!=Service::TMDB || A.poster_.isEmpty() || Card->data(Qt::DecorationRole).isValid()) return;
        // Only small previews are fetched while browsing. Reject obsolete responses after a row change.
        client_->Request({A.source_,QString(A.poster_).replace("/original/","/w92/"),{},0,{},true},this,
            [this,G=generation_,Row](Reply R) {
                if (G!=generation_ || !R.error_.isEmpty()) return;
                QBuffer Buffer(&R.data_);
                Buffer.open(QIODevice::ReadOnly);
                QImageReader Reader(&Buffer);
                if (!Reader.size().isValid() || qint64(Reader.size().width())*Reader.size().height()>16000000) return;
                Reader.setScaledSize({80,120});
                const auto Image=Reader.read();
                if (!Image.isNull()) candidates_->item(Row)->setData(Qt::DecorationRole,QPixmap::fromImage(Image));
            });
    }

    void WorkInfoDialog::detail(Work Item)
    {
        const auto Path=DetailPath(Item,what_,lang_->currentText());
        if (Path.isEmpty()) return render(Item);
        request({Item.source_,Path},[this,Item](auto Data) {
            const auto List=Works(Item.source_,Data);
            if (List.isEmpty() && Item.source_==Service::Plex) return fallback();
            for (auto A : List) {
                if (Item.tv_ && what_.episode_>0) {
                    if (A.season_!=what_.season_) continue;
                    if (A.source_==Service::Plex && !A.episode_ && A.id_!=Item.id_ && Item.show_.isEmpty()) {
                        A.show_=Item.title_;
                        return detail(A);
                    }
                    if (A.episode_!=what_.episode_) continue;
                    A.show_=Item.show_.isEmpty() ? Item.title_ : Item.show_;
                } else if (A.id_!=Item.id_) continue;
                if (A.poster_.isEmpty()) A.poster_=Item.poster_;
                if (A.source_!=Service::Plex) return render(A);
                const auto Endpoint="https://metadata.provider.plex.tv/library/metadata/"+QString::fromLatin1(Encoded(A.id_))+"/userState";
                request({Service::Plex,Endpoint},[this,A](auto Bytes) mutable {
                    A.state_=WatchState(Bytes);
                    if (A.tmdb_.isEmpty() || !client_->Connected(Service::TMDB) || A.episode_>0) return render(A);
                    auto Target=A;
                    Target.source_=Service::TMDB;
                    Target.id_=A.tmdb_;
                    request({Service::TMDB,DetailPath(Target,what_,lang_->currentText())},[this,A](auto Json) {
                        for (auto Extra : Works(Service::TMDB,Json)) if (Extra.id_==A.tmdb_) {
                            Extra.state_=A.state_;
                            return render(Extra);
                        }
                        render(A);
                    });
                });
                return;
            }
            status_->setText(tr("작품 또는 회차 정보가 없습니다."));
        });
    }

    void WorkInfoDialog::render(Work A)
    {
        item_=A;
        const auto Source=Rules(A.source_).name_;
        heading_->setText(A.title_);
        original_->setText(QStringList{A.original_,A.year_}.filter(QRegularExpression(".")).join(" · "));
        int Row=0;
        auto* Chips=new QWidget;
        auto* Line=new QHBoxLayout(Chips);
        Line->setContentsMargins(0,0,0,0);
        Line->setSpacing(5);
        auto AddChip=[Line](const QString& Text) {
            if (!Text.isEmpty()) Line->addWidget(workChip(Text));
        };
        AddChip(A.genre_);
        if (A.minutes_) AddChip(tr("%1분").arg(A.minutes_));
        AddChip(A.certificate_);
        if (A.rating_) AddChip(tr("평점 %1 / 10").arg(A.rating_,0,'f',1));
        if (services_.value(source_->currentIndex())==Service::Plex && LookupOptions()["plex"].toBool() && !A.state_.isEmpty())
            AddChip("Plex · "+A.state_);
        Line->addStretch();
        details_->addWidget(Chips,Row++,0,1,2);
        auto Text=[this](const QString& Value) {
            auto* L=new QLabel(Value);
            L->setTextFormat(Qt::PlainText);
            BindScreenFont(L,13);
            L->setWordWrap(true);
            return L;
        };
        if (!A.plot_.isEmpty()) {
            auto* Plot=Text(A.plot_);
            Plot->setObjectName("tagWorkInfo");
            Plot->setContentsMargins(0,5,0,6);
            details_->addWidget(Plot,Row++,0,1,2);
        }
        auto Add=[&](const QString& Name,const QString& Value) {
            if (Value.isEmpty()) return;
            auto* Key=new Label(Name,Label::Meta);
            details_->addWidget(Key,Row,0,Qt::AlignTop);
            details_->addWidget(Text(Value),Row++,1);
        };
        if (A.episode_) Add(tr("프로그램"),QString("%1 S%2E%3").arg(A.show_).arg(A.season_).arg(A.episode_));
        Add(tr("감독"),A.director_);
        Add(tr("출연"),A.cast_);
        Add(tr("원제 · 국가"),QStringList{A.original_,A.country_}.filter(QRegularExpression(".")).join(" · "));
        Add(Source+" ID",Source.toLower()+":"+A.id_+(A.imdb_.isEmpty() ? QString() : " · imdb:"+A.imdb_));
        picture_->setText(A.original_.isEmpty() ? A.title_ : A.original_);
        status_->clear();
        credit_=tr("출처 · %1 · 캐시 %2일").arg(Source).arg(A.source_==Service::Plex ? 0 : LookupOptions()["days"].toInt(30));
        emit statusChanged();
        const auto Enable=[this](const QString& Id,bool On) {
            fields_[Id]->setVisible(On);
            fields_[Id]->setEnabled(On);
        };
        Enable("episode",A.episode_>0);
        Enable("ids",!A.tmdb_.isEmpty() || !A.imdb_.isEmpty());
        Enable("poster",!A.poster_.isEmpty() && A.source_!=Service::Plex);
        Enable("nfo",A.source_!=Service::Plex);
        fields_["nfo"]->setText(tr("%1 (Kodi · Jellyfin 형식)").arg(NfoName(A,path_)));
        fields_["poster"]->setText(A.fanart_.isEmpty() ? "poster.jpg" : "poster.jpg · fanart.jpg");
        const auto Name=A.episode_ ? QString("%1 S%2E%3 %4").arg(A.show_).arg(A.season_).arg(A.episode_).arg(A.title_) :
            A.title_+(A.year_.isEmpty() ? QString() : " ("+A.year_+")");
        fields_["rename"]->setText(tr("이름: %1.%2").arg(Name,QFileInfo(path_).suffix()));
        updateFields();
        body_->show();
        apply_->setEnabled(true);
        if (A.source_==Service::TMDB && !A.poster_.isEmpty()) {
            request({A.source_,QString(A.poster_).replace("/original/","/w185/"),{},0,{},true},[this](auto Bytes) {
                QBuffer Buffer(&Bytes);
                Buffer.open(QIODevice::ReadOnly);
                QImageReader Reader(&Buffer);
                if (!Reader.size().isValid() || qint64(Reader.size().width())*Reader.size().height()>16000000) return;
                const auto Size=picture_->size()*picture_->devicePixelRatioF();
                Reader.setScaledSize(Reader.size().scaled(Size,Qt::KeepAspectRatioByExpanding));
                const auto Image=Reader.read();
                if (Image.isNull()) return;
                auto Pixmap=QPixmap::fromImage(Image.copy(QRect((Image.width()-Size.width())/2,(Image.height()-Size.height())/2,Size.width(),Size.height())));
                Pixmap.setDevicePixelRatio(picture_->devicePixelRatioF());
                picture_->setPixmap(Pixmap);
            });
        }
    }

    void WorkInfoDialog::updateFields()
    {
        QStringList Names;
        for (const QString Key : {"title","year","genre","comment","episode","ids"}) {
            const auto* B=fields_[Key];
            if (B->isChecked() && !B->isHidden()) Names.append(Key=="episode" ? tr("회차") : Key=="ids" ? QString("ID") : B->text());
        }
        tags_->setText(tr("%1 태그에 %2").arg(QFileInfo(path_).suffix().toUpper(),Names.isEmpty() ? tr("필드 선택") : Names.join("·")));
    }

    void WorkInfoDialog::apply()
    {
        if (!view_ || row_<0 || !view_->Targets(Kind::Video).contains(row_) || path_!=view_->Model()->Row(row_).path_) return;
        QSet<QString> Fields;
        for (auto It=fields_.cbegin();It!=fields_.cend();++It)
            if (It.value()->isEnabled() && It.value()->isChecked()) Fields.insert(It.key());
        const auto Values=WorkFields(item_,Fields);
        const auto G=generation_;
        if (!Values.isEmpty() && !PreviewLookup(view_,{{row_,Values}})) return;
        if (G!=generation_) return;
        const bool Nfo=Fields.contains("nfo"),Poster=Fields.contains("poster"),Rename=Fields.contains("rename");
        const auto Finish=[this,Rename,Nfo,Poster](bool Ok) {
            status_->setText(!Ok ? tr("내보내기 실패 · 기존 파일과 권한을 확인하세요.") :
                Nfo || Poster ? tr("내보냈습니다.") : tr("변경 대기 목록을 확인하세요."));
            if (Rename && Ok) TagTransformDialog::Run(view_,1);
        };
        if (!Nfo && !Poster) return Finish(true);
        QStringList Names;
        if (Nfo) Names.append(NfoName(item_,path_));
        if (Poster) Names.append("poster.jpg");
        if (Poster && !item_.fanart_.isEmpty()) Names.append("fanart.jpg");
        if (hc::ui::MessageDialog::question(this,tr("내보내기"),tr("영상 폴더에 %1을 저장할까요? 기존 파일은 유지합니다.").arg(Names.join(", ")))!=QMessageBox::Yes || G!=generation_) return;
        if (Nfo && !Export(item_,path_,false)) return Finish(false);
        if (!Poster) return Finish(true);
        request({item_.source_,item_.poster_,{},0,{},true},[this,Finish](auto Data) {
            if (!Export(item_,path_,true,Data)) return Finish(false);
            if (item_.fanart_.isEmpty()) return Finish(true);
            request({item_.source_,item_.fanart_,{},0,{},true},[this,Finish](auto Image) {
                Finish(Export(item_,path_,true,Image,true));
            });
        });
    }
}
