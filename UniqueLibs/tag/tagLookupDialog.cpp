#include "stdafx.h"
#include "tagLookupDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommander/UIs/dlgOpts.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/Label.h>
#include <fmstyle/StylePaint.h>
#include "tagFont.hpp"
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/fileIconService.hpp"
#include <QJsonArray>
#include <QPromise>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QProgressBar>
#include <QCryptographicHash>
#include <QImageReader>
#include <QBuffer>
#include <QScrollArea>
#include <QButtonGroup>
#include <QBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagLookupDialog, "hc.tag.online.tagLookupDialog")

namespace hc::tag
{
    using namespace online;
    using namespace fm::ui;
    QJsonObject LookupOptions()
    {
        return settings::AppSettings().Read(settings::Section::General).toObject()["tags"].toObject()["online"].toObject();
    }

    QWidget* OfflineNotice(QWidget* Owner,LookupClient* Client,Service Id)
    {
        auto* Box=new QWidget(Owner);
        auto* Layout=new QHBoxLayout(Box);
        Layout->setContentsMargins(0,0,0,0);
        auto* Message=new Label({},Label::Meta);
        Layout->addWidget(Message);
        auto* Open=new Button;
        Open->setObjectName("tagOpenOnlineSettings");
        const auto Update=[Client,Id,Message,Open] {
            const bool Missing=Client->NeedsAppKey(Id);
            Message->setText(Missing ? Rules(Id).name_+" "+(Client->AppKeyRejected(Id) ?
                QObject::tr("앱 키 거부됨") : QObject::tr("앱 키가 필요합니다")) :
                Client->Available(Id) ? QObject::tr("온라인 서비스 설정에서 연결하세요.") : QObject::tr("이 빌드에서 사용할 수 없음"));
            Open->setText(Missing ? QObject::tr("설정 열기") : QObject::tr("온라인 서비스 설정"));
        };
        Update();
        QObject::connect(Client,&LookupClient::accountChanged,Box,Update);
        Open->setRole(Button::Link);
        Layout->addWidget(Open);
        Layout->addStretch();
        QObject::connect(Open,&Button::clicked,Owner,[Owner] {
            QMainOpts Options(Owner->window());
            Options.ShowTagServices();
            Options.exec();
        });
        return Box;
    }

