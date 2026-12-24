#include "stdafx.h"
#include "tagSettingsPage.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include <fmwidgets/Switch.h>

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "tagGridModel.hpp"
#include "UniqueLibs/comic/comicSettingsPage.hpp"
#include "online/lookupClient.hpp"
#include "online/fingerprint.hpp"
#include <QFutureWatcher>
#include "online/plexPinDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/qtAutomation.hpp"
#include "UniqueLibs/automation/planPreview.hpp"
#include "UniqueLibs/automation/ruleDocument.hpp"
#include <QDesktopServices>
#include <QJsonDocument>
#include <QTimer>
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/meta/tagEngines.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/builtinTag.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/StylePaint.h>
#include "tagFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <QtConcurrent/QtConcurrentRun>
#include <QTableWidget>
#include <QHeaderView>
#include <QCryptographicHash>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagSettingsPage, "hc.tag.tagSettingsPage")

namespace hc::tag
{
    using namespace fm::ui;

    TagSettingsPage::TagSettingsPage(QWidget* Parent) : QTabWidget(Parent)
    {
        setObjectName("hc.settings.tags.tabs");
        BindScreenFont(this,13);
    }

    void TagSettingsPage::Build(QWidget* General)
    {
        auto Page=[&](int Index,const QString& Name,QWidget* Body) {
            auto* Scroll=new QScrollArea;
            Scroll->setWidgetResizable(true);
            Scroll->setFrameShape(QFrame::NoFrame);
            Scroll->setWidget(Body);
            insertTab(Index,Scroll,Name);
            return Body->layout() ? static_cast<QVBoxLayout*>(Body->layout()) : new QVBoxLayout(Body);
        };
        const auto Link=[](const QString& Action,const QString& Prefix=QString()) {
            auto* Text=new QLabel;
            Text->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);
            Text->setFocusPolicy(Qt::TabFocus);
            Text->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
            Text->setText(Prefix.toHtmlEscaped()+"<a style='text-decoration:underline' href='open'>"+Action.toHtmlEscaped()+"</a>");
            connect(qApp,&QApplication::focusChanged,Text,[Text,Prefix,Action](QWidget*,QWidget* Next) {
                if (Next==Text) Text->setSelection(int(Prefix.size()),int(Action.size()));
            });
            return Text;
        };
        // Columns 가 있으면 카드 열에 넣는다(시안 hc-50-settings-17 공통 탭: 왼쪽 편집 · 사진, 오른쪽 오디오 · 동영상) — 반 폭 카드라
        // 레이블 열은 160 고정(긴 레이블은 두 줄 — 'EXIF 원본 촬영 일시 / 변경').
        auto CardRow=[&](QVBoxLayout* Page,const QString& Title,CardColumns* Columns=nullptr,int Column=0) {
            auto* Box=new Card;
            if (Columns) Columns->addCard(Column,Box); else Page->addWidget(Box);
            BindScreenFont(Box,13);
            auto* Rows=new QFormLayout(Box);
            // 카드 여백 16 · 레이블 열 160 + 16 · 줄 간격 8(시안 hc-50-settings-17)
            if (Columns) fm::ui::setupFixedCardForm(Rows); else fm::ui::setupCardForm(Rows);
            Rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            auto* Header=new QLabel(Title);
            BindScreenFont(Header,13,QFont::DemiBold);
            Rows->addRow(Header);
            return Rows;
        };
        // Field: 칸에 딸린 도움말(칸 · 체크박스 줄 아래)은 칸 열에서 시작한다(시안 12차)
        auto Help=[&](QFormLayout* Rows,const QString& Text,bool Field=false) {
            auto* Label=new QLabel(Text);
            Label->setWordWrap(true);
            BindScreenFont(Label,12);
            if (Field) fm::ui::addFieldRow(Rows,Label); else Rows->addRow(Label);
        };
        auto Choose=[this](QFormLayout* Rows,const QString& Title,const QString& Key,const QStringList& Choices,QList<int> Data=QList<int>{}) {
            auto* Combo=new QComboBox;
            Combo->setObjectName("hc.tags."+Key);
            Combo->setMaximumWidth(290);
            // 반 폭 카드에서도 칸 열을 넘지 않게 — 긴 항목은 칸 폭에 맞춰 줄여 그린다
            Combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Combo->setMinimumContentsLength(10);
            for (int I=0;I<Choices.size();++I) Combo->addItem(Choices[I],Data.value(I,I));
            Rows->addRow(Title,Combo);
            connect(Combo,&QComboBox::currentIndexChanged,this,&TagSettingsPage::edited);
        };
        // 체크박스는 모두 레이블 | 칸 카드 안에 있다 — 칸 열에 두고 긴 글자는 칸 안에서 줄을 바꾼다(시안 12차)
        auto Check=[this](QFormLayout* Rows,const QString& Title,const QString& Key) {
            auto* C=new fm::ui::WrapCheckBox(Title);
            C->setObjectName("hc.tags."+Key);
            fm::ui::addFieldRow(Rows,C);
            connect(C,&QCheckBox::toggled,this,&TagSettingsPage::edited);
        };
        auto* Main=Page(0,tr("일반"),General);
        auto* GeneralColumns=new CardColumns(2); GeneralColumns->setObjectName("hc.settings.tags.generalColumns"); Main->addWidget(GeneralColumns);
        auto* Edit=CardRow(Main,tr("편집"),GeneralColumns,0);
        Choose(Edit,tr("기본 배치"),"edit.layout",{tr("한 패널 (반대쪽은 파일 패널)"),tr("두 패널 (반대쪽에 태그 상세)")});
        Check(Edit,tr("저장할 때 파일 수정 시각 유지"),"edit.preserveTime");
        auto* Recovery=new QHBoxLayout;
        auto* Mode=new QComboBox;
        auto* Days=new QComboBox;
        Mode->setObjectName("hc.tags.edit.keepRecovery");
        Days->setObjectName("hc.tags.edit.recoveryDays");
        Mode->addItem(tr("검증 후 삭제"),0);
        Mode->addItem(tr("숨김 파일로 보존"),1);
        for (int N : {1,7,30}) Days->addItem(tr("%1일").arg(N),N);
        Days->setAccessibleName(tr("복구본 보존 기간"));
        Mode->setAccessibleName(tr("복구본"));
        Mode->setProperty("hc.settings.aliases",QStringList{"backup","recovery",tr("태그 백업"),tr("복구본 보존 기간")});
        Mode->setMaximumWidth(290); Mode->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Mode->setMinimumContentsLength(10);
        Days->setFixedWidth(100);
        Recovery->addWidget(Mode,1);
        Recovery->addWidget(Days);
        Edit->addRow(tr("복구본"),Recovery);
        Days->hide();
        connect(Mode,&QComboBox::currentIndexChanged,Days,[Days](int I){ Days->setVisible(I==1); });
        for (auto* Combo : {Mode,Days}) connect(Combo,&QComboBox::currentIndexChanged,this,&TagSettingsPage::edited);
        Help(Edit,tr("교체 중 문제가 생기면 복구본으로 되돌립니다. 보존 기간에는 수정한 파일 크기만큼 공간을 더 씁니다."),true);
        Check(Edit,tr("저장 전 원본을 휴지통 백업 폴더에 복사 (meta/trash)"),"edit.backup");
        Choose(Edit,tr("여러 값 구분자"),"edit.separator",{"; ",", ","| "});
        auto* Audio=CardRow(Main,tr("오디오 쓰기 방식"),GeneralColumns,1);
        Choose(Audio,tr("MP3 태그 버전"),"edit.id3",{tr("기존 버전 유지"),"ID3v2.4 (UTF-8)","ID3v2.3"},{0,4,3});
        Choose(Audio,tr("ID3v1 태그"),"edit.keepV1",{tr("있으면 갱신, 없으면 만들지 않음"),tr("기존 태그 그대로 두기")});
        Check(Audio,tr("APE 태그가 함께 있는 MP3는 비교 후 APE 제거"),"edit.removeApe");
        Help(Audio,tr("ID3v2.3은 Windows 탐색기·차량 오디오 호환이 필요할 때 고릅니다."),true);
        auto* Photo=CardRow(Main,tr("사진 쓰기 방식"),GeneralColumns,0);
        Choose(Photo,tr("EXIF 원본 촬영 일시 변경"),"edit.taken",{tr("확인 후 허용"),tr("허용하지 않음")});
        Photo->addRow(tr("RAW 파일"),new QLabel(tr("원본 유지 · .xmp 사이드카")));
        auto* Video=CardRow(Main,tr("동영상 쓰기 방식"),GeneralColumns,1);
        Choose(Video,tr("큰 파일 기준"),"edit.threshold",{tr("1 GB 이상"),tr("2 GB 이상"),tr("4 GB 이상"),tr("8 GB 이상")},{1,2,4,8});
        Choose(Video,tr("큰 파일 태그 쓰기"),"edit.policy",{tr("패딩 안이면 제자리, 넘치면 사본"),tr("늘 사본"),tr("패딩 안에서만, 넘치면 보류"),tr("쓰지 않음 (읽기 전용)")});
        Check(Video,tr("제자리 쓰기 전 확인"),"edit.confirmRange");
        Help(Video,tr("작은 파일은 같은 폴더에서 사본을 만들어 교체합니다. 제자리 쓰기는 변경 범위를 저널에 먼저 백업합니다."),true);
        Main->addStretch();
        auto* Engine=Page(1,tr("형식 · 엔진"),new QWidget);
        auto* Formats=CardRow(Engine,tr("형식별 엔진"));
        auto* Table=new QTableWidget(0,4);
        Table->setAccessibleName(tr("형식별 엔진"));
        Table->setProperty("hc.settings.aliases",QStringList{"TagLib","ExifTool","WIC","libheif","Chromaprint","KissFFT","MediaInfo","XMP Toolkit"});
        Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        Table->setHorizontalHeaderLabels({tr("형식"),tr("읽기"),tr("쓰기"),tr("엔진")});
        Table->verticalHeader()->hide();
        Table->verticalHeader()->setDefaultSectionSize(qMax(26,Table->fontMetrics().height()+9));
        auto Add=[&](const QString& Media,const QString& Write,const QString& Tool) {
            const int N=Table->rowCount();
            Table->insertRow(N);
            int I=0;
            for (const auto& S : QStringList{Media,"●",Write,Tool}) Table->setItem(N,I++,new QTableWidgetItem(S));
        };
        Add("MP3 · FLAC · OGG · Opus · M4A","●","TagLib");
        Add("WMA · WAV · AIFF · DSF · APE · WV","●","TagLib");
        Add("JPEG · TIFF · PNG","●","WIC · PNG");
        Add("WebP · HEIC · AVIF","ExifTool","RIFF · libheif · XMP");
        Add("RAW","XMP Toolkit","LibRaw · .xmp");
        Add("MP4 · MOV · MKV","●","TagLib");
        Add("WebM · AVI · TS · WMV",tr("읽기 전용"),"MediaInfo");
        auto* Head=Table->horizontalHeader();
        Head->setDefaultAlignment(Qt::AlignCenter);
        BindScreenFont(Head,12,QFont::DemiBold);
        Head->setSectionResizeMode(QHeaderView::Fixed);
        Table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        Table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        const auto Fit=[Table,Head] {
            const QFontMetrics Metrics(Table->font());
            for (int I=0;I<Table->columnCount();++I) {
                int Width=Head->fontMetrics().horizontalAdvance(Table->horizontalHeaderItem(I)->text());
                for (int Row=0;Row<Table->rowCount();++Row)
                    Width=qMax(Width,Metrics.horizontalAdvance(Table->item(Row,I)->text()));
                Head->resizeSection(I,Width+36);
            }
            Head->setStretchLastSection(true);
            Table->setFixedHeight(Head->sizeHint().height()+Table->verticalHeader()->length()+2*Table->frameWidth()+4);
        };
        Fit();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,Table,[Table,Fit] {
            Table->verticalHeader()->setDefaultSectionSize(qMax(26,Table->fontMetrics().height()+9));
            Fit();
        });
        connect(this,&QTabWidget::currentChanged,Table,[Table,Fit](int I) {
            if (I==1) QTimer::singleShot(0,Table,Fit);
        });
        Formats->addRow(Table);
        const auto AddNotices=[&](QFormLayout* Rows,const QString& Prefix) {
            auto* Notices=Link(tr("정보 › 오픈 소스"),Prefix);
            connect(Notices,&QLabel::linkActivated,this,&TagSettingsPage::noticesRequested);
            Rows->addRow(Notices);
        };
        const auto AddEngine=[&](TagEngine Id,const QString& Title,const QString& Description,const QString& Prefix) {
            auto* Lib=CardRow(Engine,Title);
            auto*& Label=Id==TagEngine::Heif ? approvalLabel_ : fingerprintLabel_;
            Label=new QLabel;
            Label->setWordWrap(true);
            Label->setTextFormat(Qt::PlainText);
            Lib->addRow(Label);
            auto* Select=new Button(tr("교체본 고르기…"));
            auto* Reset=new Button(tr("기본 제공본 사용"));
            auto* Actions=new QHBoxLayout;
            Actions->setSpacing(10);
            for (auto* B : {Select,Reset}) {
                B->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
                Actions->addWidget(B);
            }
            Actions->addStretch();
            Lib->addRow(Actions);
            connect(Select,&Button::clicked,this,[this,Id]{chooseReplacement(Id);});
            connect(Reset,&Button::clicked,this,[this,Id] {
                (Id==TagEngine::Heif ? approval_ : fingerprintApproval_)=EngineApproval{};
                refreshApproval();
                emit edited();
            });
            Help(Lib,Description);
            AddNotices(Lib,Prefix);
        };
        AddEngine(TagEngine::Heif,tr("libheif · HEIC / AVIF"),
            tr("같은 폴더 DLL을 모두 검토합니다. 적용 후 새로 시작하는 태그 호스트에서 해시가 일치할 때만 사용합니다."),
            tr("libheif 라이선스와 고지 · "));
        AddEngine(TagEngine::Chromaprint,tr("Chromaprint · 음향 지문"),
            tr("같은 폴더 DLL을 모두 검토합니다. 적용 후 지문을 계산할 때 해시가 일치하는 교체본만 사용합니다."),
            tr("Chromaprint와 KissFFT 라이선스와 고지 · "));
        fingerprintLabel_->setObjectName("tagChromaprintStatus");
        connect(this,&QTabWidget::currentChanged,this,[this](int Index){if (Index==1) checkFingerprint();});
        auto* Builtin=CardRow(Engine,tr("사진 태그 쓰기"));
        for (auto Id : {meta::BundledEngine::ExifTool,meta::BundledEngine::XmpToolkit}) {
            const bool Exif=Id==meta::BundledEngine::ExifTool;
            auto* Status=new QLabel;
            Status->setObjectName(Exif ? "tagExifToolStatus" : "tagXmpStatus");
            Status->setWordWrap(true);
            Builtin->addRow(Exif ? "ExifTool" : "XMP Toolkit",Status);
            auto* Watch=new QFutureWatcher<bool>(Status);
            connect(Watch,&QFutureWatcherBase::finished,Status,[Watch,Status,Id] {
                Status->setText((Watch->result() ? tr("내장 · %1 · SHA-256 확인됨") :
                    tr("내장 · %1 · SHA-256 확인 실패")).arg(meta::EngineVersion(Id)));
            });
            connect(this,&QTabWidget::currentChanged,Status,[Watch,Status,Id](int Index) {
                if (Index!=1 || Watch->isRunning()) return;
                Status->setText(tr("엔진 확인 중…"));
                Watch->setFuture(QtConcurrent::run([Id]{return bool(meta::AcquireEngine(Id));}));
            });
        }
        AddNotices(Builtin,tr("ExifTool·XMP Toolkit·Expat 라이선스와 고지 · "));
        auto* Wdx=new Button(tr("플러그인 관리에서 열기"));
        Wdx->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        CardRow(Engine,tr("플러그인"))->addRow(tr("외부 WDX"),Wdx);
        connect(Wdx,&Button::clicked,this,&TagSettingsPage::pluginsRequested);
        Engine->addStretch();
        auto* Quick=Page(3,tr("빠른 편집"),new QWidget);
        auto* Options=CardRow(Quick,tr("빠른 태그 편집"));
        auto* Keys=Link(tr("키보드 설정에서 바꾸기"));
        Keys->setObjectName("tagKeyboardLink");
        Options->addRow(tr("기본 단축키 · Ctrl+Alt+T"),Keys);
        connect(Keys,&QLabel::linkActivated,this,&TagSettingsPage::keyboardRequested);
        Check(Options,tr("파일 문맥 메뉴에 태그 하위 메뉴 표시"),"quick.menu");
        Choose(Options,tr("Enter"),"quick.enter",{tr("저장하고 닫기"),tr("저장 후 다음 파일")});
        Help(Options,tr("Ctrl+Enter 저장 후 다음 파일 · Ctrl+Shift+Enter 저장 후 이전 파일"));
        Choose(Options,tr("창을 벗어나면"),"quick.leave",{tr("변경이 있으면 묻기"),tr("변경이 있으면 저장")});
        auto* Fields=CardRow(Quick,tr("형식별 표시 필드"));
        for (const auto& Key : QStringList{"audio","photo","video"}) {
            auto* EditFields=Link(tr("편집"));
            auto* Names=new QLabel;
            Names->setObjectName("tagFields."+Key);
            Names->setTextFormat(Qt::PlainText);
            Names->setWordWrap(true);
            auto* FieldRow=new QHBoxLayout;
            FieldRow->addWidget(Names,1);
            FieldRow->addWidget(EditFields);
            Fields->addRow(Key=="audio" ? tr("오디오") : Key=="photo" ? tr("사진") : tr("동영상"),FieldRow);
            connect(EditFields,&QLabel::linkActivated,this,[this,Key]{editFields(Key);});
        }
        Quick->addStretch();
        setTabText(2,tr("캐시"));
        auto* Services=Page(3,tr("온라인 서비스"),new QWidget);
        using namespace online;
        auto* Client=LookupClient::Shared(settings::Paths().directory_);
        const auto StateWidth=fontMetrics().horizontalAdvance(tr("● 이 빌드에서 사용할 수 없음"));
        for (int Section=0;Section<3;++Section) {
            auto* Rows=CardRow(Services,Section==2 ? tr("만화") : Section ? tr("영상") : tr("음악"));
            auto* Table=new QGridLayout;
            Table->setHorizontalSpacing(10);
            Table->setVerticalSpacing(8);
            Table->setColumnMinimumWidth(0,114);
            Table->setColumnMinimumWidth(1,110);
            Table->setColumnStretch(2,1);
            Table->setColumnMinimumWidth(3,StateWidth);
            Rows->addRow(Table);
            int Col=0;
            for (const auto& Name : {tr("서비스"),tr("용도"),tr("자격 증명"),tr("상태")})
                Table->addWidget(new Label(Name,Label::Meta),0,Col++);
            int Row=0;
            for (const auto& P : Policies()) {
                const bool Video=P.id_==Service::TMDB || P.id_==Service::TVDB || P.id_==Service::KMDb || P.id_==Service::Plex;
                const bool Comic=P.id_==Service::KMAS || P.id_==Service::YES24;
                if ((Comic ? 2 : int(Video))!=Section) continue;
                auto* Line=new QHBoxLayout;
                auto* Title=new QLabel(P.name_);
                BindScreenFont(Title,13,QFont::DemiBold);
                Table->addWidget(Title,++Row,0);
                Table->addLayout(Line,Row,2);
                auto* StatusLabel=new QLabel;
                StatusLabel->setTextFormat(Qt::PlainText);
                StatusLabel->setObjectName("tagService."+P.name_);
                Line->setSpacing(8);
                auto* Purpose=new QLabel(QCoreApplication::translate("QObject",P.purpose_.toUtf8().constData()));
                Purpose->setWordWrap(true);
                Purpose->setMinimumWidth(105);
                Purpose->setMaximumWidth(110);
                Table->addWidget(Purpose,Row,1);
                const auto Id=P.id_;
                const bool On=Client->Available(Id);
                auto* State=new QHBoxLayout;
                auto* Dot=new QLabel("●");
                Dot->setObjectName("tagServiceDot."+P.name_);
                State->setSpacing(5);
                State->addWidget(Dot);
                State->addWidget(StatusLabel,1);
                Table->addLayout(State,Row,3);
                const auto ShowState=[Client,StatusLabel,Dot,Id,On] {
                    const bool Active=Client->Connected(Id);
                    using fm::style::Token;
                    const bool Rejected=Client->AppKeyRejected(Id);
                    const auto Color=!On ? Token::Fg3 : Rejected ? Token::Danger : Active ? Token::Ok : Token::Warn;
                    auto Palette=Dot->palette();
                    Palette.setColor(QPalette::WindowText,fm::style::themeColorsFor(Dot)[Color]);
                    Dot->setPalette(Palette);
                    StatusLabel->setText(!On ? tr("이 빌드에서 사용할 수 없음") :
                        Rejected ? tr("앱 키 거부됨") : Client->NeedsAppKey(Id) ? tr("앱 키 필요") :
                        !Rules(Id).credential_ ? tr("사용") : Active ? (Id==Service::Plex ? tr("확인됨") : tr("사용")) :
                        Client->HasUserKey(Id) ? tr("끔") : tr("미설정"));
                };
                ShowState();
                connect(Client,&LookupClient::accountChanged,StatusLabel,ShowState);
                if (P.credential_) {
                    const bool Editable=On && RequiresAppKey(Id) && !Client->HasBuiltInAppKey(Id);
                    QLineEdit* App=nullptr;
                    QLabel* Change=nullptr;
                    if (Editable) {
                        App=new QLineEdit;
                        App->setObjectName("tagAppKey."+P.name_);
                        App->setEchoMode(QLineEdit::Password);
                        App->setMaxLength(4096);
                        App->setMinimumWidth(76);
                        App->setMaximumWidth(142);
                        App->setPlaceholderText(Id==Service::TVDB ? tr("프로젝트 키") : tr("앱 키"));
                        App->setAccessibleName(P.name_+" "+App->placeholderText());
                        Line->addWidget(App,1);
                        Change=Link(tr("바꾸기"),Id==Service::TVDB ? tr("내 프로젝트 키 · ") : tr("내 앱 키 · "));
                        Change->setObjectName("tagChangeAppKey."+P.name_);
                        Line->addWidget(Change);
                    }
                    auto* Input=new QLineEdit;
                    Input->setObjectName("tagUserKey."+P.name_);
                    Input->setEchoMode(QLineEdit::Password);
                    Input->setMaxLength(4096);
                    Input->setAccessibleName(P.name_+tr(" 자격 증명"));
                    Input->setMaximumWidth(142);
                    Input->setPlaceholderText(Id==Service::TVDB ? tr("구독 PIN") : Id==Service::TMDB ? tr("읽기 토큰") :
                        Id==Service::Discogs ? tr("개인 토큰") : tr("사용자 키"));
                    Input->setEnabled(On);
                    Input->setMinimumWidth(72);
                    Line->addWidget(Input,1);
                    auto* DefaultKey=Link(tr("내 읽기 토큰으로 바꾸기"),tr("기본 키 · "));
                    Line->addWidget(DefaultKey);
                    auto* Connect=new Button(Id==Service::Plex ? tr("plex.tv PIN 연결…") : tr("연결"));
                    auto* Unlink=new Button(tr("해제"));
                    Connect->setObjectName("tagConnect."+P.name_);
                    Unlink->setObjectName("tagDisconnect."+P.name_);
                    QLabel* GetKey=nullptr;
                    if (RequiresAppKey(Id)) {
                        GetKey=Link(tr("키 받기"));
                        GetKey->setObjectName("tagGetKey."+P.name_);
                        Line->addWidget(GetKey);
                        connect(GetKey,&QLabel::linkActivated,this,[Client,Id,App] {
                            const bool Empty=App && !App->isHidden() ? App->text().trimmed().isEmpty() : Client->AppKey(Id).isEmpty();
                            QDesktopServices::openUrl(QUrl(Id==Service::TVDB ? QStringLiteral("https://thetvdb.com/api-information") :
                                Empty ? QStringLiteral("https://acoustid.org/new-application") : QStringLiteral("https://acoustid.org/api-key")));
                        });
                    }
                    for (auto* B : {Connect,Unlink}) {
                        B->setCompact(true);
                        B->setEnabled(On);
                        Line->addWidget(B);
                    }
                    Line->addStretch();
                    const auto Refresh=[Client,Id,DefaultKey,Input,Connect,Unlink,App,Change,GetKey] {
                        const bool User=Client->HasUserKey(Id);
                        const bool BuiltIn=Id==Service::TMDB && Client->HasBuiltInAppKey(Id) && !User && Client->Connected(Id);
                        const bool Editing=App && (Client->NeedsAppKey(Id) || App->property("changing").toBool());
                        const bool Rejected=Client->AppKeyRejected(Id);
                        if (GetKey) GetKey->setVisible(!Rejected && (Editing || (!User && (!App || Id==Service::AcoustID))));
                        if (App) {
                            App->setVisible(Editing);
                            Change->setVisible(!Editing);
                        }
                        DefaultKey->setVisible(BuiltIn);
                        Connect->setVisible(Editing || Rejected || (!User && !BuiltIn));
                        Input->setVisible((!User || Rejected) && !BuiltIn && Id!=Service::Plex);
                        Unlink->setVisible(User && !Rejected);
                    };
                    Refresh();
                    connect(Client,&LookupClient::accountChanged,Input,Refresh);
                    if (Change) connect(Change,&QLabel::linkActivated,this,[App,Refresh] {
                        App->setProperty("changing",true);
                        Refresh();
                        App->setFocus();
                    });
                    connect(DefaultKey,&QLabel::linkActivated,this,[DefaultKey,Input,Connect] {
                        DefaultKey->hide();
                        Input->show();
                        Connect->show();
                        Input->setFocus();
                    });
                    connect(Connect,&Button::clicked,this,[this,Id,Client,Input,Refresh,StatusLabel,App] {
                        if (Id==Service::Plex) {
                            auto* Dialog=new PlexPinDialog(Client,this);
                            Dialog->setAttribute(Qt::WA_DeleteOnClose);
                            Dialog->open();
                            return;
                        }
                        const auto User=Input->text().toUtf8();
                        if (App && !App->isHidden()) {
                            const auto Value=App->text().trimmed().toUtf8();
                            if (!Client->SetAppKey(Id,Value)) {
                                StatusLabel->setText(tr("키를 저장할 수 없습니다."));
                                return;
                            }
                            App->setProperty("changing",false);
                            App->clear();
                            Refresh();
                            if (User.isEmpty()) return;
                        }
                        const bool Saved=Client->SetKey(Id,User);
                        Input->clear();
                        if (Saved) Refresh();
                        else StatusLabel->setText(tr("키를 저장할 수 없습니다."));
                    });
                    connect(Unlink,&Button::clicked,this,[Client,Id,Refresh,Input,StatusLabel] {
                        Input->clear();
                        if (Client->Disconnect(Id)) Refresh();
                        else StatusLabel->setText(tr("자격 증명 파일을 확인하세요."));
                    });
                }
                else Line->addWidget(new Label(tr("필요 없음"),Label::Meta));
                auto* Terms=Link(tr("약관 · 출처"));
                Terms->setToolTip(Credit(Id));
                Table->addWidget(Terms,Row,4);
                connect(Terms,&QLabel::linkActivated,this,[P]{QDesktopServices::openUrl(QUrl(P.terms_));});
                if (Id==Service::TMDB) {
                    auto* Notice=new Label(Credit(Id),Label::Meta);
                    Notice->setObjectName("tagTmdbCredit");
                    Notice->setWordWrap(true);
                    Table->addWidget(Notice,++Row,0,1,5);
                }
            }
            if (Section==2) Help(Rows,tr("키는 만화규장각과 YES24 개발자 페이지에서 직접 받습니다. 이 컴퓨터에만 암호화해 보관하고 다른 곳으로 보내지 않습니다."));
            if (!Section) {
                Help(Rows,tr("2027-01-01부터 지문 조회에 사용자 키가 필요합니다."));
            }
        }
        auto* Common=CardRow(Services,tr("공통"));
        Choose(Common,tr("결과 언어"),"online.language",{tr("한국어 → 원어 → 영어"),tr("영어"),tr("일본어")});
        Choose(Common,tr("조회 결과 캐시"),"online.days",{tr("30일"),tr("7일"),tr("사용 안 함")},{30,7,0});
        Check(Common,tr("Plex 클라우드 사용"),"online.plex");
        findChild<QCheckBox*>("hc.tags.online.plex")->setEnabled(Client->Available(Service::Plex));
        Help(Common,tr("연결과 해제는 즉시 적용됩니다. 자격 증명은 현재 사용자 DPAPI로 보호하며 설정 파일에 저장하지 않습니다."));
        Services->addStretch();
        auto* Auto=Page(5,tr("자동 정리"),new QWidget);
        auto* Background=CardRow(Auto,tr("백그라운드 실행"));
        for (const auto& Entry : QList<QPair<QString,QString>>{{"background",tr("HC를 닫은 뒤에도 자동 정리 계속 실행")},
            {"runAtLogon",tr("로그온할 때 시작 (HyperCommander.exe --background)")}}) {
            auto* Toggle=new fm::ui::Switch;
            Toggle->setObjectName("hc.tags.auto."+Entry.first);
            Toggle->setAccessibleName(Entry.second);
            Background->addRow(Entry.second,Toggle);
        }
        Help(Background,tr("HC 창을 모두 닫아도 예약 작업이 있으면 HC가 알림 영역에 남아 돌립니다(브라우저의 “백그라운드 앱 계속 실행”과 같은 방식). 새 프로그램을 띄우지 않고, 서비스(LocalSystem)로도 돌리지 않습니다."));
        auto* Jobs=CardRow(Auto,tr("등록된 작업"));
        auto* ScheduleTable=new QTableWidget(0,4);
        ScheduleTable->setObjectName("hc.rule.schedules");
        ScheduleTable->setHorizontalHeaderLabels({tr("작업"),tr("언제"),tr("마지막 실행"),tr("결과")});
        ScheduleTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        ScheduleTable->verticalHeader()->hide();
        ScheduleTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        ScheduleTable->setMinimumHeight(132);
        Jobs->addRow(ScheduleTable);
        connect(this,&QTabWidget::currentChanged,this,[this,ScheduleTable](int Index) {
            if (Index!=5) return;
            ScheduleTable->setRowCount(0);
            const auto Items=rules::History(settings::Paths().directory_,findChild<QComboBox*>("hc.tags.auto.retention")->currentData().toInt());
            const auto Library=automation::DecodeLibrary(QJsonDocument(settings::AppSettings().CommittedObject()["automation"].toObject()).toJson(QJsonDocument::Compact));
            if (!Library.HasValue()) return;
            for (const auto& S : Library.Value()) {
                if (S.approval_.isEmpty()) continue;
                const auto D=rules::Document::Read(QJsonDocument(S.document_).toJson());
                if (!D) continue;
                const int R=ScheduleTable->rowCount();
                ScheduleTable->insertRow(R);
                ScheduleTable->setItem(R,0,new QTableWidgetItem(QFileInfo(S.title_).completeBaseName()));
                auto Font=ScheduleTable->font();
                Font.setWeight(QFont::DemiBold);
                ScheduleTable->item(R,0)->setFont(Font);
                for (int C : {2,3}) ScheduleTable->setItem(R,C,new QTableWidgetItem("—"));
                ScheduleTable->setItem(R,1,new QTableWidgetItem(D->Subtitle()));
                for (const auto V : Items) {
                    const auto J=V.toObject();
                    if (J["name"].toString()!=S.title_) continue;
                    ScheduleTable->setItem(R,2,new QTableWidgetItem(QDateTime::fromSecsSinceEpoch(J["time"].toInteger()).toString("MM-dd HH:mm")));
                    ScheduleTable->setItem(R,3,new QTableWidgetItem(J["held"].toInt() ? tr("확인 대기 %1").arg(J["held"].toInt()) : tr("완료 %1").arg(J["done"].toInt())));
                    break;
                }
            }
        });
        auto* Safety=CardRow(Auto,tr("안전장치"));
        Help(Safety,tr("사람 확인이 필요한 변경은 보류함으로 보냅니다."));
        auto* Retention=new QComboBox;
        Retention->setObjectName("hc.tags.auto.retention");
        for (int Days : {7,30,90}) Retention->addItem(tr("%1일").arg(Days),Days);
        Retention->setCurrentIndex(1);
        Safety->addRow(tr("실행 기록 보존"),Retention);
        auto* Maximum=new QSpinBox;
        Maximum->setObjectName("hc.tags.auto.maximum");
        Maximum->setRange(100,5000);
        Maximum->setValue(5000);
        Maximum->setGroupSeparatorShown(true);
        Safety->addRow(tr("한 번에 처리할 최대 파일"),Maximum);
        Auto->addStretch();
        auto* Comic=new comic::ComicSettingsPage;
        Page(6,tr("만화 정보"),Comic);
        connect(Comic,&comic::ComicSettingsPage::edited,this,&TagSettingsPage::edited);
        connect(Comic,&comic::ComicSettingsPage::servicesRequested,this,[this]{setCurrentIndex(3);});
        setCurrentIndex(0);
    }

    void TagSettingsPage::ShowComics() { setCurrentIndex(count()-1); }

    void TagSettingsPage::Load(const QJsonObject& Tags)
    {
        setEnabled(Tags["version"].toInt()==1);
        const QSignalBlocker Guard(this);
        for (auto* W : findChildren<QWidget*>()) {
            const auto Name=W->objectName();
            if (!Name.startsWith("hc.tags.")) continue;
            const auto V=Tags[Name.section('.',2,2)].toObject()[Name.section('.',3)];
            if (auto* Combo=qobject_cast<QComboBox*>(W))
                Combo->setCurrentIndex(qMax(0,Combo->findData(Name=="hc.tags.auto.retention" && V!=7 && V!=90 ? 30 :
                    V.isBool() ? int(V.toBool()) : V.toInt())));
            else if (auto* Check=qobject_cast<QCheckBox*>(W)) Check->setChecked(V.toBool());
            else if (auto* Spin=qobject_cast<QSpinBox*>(W)) Spin->setValue(V.toInt(5000));
        }
        quick_=Tags["quick"].toObject();
        for (const auto& Key : QStringList{"audio","photo","video"}) {
            QStringList Names;
            for (const auto Item : quick_[Key].toArray()) Names.append(Caption(Item.toString()));
            findChild<QLabel*>("tagFields."+Key)->setText(Names.join(" · "));
        }
        fingerprintApproval_.reset();
        approval_.reset();
        refreshApproval();
    }

    QJsonObject TagSettingsPage::Store(QJsonObject Tags) const
    {
        if (Tags["version"].toInt()!=1) return Tags;
        Tags["quick"]=quick_;
        for (auto* W : findChildren<QWidget*>()) {
            const auto Name=W->objectName();
            if (!Name.startsWith("hc.tags.")) continue;
            const auto Group=Name.section('.',2,2),Key=Name.section('.',3);
            auto Values=Tags[Group].toObject();
            if (auto* Combo=qobject_cast<QComboBox*>(W)) {
                if (Values[Key].isBool()) Values[Key]=Combo->currentData().toBool();
                else Values[Key]=Combo->currentData().toInt();
            } else if (auto* Check=qobject_cast<QCheckBox*>(W)) Values[Key]=Check->isChecked();
            else if (auto* Spin=qobject_cast<QSpinBox*>(W)) Values[Key]=Spin->value();
            Tags[Group]=Values;
        }
        return Tags;
    }

    void TagSettingsPage::refreshApproval()
    {
        checkFingerprint();
        const auto A=approval_.value_or(HeifApproval::Current());
        if (A.path_.isEmpty()) {
            const auto Package=BuiltinTagOptions();
            QFile Library(Package ? Package->heifPath_ : QString());
            QCryptographicHash Sum(QCryptographicHash::Sha256);
            const bool Matches=Package && Library.open(QIODevice::ReadOnly) && Sum.addData(&Library) &&
                (Sum.result().toHex()==Package->heifHash_.toLower() || Sum.result()==Package->heifHash_);
            approvalLabel_->setText(Matches ? tr("고정본 사용 중 · SHA-256 확인됨") : tr("기본 제공본 확인 필요"));
        } else {
            const auto Reviewed=HeifApproval::Review(A.path_);
            const bool Matches=Reviewed && Reviewed->sha256_==A.sha256_ && Reviewed->dependencies_==A.dependencies_;
            approvalLabel_->setText(tr("%3 · %1 · 종속 DLL %2개").arg(QDir::toNativeSeparators(A.path_))
                .arg(A.dependencies_.size()).arg(Matches ? tr("교체본 사용 중 · SHA-256 확인됨") : tr("승인 불일치 · 기본 제공본 사용")));
        }
    }

    void TagSettingsPage::checkFingerprint()
    {
        using namespace online;
        const auto Generation=++checkGeneration_;
        if (currentIndex()!=1) return;
        if (fingerprintApproval_ && !fingerprintApproval_->path_.isEmpty()) {
            fingerprintLabel_->setText(tr("적용 대기 · %1 · 종속 DLL %2개").arg(QDir::toNativeSeparators(fingerprintApproval_->path_))
                .arg(fingerprintApproval_->dependencies_.size()));
            return;
        }
        const auto Choice=fingerprintApproval_.value_or(EngineApproval::Current(TagEngine::Chromaprint));
        fingerprintLabel_->setText(tr("엔진 확인 중…"));
        auto* Watch=new QFutureWatcher<FingerprintEngine>(this);
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Choice,Generation] {
            Watch->deleteLater();
            if (Generation!=checkGeneration_) return;
            const auto Result=Watch->result();
            QString Status=Result==FingerprintEngine::Unavailable ? tr("기본 제공본 확인 필요") :
                Result==FingerprintEngine::Replacement ? tr("교체본 사용 중 · SHA-256 확인됨") :
                Choice.path_.isEmpty() ? tr("고정본 사용 중 · SHA-256 확인됨") : tr("교체본 확인 실패 · 기본 제공본 사용");
            if (!Choice.path_.isEmpty()) Status=tr("%3 · %1 · 종속 DLL %2개").arg(QDir::toNativeSeparators(Choice.path_))
                .arg(Choice.dependencies_.size()).arg(Status);
            fingerprintLabel_->setText(Status);
        });
        Watch->setFuture(QtConcurrent::run([Choice]{return CheckFingerprintEngine(Choice);}));
    }

    void TagSettingsPage::chooseReplacement(TagEngine Engine)
    {
        const auto File=QFileDialog::getOpenFileName(this,Engine==TagEngine::Heif ? tr("libheif 교체본 고르기") : tr("Chromaprint 교체본 고르기"),{},tr("라이브러리 (*.dll)"));
        if (File.isEmpty()) return;
        auto Review=EngineApproval::Review(File);
        if (!Review) {
            hc::ui::MessageDialog::warning(this,tr("교체본 확인"),tr("로컬 폴더에 있는 DLL과 종속 파일을 확인할 수 없습니다."));
            return;
        }
        QStringList Lines{Review->path_+"\n"+QString::fromLatin1(Review->sha256_)};
        for (auto It=Review->dependencies_.cbegin();It!=Review->dependencies_.cend();++It)
            Lines.append(It.key()+"\n"+QString::fromLatin1(It.value()));
        QDialog Check(this);
        Check.setWindowTitle(tr("교체본 및 같은 폴더 DLL 승인"));
        Check.resize(680,400);
        auto* Rows=new QVBoxLayout(&Check);
        auto* Warning=new QLabel(tr("목록의 DLL은 현재 사용자 권한으로 실행됩니다. 출처와 각 파일의 SHA-256을 확인한 뒤 승인하세요."));
        Warning->setWordWrap(true);
        Rows->addWidget(Warning);
        auto* Details=new QPlainTextEdit(Lines.join("\n\n"));
        Details->setReadOnly(true);
        Rows->addWidget(Details,1);
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("모두 승인"));
        Buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        Rows->addWidget(Buttons);
        connect(Buttons,&QDialogButtonBox::accepted,&Check,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Check,&QDialog::reject);
        if (Check.exec()!=QDialog::Accepted) return;
        (Engine==TagEngine::Heif ? approval_ : fingerprintApproval_)=Review;
        refreshApproval();
        emit edited();
    }

    bool TagSettingsPage::ApplyApproval()
    {
        if (!EngineApproval::SaveChanges(approval_,fingerprintApproval_)) return false;
        fingerprintApproval_.reset();
        approval_.reset();
        refreshApproval();
        return true;
    }

    void TagSettingsPage::editFields(const QString& Key)
    {
        QDialog Pick(this);
        Pick.setWindowTitle(tr("표시 필드 · 끌어서 순서 변경"));
        auto* Layout=new QVBoxLayout(&Pick);
        auto* List=new QListWidget;
        Layout->addWidget(List);
        List->setDragDropMode(QAbstractItemView::InternalMove);
        const auto Available=FormKeys(Key=="audio" ? Kind::Audio : Key=="photo" ? Kind::Photo : Kind::Video,true);
        QStringList Order;
        for (const auto Item : quick_[Key].toArray()) if (Available.contains(Item.toString())) Order.append(Item.toString());
        const int Count=int(Order.size());
        for (const auto& Id : Available) if (!Order.contains(Id)) Order.append(Id);
        for (const auto& Id : Order) {
            auto* Item=new QListWidgetItem(Caption(Id),List);
            Item->setData(Qt::UserRole,Id);
            Item->setCheckState(List->count()<=Count ? Qt::Checked : Qt::Unchecked);
        }
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        Layout->addWidget(Buttons);
        connect(Buttons,&QDialogButtonBox::accepted,&Pick,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Pick,&QDialog::reject);
        if (Pick.exec()!=QDialog::Accepted) return;
        QJsonArray Selected;
        QStringList Names;
        for (int I=0;I<List->count();++I) if (List->item(I)->checkState()==Qt::Checked) {
            Selected.append(List->item(I)->data(Qt::UserRole).toString());
            Names.append(List->item(I)->text());
        }
        if (Selected.isEmpty()) return;
        quick_[Key]=Selected;
        findChild<QLabel*>("tagFields."+Key)->setText(Names.join(" · "));
        emit edited();
    }
}