    bool PreviewLookup(TagView* Owner,const QMap<int,FieldMap>& Updates,const QByteArray& Art)
    {
        if (!Owner || Updates.isEmpty()) return false;
        QDialog Dialog(Owner);
        Dialog.setWindowTitle(QObject::tr("변경 미리보기"));
        Dialog.setObjectName("tagLookupPreview");
        Dialog.setFont(fm::style::pixelFont(Owner->font(),12.5));
        Dialog.resize(740,430);
        auto* Layout=new QVBoxLayout(&Dialog);
        auto* Table=new QTableWidget(0,3);
        Table->setHorizontalHeaderLabels({QObject::tr("필드"),QObject::tr("원래 값"),QObject::tr("새 값")});
        Table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        Layout->addWidget(Table);
        const auto Rows=Owner->Selected();
        auto* Model=Owner->Model();
        for (auto Row=Updates.cbegin();Row!=Updates.cend();++Row) {
            const auto& R=Model->Row(Row.key());
            if (!Rows.contains(Row.key()) || !R.detailed_ || R.original_.truncated_ || R.original_.state_!=meta::ReadState::Hit) return false;
            for (auto It=Row->cbegin();It!=Row->cend();++It) {
                if (!Supports(R.path_,It.key()) || !ValidValues(It.key(),It.value()) || (It.key()=="tag.artwork" && !R.artworkLoaded_)) return false;
                if (It.value()==R.Value(It.key())) continue;
                const int N=Table->rowCount();
                Table->insertRow(N);
                int C=0;
                for (const auto& Text : {Caption(It.key())+" · "+R.name_,FieldText(It.key(),R.Value(It.key())),FieldText(It.key(),It.value())})
                    Table->setItem(N,C++,new QTableWidgetItem(Text));
            }
        }
        if (!Table->rowCount()) return false;
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Apply|QDialogButtonBox::Cancel);
        Layout->addWidget(Buttons);
        QObject::connect(Buttons->button(QDialogButtonBox::Apply),&QPushButton::clicked,&Dialog,&QDialog::accept);
        QObject::connect(Buttons,&QDialogButtonBox::rejected,&Dialog,&QDialog::reject);
        if (Dialog.exec()!=QDialog::Accepted || Owner->Selected()!=Rows) return false;
        for (auto Row=Updates.cbegin();Row!=Updates.cend();++Row) {
            if (!Art.isEmpty() && Row->contains("tag.artwork"))
                Model->Row(Row.key()).images_.insert(QCryptographicHash::hash(Art,QCryptographicHash::Sha256),Art);
            if (!Model->Apply({Row.key()},Row.value())) return false;
        }
        Owner->RefreshForm();
        return true;
    }

    LookupTargets::LookupTargets(QWidget* Parent) : QWidget(Parent)
    {
        auto* Root=new QVBoxLayout(Parent);
        Root->setContentsMargins(0,0,0,0);
        Root->addWidget(this);
        auto* Header=new QVBoxLayout(this);
        Header->setContentsMargins(8,4,8,0);
        summary_=new Label({},Label::Summary);
        summary_->setObjectName("tagTargetSummary");
        summary_->setWordWrap(true);
        summary_->setTextFormat(Qt::RichText);
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,&LookupTargets::updateText);
        Header->addWidget(summary_);
        auto* Chip=new ChipButton(QString{});
        chip_=Chip;
        Chip->setObjectName("tagExcluded");
        Chip->setProperty("fm.warning",true);
        Chip->setGlyph(glyph::None);
        Chip->setFilterStyle(true);
        Chip->setFocusPolicy(Qt::NoFocus);
        Chip->setMaximumWidth(350);
        Header->addWidget(Chip,0,Qt::AlignLeft);
        Chip->hide();
        hide();
        empty_=new Label({},Label::Summary);
        empty_->setObjectName("tagLookupEmpty");
        empty_->setAlignment(Qt::AlignCenter);
        empty_->setWordWrap(true);
        empty_->setTextFormat(Qt::RichText);
        Root->addWidget(empty_,1);
        empty_->hide();
        content_=new QWidget(Parent);
        Root->addWidget(content_,1);
    }

    void LookupTargets::updateText()
    {
        using fm::style::Token;
        const auto& Colors=fm::style::themeColorsFor(this);
        const auto Strong=[&](const QString& Text) {
            return QStringLiteral("<b style='color:%1'>%2</b>").arg(Colors[Token::Fg].name(),Text.toHtmlEscaped());
        };
        const auto Warn=QStringLiteral("<span style='color:%1'>%2</span>").arg(Colors[Token::Warn].name(),warning_.toHtmlEscaped());
        summary_->setText(title_.toHtmlEscaped()+Strong(count_)+Warn);
        empty_->setText(Strong(emptyTitle_)+(reason_.isEmpty() ? QString() : "<br>"+reason_.toHtmlEscaped()));
    }

    void LookupTargets::Bind(TagView* View,Kind Type,const QList<int>& Rows,bool Lyrics)
    {
        const bool Video=Type==Kind::Video;
        const auto All=View->Selected();
        const QSet<int> Keep(Rows.begin(),Rows.end());
        QStringList Names,Types;
        QHash<QString,int> Counts;
        for (int I : All) if (!Keep.contains(I)) {
            const auto& R=View->Model()->Row(I);
            Names.append(R.name_);
            auto Label=R.missing_ ? tr("원본 없음") : R.Directory() ? tr("폴더") : R.extension_.toUpper();
            if (Label.isEmpty()) Label=tr("기타");
            if (!Counts[Label]++) Types.append(Label);
        }
        setVisible(!Rows.isEmpty() && (!Lyrics || !Names.isEmpty()));
        content_->setVisible(!Rows.isEmpty());
        empty_->setVisible(Rows.isEmpty());
        if (Rows.isEmpty()) {
            for (auto& Name : Types) Name+=" "+QString::number(Counts.value(Name));
            auto Text=Lyrics ? tr("가사를 찾을 오디오 파일이 없습니다") : Video ? tr("작품 정보를 조회할 동영상 파일이 없습니다") : tr("매칭할 오디오 파일이 없습니다");
            if (!Names.isEmpty()) {
                if (Counts.contains(tr("원본 없음"))) Text+=tr("\n%1개 제외").arg(Names.size());
                else Text+=(Video ? tr("\n선택 %1개가 모두 동영상이 아닙니다") : tr("\n선택 %1개가 모두 오디오가 아닙니다")).arg(Names.size());
                Text+=" ("+Types.join(" · ")+")";
            }
            emptyTitle_=Text.section('\n',0,0);
            reason_=Text.section('\n',1);
            updateText();
            return;
        }
        auto Text=Lyrics ? tr("가사 · %1곡 선택").arg(Rows.size()) : Video ? tr("작품 정보 · 동영상 %1개 선택").arg(Rows.size()) :
            View->Marked() ? tr("앨범 검색 · %1곡 선택").arg(Rows.size()) : tr("앨범 검색 · 커서 행 1곡");
        const auto Split=Text.indexOf(" · ");
        title_=Split<0 ? QString() : Text.left(Split+3);
        count_=Text.mid(title_.size());
        warning_.clear();
        chip_->setVisible(!Names.isEmpty());
        if (!Names.isEmpty()) {
            warning_=(Counts.contains(tr("원본 없음")) ? tr(" · %1개 제외") :
                Video ? tr(" · 동영상이 아닌 %1개 제외") : tr(" · 오디오가 아닌 %1개 제외")).arg(Names.size());
            const auto Suffix=Names.size()>1 ? tr(" 외 %1개").arg(Names.size()-1) : QString();
            chip_->setText(tr("제외 · ")+chip_->fontMetrics().elidedText(Names.first(),Qt::ElideMiddle,200)+Suffix);
            chip_->setToolTip(Names.join('\n'));
        }
        updateText();
    }

    TagLookupDialog::TagLookupDialog(TagView* View,QWidget* Parent)
        : QWidget(Parent),view_(View),client_(LookupClient::Shared(settings::Paths().directory_))
    {
        setObjectName("tagMatch");
        connect(View->Model(),&QAbstractItemModel::modelAboutToBeReset,this,[this]{local_.clear(); ++generation_; stop_.request_stop();});
        BindScreenFont(this,12.5);
        targets_=new LookupTargets(this);
        auto* Layout=new QVBoxLayout(targets_->content_);
        auto* Search=new QHBoxLayout;
        query_=new QLineEdit;
        query_->setAccessibleName(tr("앨범 검색어"));
        auto* Go=new Button(tr("검색"));
        Go->setObjectName("tagLookupSearch");
        Search->addWidget(query_,1);
        Search->addWidget(Go);
        Search->setSpacing(6);
        bool Any=false;
        for (auto Id : {Service::MusicBrainz,Service::AcoustID,Service::Discogs}) {
            auto* Chip=new ChipButton(Rules(Id).name_);
            Chip->setGlyph(glyph::None);
            Chip->setFilterStyle(true);
            BindScreenFont(Chip,12);
            Chip->setCheckable(true);
            Chip->setEnabled(client_->Connected(Id));
            Chip->setChecked(client_->Connected(Id) && Id!=Service::AcoustID);
            Any|=Chip->isEnabled();
            Chip->setToolTip(Id==Service::AcoustID ? tr("2027-01-01부터 사용자 키가 필요합니다.") :
                Status(Id,client_->Available(Id),client_->Connected(Id)));
            Search->addWidget(Chip);
            sources_[Id]=Chip;
        }
        Layout->addLayout(Search);
        Go->setEnabled(Any);
        auto* Notice=OfflineNotice(this,client_,Service::AcoustID);
        Notice->setVisible(!Any || client_->NeedsAppKey(Service::AcoustID));
        Layout->addWidget(Notice);
        connect(client_,&LookupClient::accountChanged,this,[this,Notice,Go] {
            bool Ready=false;
            for (auto It=sources_.begin();It!=sources_.end();++It) {
                const bool On=client_->Connected(It.key());
                It.value()->setEnabled(On);
                It.value()->setChecked(On && It.key()!=Service::AcoustID);
                Ready|=On;
            }
            Go->setEnabled(Ready);
            Notice->setVisible(!Ready || client_->NeedsAppKey(Service::AcoustID));
            local_.clear();
            Bind();
        });
        albums_=new QTableWidget(0,4);
        albums_->setObjectName("tagCandidates");
        albums_->setAccessibleName(tr("후보"));
        albums_->setHorizontalHeaderLabels({tr("일치율"),tr("후보"),tr("발매 · 곡 수"),tr("출처")});
        tracks_=new QTableWidget(0,6);
        tracks_->setObjectName("tagTracks");
        tracks_->setAccessibleName(tr("후보 트랙"));
        tracks_->setHorizontalHeaderLabels({"#",tr("후보 트랙"),tr("길이"),tr("로컬 파일"),tr("길이"),tr("근거")});
        for (auto* T : {albums_,tracks_}) {
            T->setEditTriggers(QAbstractItemView::NoEditTriggers);
            T->setSelectionBehavior(QAbstractItemView::SelectRows);
            T->setSelectionMode(QAbstractItemView::SingleSelection);
            T->verticalHeader()->hide();
            T->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
            if (T==albums_) T->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);
            else {
                T->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);
                T->horizontalHeader()->setSectionResizeMode(3,QHeaderView::Stretch);
                T->verticalHeader()->setMinimumSectionSize(22);
                T->setIconSize({16,16});
                T->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
                T->setWordWrap(false);
            }
            BindScreenFont(T,13);
        }
        albums_->verticalHeader()->setMinimumSectionSize(24);
        const auto ResizeRows=[this] {
            tracks_->verticalHeader()->setDefaultSectionSize(qMax(26,tracks_->fontMetrics().height()+9));
            albums_->verticalHeader()->setDefaultSectionSize(qMax(30,albums_->fontMetrics().height()+13));
            albums_->setMaximumHeight(4*albums_->verticalHeader()->defaultSectionSize()+4);
            for (int Row=0;Row<albums_->rowCount();++Row) {
                if (auto* Source=albums_->item(Row,3)) Source->setFont(fm::style::pixelFont(font(),11.5));
                const auto Score=fm::style::withTabularNumbers(fm::style::pixelFont(font(),13,QFont::DemiBold));
                if (auto* Item=albums_->item(Row,0)) Item->setFont(Score);
                if (auto* Meter=albums_->cellWidget(Row,0)) Meter->setFont(Score);
            }
        };
        ResizeRows();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,ResizeRows);
        Layout->addWidget(albums_);
        auto* Bottom=new QHBoxLayout;
        auto* Left=new QVBoxLayout;
        Left->addWidget(tracks_,1);
        unmatched_=new Label({},Label::Meta);
        unmatched_->setObjectName("tagUnmatched");
        unmatched_->setTextFormat(Qt::PlainText);
        unmatched_->setWordWrap(true);
        unmatched_->hide();
        Left->addWidget(unmatched_);
        Bottom->addLayout(Left,1);
        progress_=new Label({},Label::Meta,View);
        progress_->hide();
        View->layout()->addWidget(progress_);
        connect(this,&QObject::destroyed,progress_,&QObject::deleteLater);
        auto* Right=new QWidget;
        auto* Fields=new QVBoxLayout(Right);
        Fields->addWidget(new Label(tr("아트워크 후보"),Label::Meta));
        caption_=new Label({},Label::Meta);
        caption_->setWordWrap(true);
        auto* Images=new QHBoxLayout;
        auto* Group=new QButtonGroup(this);
        for (int I=0;I<3;++I) {
            auto* B=new Button;
            B->setFixedSize(60,60);
            B->setIconSize({54,54});
            B->setCheckable(true);
            B->setEnabled(false);
            B->hide();
            connect(B,&Button::toggled,this,[this,B](bool On) {
                if (On) caption_->setText(B->property("caption").toString());
            });
            B->setAccessibleName(tr("표지 후보 %1").arg(I+1));
            Images->addWidget(B);
            Group->addButton(B);
            covers_.append(B);
        }
        Images->addStretch();
        Fields->addLayout(Images);
        Fields->addWidget(caption_);
        Fields->addWidget(new Label(tr("적용할 필드"),Label::Meta));
        const QStringList Names{tr("제목"),tr("아티스트"),tr("앨범"),tr("트랙 · 디스크"),tr("연도 · 발매일"),tr("아트워크"),tr("장르 (MB 태그)"),tr("MusicBrainz ID")};
        int Index=0;
        for (const auto* Key : {"title","artist","album","track","date","artwork","genre","mb"}) {
            auto* Check=new QCheckBox(Names[Index++]);
            BindScreenFont(Check,12.5);
            Check->setChecked(Index<=6);
            Fields->addWidget(Check);
            fields_[Key]=Check;
        }
        auto* Apply=new Button(tr("변경 미리보기 → 적용"));
        Apply->setObjectName("tagLookupApply");
        Apply->setRole(Button::Primary);
        Apply->setEnabled(false);
        connect(tracks_->model(),&QAbstractItemModel::rowsRemoved,Apply,[Apply]{Apply->setEnabled(false);});
        Fields->addWidget(Apply);
        Fields->addStretch();
        auto* Scroll=new QScrollArea;
        Scroll->setWidgetResizable(true);
        Scroll->setObjectName("tagFieldsScroll");
        Scroll->setWidget(Right);
        Scroll->setFixedWidth(214);
        Scroll->setFrameShape(QFrame::NoFrame);
        Bottom->addWidget(Scroll);
        Layout->addLayout(Bottom,1);
        status_=new Label({},Label::Meta);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        Layout->addWidget(status_);
        connect(Go,&Button::clicked,this,&TagLookupDialog::search);
        connect(query_,&QLineEdit::returnPressed,Go,&Button::click);
        connect(Apply,&Button::clicked,this,&TagLookupDialog::adopt);
        connect(albums_,&QTableWidget::currentCellChanged,this,[this](int Row){choose(Row);});
    }

    TagLookupDialog::~TagLookupDialog() { stop_.request_stop(); }

    void TagLookupDialog::limits(Service Id)
    {
        const auto& P=Rules(Id);
        const auto Rate=P.interval_==1000 ? tr("1초 1회 제한") : tr("%1ms 간격").arg(P.interval_);
        limits_=tr("%1 %2 · 결과 %3일 캐시").arg(P.name_,Rate).arg(LookupOptions()["days"].toInt(30));
        emit statusChanged();
    }

    void TagLookupDialog::Bind()
    {
        if (!view_) return;
        const auto Rows=view_->Targets(Kind::Audio);
        targets_->Bind(view_,Kind::Audio,Rows);
        QStringList Paths;
        for (int I : Rows) Paths.append(view_->Model()->Row(I).path_);
        if (Rows==rows_ && Paths==paths_ && !local_.isEmpty()) return;
        paths_=Paths;
        stop_.request_stop();
        ++generation_;
        if (progress_) progress_->hide();
        limits_.clear();
        emit statusChanged();
        query_->clear();
        status_->clear();
        client_->CancelAll(this);
        rows_=Rows;
        results_.clear();
        albums_->setRowCount(0);
        choose(-1);
        tracks_->setRowCount(0);
        matches_.clear();
        local_.clear();
        for (int I : rows_) {
            const auto& R=view_->Model()->Row(I);
            if (!R.detailed_ || R.kind_!=Kind::Audio) { local_.clear(); return; }
            const auto Get=[&](const QString& Id) { return Strings(R.Value("tag."+Id)).value(0); };
            local_.append({Get("title"),Get("artist"),Get("album"),Get("year"),Get("raw.vorbis.BARCODE"),
                Get("raw.vorbis.CATALOGNUMBER"),Get("mb.trackId"),Get("disc").toInt(),Get("track").toInt(),Get("duration").toInt()});
        }
        if (!local_.isEmpty()) {
            const auto& F=local_.first();
            query_->setText(F.album_.isEmpty() ? F.title_ : QString("artist:\"%1\" release:\"%2\" tracks:%3").arg(F.artist_,F.album_).arg(rows_.size()));
            status_->clear();
            if (client_->Connected(Service::MusicBrainz)) limits(Service::MusicBrainz);
            else if (client_->Connected(Service::Discogs)) limits(Service::Discogs);
        }
    }
    void TagLookupDialog::request(Query Input,std::function<void(QByteArray)> Done)
    {
        const auto Options=LookupOptions();
        Input.lang_=QStringList{"ko-KR","en-US","ja-JP"}.value(Options["language"].toInt(),"ko-KR");
        Input.days_=Options["days"].toInt(30);
        client_->Request(Input,this,[this,G=generation_,Done=std::move(Done)](Reply R) {
            if (!view_ || generation_!=G || view_->Targets(Kind::Audio)!=rows_) return;
            if (!R.error_.isEmpty()) {
                status_->setText(R.error_=="tag-online-reconnect" ? tr("온라인 서비스 설정에서 다시 연결하세요.") : tr("조회할 수 없습니다."));
                return;
            }
            Done(R.data_);
        });
    }

    void TagLookupDialog::search()
    {
        if (!view_ || local_.isEmpty()) return;
        ++generation_;
        ++selected_;
        stop_.request_stop();
        stop_=std::stop_source{};
        if (progress_) progress_->hide();
        client_->CancelAll(this);
        results_.clear();
        albums_->setRowCount(0);
        choose(-1);
        matches_.clear();
        tracks_->setRowCount(0);
        status_->setText(tr("조회 중…"));
        const auto Search=QString::fromLatin1(Encoded(query_->text()));
        if (!Search.isEmpty() && sources_[Service::MusicBrainz]->isChecked())
            request({Service::MusicBrainz,"/ws/2/release/?fmt=json&limit=12&query="+Search},[this](auto Data){append(MusicBrainz(Data));});
        if (!Search.isEmpty() && sources_[Service::Discogs]->isChecked())
            request({Service::Discogs,"/database/search?type=release&per_page=12&q="+Search},[this](auto Data){append(Discogs(Data));});
        if (sources_[Service::AcoustID]->isChecked()) {
            limits(Service::AcoustID);
            fingerprint(generation_);
        }
    }

    void TagLookupDialog::fingerprint(int Generation)
    {
        if (!client_->Connected(Service::AcoustID)) {
            status_->setText(tr("AcoustID 앱 키와 사용자 키가 필요합니다."));
            return;
        }
        QStringList Paths;
        for (int Row : rows_) Paths.append(view_->Model()->Row(Row).path_);
        auto* Watch=new QFutureWatcher<QList<FingerprintResult>>(this);
        const auto Progress=[this,Generation](int Count) {
            if (Generation!=generation_ || !progress_) return;
            progress_->setText(tr("AcoustID 지문: %1개 중 %2개 계산").arg(rows_.size()).arg(Count));
            progress_->show();
        };
        Progress(0);
        connect(Watch,&QFutureWatcherBase::progressValueChanged,this,Progress);
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Generation] {
            Watch->deleteLater();
            if (Generation!=generation_ || !view_) return;
            if (progress_) progress_->hide();
            const auto Codes=Watch->result();
            if (std::none_of(Codes.cbegin(),Codes.cend(),[](const auto& Result){return !Result.code_.isEmpty();})) {
                status_->setText(!Codes.isEmpty() && Codes.first().engine_==FingerprintEngine::Unavailable
                    ? tr("Chromaprint를 확인할 수 없습니다. 태그 관리에서 엔진을 확인하세요.")
                    : tr("음원을 읽거나 지문을 계산할 수 없습니다."));
                return;
            }
            for (int I=0;I<Codes.size();++I) {
                if (Codes[I].code_.isEmpty()) continue;
                const auto Body="client="+client_->AppKey(Service::AcoustID).toPercentEncoding()+"&user="+QUrl::toPercentEncoding(QString::fromUtf8(client_->Key(Service::AcoustID)))+
                    "&meta=recordings+releases&format=json&"+Codes[I].LookupFields();
                request({Service::AcoustID,"/v2/lookup","ko-KR",0,Body},[this,I](auto Data) {
                    const auto Ids=RecordingIds(Data);
                    if (Ids.isEmpty()) return;
                    local_[I].recording_=Ids.first();
                    for (auto Hit : QJsonDocument::fromJson(Data).object()["results"].toArray()) {
                        const auto Result=Hit.toObject();
                        for (auto Recording : Result["recordings"].toArray())
                            if (Recording.toObject()["id"]==Ids.first())
                                local_[I].fingerprintScore_=qRound(100*qBound(0.,Result["score"].toDouble(),1.));
                    }
                    if (sources_[Service::MusicBrainz]->isChecked())
                        request({Service::MusicBrainz,"/ws/2/release?fmt=json&recording="+QString::fromLatin1(Encoded(Ids.first()))},
                            [this](auto Releases){append(MusicBrainz(Releases));});
                    if (!album_.songs_.isEmpty()) render(album_);
                });
            }
        });
        Watch->setFuture(QtConcurrent::run([Paths,Stop=stop_.get_token()](QPromise<QList<FingerprintResult>>& Promise) {
            Promise.setProgressRange(0,int(Paths.size()));
            QList<FingerprintResult> Codes;
            for (const auto& Path : Paths) {
                if (Stop.stop_requested()) break;
                Codes.append(Fingerprint(Path,Stop));
                Promise.setProgressValue(int(Codes.size()));
            }
            Promise.addResult(Codes);
        }));
    }

    void TagLookupDialog::append(const QList<Release>& Albums)
    {
        for (auto A : Albums) {
            if (std::any_of(results_.cbegin(),results_.cend(),[&](const auto& Old){return Old.source_==A.source_ && Old.id_==A.id_;})) continue;
            if (A.songs_.isEmpty()) {
                const auto& F=local_.first();
                A.score_=(!F.album_.isEmpty() && F.album_==A.title_ ? 40 : 0)+
                    (!F.artist_.isEmpty() && F.artist_==A.artist_ ? 30 : 0)+(A.count_==local_.size() ? 30 : 0);
            } else Align(A,local_);
            results_.append(A);
        }
        if (results_.isEmpty()) { status_->setText(tr("검색 결과가 없습니다.")); return; }
        const auto Previous=albums_->currentRow();
        if (Previous<0) std::stable_sort(results_.begin(),results_.end(),[](const Release& A,const Release& B){return A.score_>B.score_;});
        albums_->setRowCount(int(results_.size()));
        for (int I=0;I<results_.size();++I) {
            const auto& A=results_[I];
            const QStringList Values{QString::number(A.score_)+"%",A.artist_+" — "+A.title_,
                A.date_+tr(" · %1곡 · ").arg(A.count_)+A.country_,Rules(A.source_).name_};
            for (int C=0;C<4;++C) {
                auto* Cell=new QTableWidgetItem(C ? Values[C] : QString{});
                Cell->setToolTip(Values[C]);
                if (!C) Cell->setFont(fm::style::withTabularNumbers(fm::style::pixelFont(font(),13,QFont::DemiBold)));
                if (C==3) Cell->setFont(fm::style::pixelFont(font(),11.5));
                albums_->setItem(I,C,Cell);
                if (!C) {
                    auto* Score=new QProgressBar;
                    Score->setFont(Cell->font());
                    Score->setRange(0,100);
                    Score->setValue(A.score_);
                    Score->setAccessibleName(tr("일치율"));
                    Score->setFixedWidth(94);
                    albums_->setCellWidget(I,C,Score);
                }
            }
        }
        if (Previous<0) albums_->setCurrentCell(0,1);
    }

    void TagLookupDialog::choose(int Index)
    {
        ++selected_;
        matches_.clear();
        tracks_->setRowCount(0);
        album_={};
        unmatched_->hide();
        caption_->clear();
        caption_->hide();
        for (auto* B : covers_) {
            B->setEnabled(false);
            B->hide();
            B->setIcon({});
            B->setProperty("image",QVariant());
        }
        if (Index<0 || Index>=results_.size()) return;
        const auto A=results_[Index];
        if (!A.songs_.isEmpty()) detail(A,selected_);
        else {
            const auto Id=QString::fromLatin1(Encoded(A.id_));
            request({A.source_,A.source_==Service::MusicBrainz ?
                "/ws/2/release/"+Id+"?fmt=json&inc=recordings+artist-credits+genres" : "/releases/"+Id},
                [this,A,G=selected_](auto Data) {
                    if (G!=selected_) return;
                    const auto Results=A.source_==Service::MusicBrainz ? MusicBrainz(Data) : Discogs(Data);
                    if (!Results.isEmpty() && Results.first().id_==A.id_) detail(Results.first(),G);
                    else status_->setText(tr("트랙 정보를 읽을 수 없습니다."));
                });
        }
    }

    void TagLookupDialog::detail(const Release& Album,int Generation)
    {
        render(Album);
        if (Album.source_==Service::MusicBrainz && client_->Available(Service::CoverArt)) {
            request({Service::CoverArt,"/release/"+QString::fromLatin1(Encoded(Album.id_))},
                [this,Generation](auto Data){artwork(Covers(Data),Service::CoverArt,Generation);});
        } else if (!Album.cover_.isEmpty()) artwork({Album.cover_},Album.source_,Generation);
    }

    void TagLookupDialog::artwork(const QStringList& Urls,Service Source,int Generation)
    {
        if (Generation!=selected_) return;
        for (int I=0;I<qMin(3,int(Urls.size()));++I) {
            request({Source,Urls[I],"ko-KR",0,{},true},[this,I,Source,Generation](auto Data) {
                if (Generation!=selected_) return;
                QBuffer Buffer(&Data);
                Buffer.open(QIODevice::ReadOnly);
                QImageReader Reader(&Buffer);
                if (!Reader.size().isValid() || qint64(Reader.size().width())*Reader.size().height()>16000000) return;
                const auto Width=Reader.size().width();
                Reader.setScaledSize(Reader.size().scaled(90,90,Qt::KeepAspectRatio));
                const auto Image=Reader.read();
                if (Image.isNull()) return;
                auto* Cover=covers_[I];
                Cover->setIcon(QIcon(QPixmap::fromImage(Image)));
                Cover->setEnabled(true);
                Cover->setProperty("image",Data);
                Cover->setProperty("caption",tr("%1 · %2 px 선택").arg(Rules(Source).name_).arg(Width));
                Cover->show();
                caption_->show();
                if (!I || std::none_of(covers_.cbegin(),covers_.cend(),[](auto* B){return B->isChecked() && B->isEnabled();})) {
                    Cover->setChecked(true);
                    caption_->setText(Cover->property("caption").toString());
                }
            });
        }
    }

    void TagLookupDialog::render(const Release& Album)
    {
        limits(Album.source_);
        album_=Album;
        matches_=Align(album_,local_);
        const int Index=albums_->currentRow();
        if (Index>=0 && albums_->item(Index,0)) {
            results_[Index]=album_;
            albums_->item(Index,0)->setToolTip(QString::number(album_.score_)+"%");
            if (auto* Bar=qobject_cast<QProgressBar*>(albums_->cellWidget(Index,0))) Bar->setValue(album_.score_);
        }
        const auto Time=[](int Ms) { return Ms>=1000 ? QString("%1:%2").arg(Ms/60000).arg(Ms/1000%60,2,10,QChar('0')) : QString("—"); };
        tracks_->setRowCount(int(matches_.size()));
        QSet<int> Used;
        const auto& Colors=fm::style::themeColorsFor(this);
        for (int I=0;I<matches_.size();++I) {
            const auto& T=Album.songs_[I];
            const auto& M=matches_[I];
            const auto J=M.index_;
            Used.insert(J);
            const auto Number=Album.discs_>1 ? QString("%1-%2").arg(T.disc_).arg(T.number_) : QString::number(T.number_);
            const QStringList Values{Number,T.title_,Time(T.ms_),
                J>=0 ? view_->Model()->Row(rows_[J]).name_ : QString("—"),J>=0 ? Time(local_[J].ms_) : QString(),M.reason_};
            for (int C=0;C<6;++C) {
                auto* Cell=new QTableWidgetItem(Values[C]);
                Cell->setToolTip(Values[C]);
                if (C==3 && J>=0) {
                    auto& Icons=icons::FileIconService::Instance();
                    icons::Request Icon;
                    Icon.kind_=icons::Kind::Associated;
                    Icon.extension_=view_->Model()->Row(rows_[J]).extension_;
                    const auto Image=Icons.Read(Icon,tracks_).pixmap_;
                    Cell->setIcon(QIcon(Image.isNull() ? Icons.DefaultIcon(false,32,true,tracks_) : Image));
                }
                if (C==5) {
                    using fm::style::Token;
                    Cell->setForeground(Colors[J<0 ? Token::Fg3 : M.lengthDiff_ ? Token::Warn : Token::Ok]);
                }
                tracks_->setItem(I,C,Cell);
            }
        }
        QStringList Unpaired;
        for (int I=0;I<rows_.size();++I) if (!Used.contains(I)) {
            const auto& File=local_[I];
            QString Hint;
            for (const auto& Other : std::as_const(results_)) {
                if (Other.id_==Album.id_ && Other.source_==Album.source_) continue;
                for (const auto& Track : Other.songs_) {
                    if ((!File.recording_.isEmpty() && File.recording_==Track.id_) ||
                        (!File.title_.isEmpty() && !File.title_.compare(Track.title_,Qt::CaseInsensitive) &&
                         (!File.ms_ || !Track.ms_ || qAbs(qint64(Track.ms_)-File.ms_)<=2000))) {
                        Hint=tr(" → %1 판의 %2번 후보").arg(Other.title_).arg(Track.number_);
                        break;
                    }
                }
                if (!Hint.isEmpty()) break;
            }
            Unpaired.append(tr("짝 없는 로컬 파일 · %1").arg(view_->Model()->Row(rows_[I]).name_)+Hint);
        }
        unmatched_->setText(Unpaired.join("\n"));
        unmatched_->setVisible(!Unpaired.isEmpty());
        findChild<Button*>("tagLookupApply")->setEnabled(std::any_of(matches_.cbegin(),matches_.cend(),
            [](const Match& Pair){return Pair.index_>=0;}));
        const bool Ambiguous=results_.size()>1 && qAbs(results_[0].score_-results_[1].score_)<5;
        status_->setText((Ambiguous ? tr("모호함 · ") : QString())+tr("후보 %1개 · %2 · %3%").arg(results_.size()).arg(Album.title_).arg(album_.score_));
    }

    void TagLookupDialog::adopt()
    {
        if (!view_ || view_->Targets(Kind::Audio)!=rows_ || matches_.isEmpty()) return;
        QSet<QString> Keys;
        for (auto It=fields_.cbegin();It!=fields_.cend();++It) if (It.value()->isChecked()) Keys.insert(It.key());
        QByteArray Art;
        if (Keys.contains("artwork")) for (auto* B : covers_) if (B->isEnabled() && B->isChecked()) Art=B->property("image").toByteArray();
        const auto Hash=QCryptographicHash::hash(Art,QCryptographicHash::Sha256);
        QMap<int,FieldMap> Updates;
        for (int I=0;I<matches_.size();++I) {
            if (matches_[I].index_<0) continue;
            const auto Index=rows_[matches_[I].index_];
            auto Values=Adopt(album_,album_.songs_[I],Keys);
            if (!Art.isEmpty()) {
                const auto& R=view_->Model()->Row(Index);
                auto Images=R.Value("tag.artwork");
                const auto Kind=R.extension_=="m4a" ? QString("Picture") : QString("Front Cover");
                const auto Mime=Art.startsWith("\x89PNG") ? QString("image/png") : QString("image/jpeg");
                const meta::TagValue Picture{meta::BinaryRef{Kind,Mime,Art.size(),Hash}};
                auto Existing=std::find_if(Images.begin(),Images.end(),[&](const auto& V){return std::get<meta::BinaryRef>(V.value_).id_==Kind;});
                if (Existing==Images.end()) Images.append(Picture);
                else *Existing=Picture;
                Values["tag.artwork"]=Images;
            }
            if (!Values.isEmpty()) Updates[Index]=Values;
        }
        if (PreviewLookup(view_,Updates,Art)) status_->setText(tr("변경 대기 목록에 추가했습니다."));
        else status_->setText(tr("적용한 변경이 없습니다. 선택한 필드와 파일을 확인하세요."));
    }
}
