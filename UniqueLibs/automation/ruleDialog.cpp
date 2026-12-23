#include "stdafx.h"
#include "ruleDialog.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

/// 모듈
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "commonLibs/system/protectedData.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "UniqueLibs/tag/tagFont.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>
#include <QtConcurrent/QtConcurrentRun>
#include <fmwidgets/Button.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/InputPopup.h>
#include <fmwidgets/TokenPalette.h>
#include <fmwidgets/MaskEdit.h>
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagSchema.hpp"

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcruleDialog,"hc.rule")

namespace hc::rules
{
    namespace {
        QString caption(const QString& Key) {
            static const QHash<QString,QString> Names{{"kind",QObject::tr("형식")},{"audio",QObject::tr("오디오")},{"image",QObject::tr("이미지")},{"video",QObject::tr("동영상")},
                {"album",QObject::tr("앨범")},{"artist",QObject::tr("아티스트")},{"albumArtist",QObject::tr("앨범 아티스트")},{"albumArtist|artist",QObject::tr("앨범 아티스트 또는 아티스트")},
                {"title",QObject::tr("제목")},{"track:00",QObject::tr("트랙:00")},{"year",QObject::tr("연도")},{"photo.taken",QObject::tr("촬영 일시")},{"video.episode",QObject::tr("회차 정보")},
                {"video.show",QObject::tr("시리즈")},{"video.season",QObject::tr("시즌")},{"name",QObject::tr("파일 이름")},{"ext",QObject::tr("확장자")},{"yyyy",QObject::tr("촬영 연도")},{"MM",QObject::tr("촬영 월")}};
            return Names.value(Key,Key);
        }
        class RuleCards final : public QStyledItemDelegate {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter* P,const QStyleOptionViewItem& O,const QModelIndex& I) const override {
                using T=fm::style::Token;
                const auto& C=fm::style::ThemeManager::instance().colors();
                const bool Selected=O.state & QStyle::State_Selected;
                P->save();
                P->setPen(C[Selected?T::Accent:T::Line]);
                P->setBrush(C[Selected?T::AccentSoft:T::Surface]);
                P->drawRoundedRect(O.rect.adjusted(1,1,-1,-1),4,4);
                QStyleOptionViewItem Cell(O);
                initStyleOption(&Cell,I);
                QStyleOptionButton Check;
                Check.rect=O.widget->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,&Cell,O.widget);
                Check.state=(O.state & QStyle::State_Enabled)|(I.data(Qt::CheckStateRole).toInt()?QStyle::State_On:QStyle::State_Off);
                O.widget->style()->drawPrimitive(QStyle::PE_IndicatorCheckBox,&Check,P,O.widget);
                auto Font=O.font;
                for (int K : {0,1}) {
                    Font.setWeight(K?QFont::Normal:QFont::DemiBold);
                    P->setFont(Font);
                    P->setPen(C[!(O.state & QStyle::State_Enabled)?T::Fg3:K?T::Fg2:T::Fg]);
                    auto R=O.rect.adjusted(26,4,-5,-4);
                    R.setHeight(R.height()/2);
                    R.translate(0,K*R.height());
                    P->drawText(R,Qt::AlignVCenter|Qt::AlignLeft,P->fontMetrics().elidedText(I.data().toString().section('\n',K,K),Qt::ElideRight,R.width()));
                }
                P->restore();
            }
        };
        QString summary(QString Fields)
        {
            if (Fields.isEmpty()) return {};
            static const QHash<QString,QString> Labels{
                {"album",QObject::tr("앨범")},{"albumArtist",QObject::tr("앨범 아티스트")},
                {"artist",QObject::tr("아티스트")},{"photo.taken",QObject::tr("촬영 일시")},
                {"video.episode",QObject::tr("회차 정보")},{"title",QObject::tr("제목")},{"year",QObject::tr("연도")}};
            const auto First=Fields.section(',',0,0).section('|',0,0);
            return " · "+Labels.value(First,First)+QObject::tr(" 있음");
        }
    }

    RuleDialog::RuleDialog(QWidget* Parent,Document Data,QString Name,QString Config)
        : QDialog(Parent),data_(std::move(Data)),name_(std::move(Name)),config_(std::move(Config))
    {
        setObjectName("hc.rule.dialog");
        setWindowTitle(tr("메타데이터로 정리 — %1.hcrule").arg(QFileInfo(name_).completeBaseName()));
        setWindowFlag(Qt::WindowMaximizeButtonHint);
        resize(1220,760);
        auto* Layout=new QVBoxLayout(this);
        Layout->setContentsMargins(8,5,8,5);
        Layout->setSpacing(5);
        tools_=new QWidget;
        auto* Tools=new QHBoxLayout(tools_);
        Tools->setContentsMargins(0,0,0,0);
        Tools->setSpacing(3);
        Layout->addWidget(tools_);
        auto Button=[this,Tools](QString Text,QString Key,auto Fn) {
            auto* B=new fm::ui::Button(Text);
            B->setRole(fm::ui::Button::Subtle);
            B->setCompact(true);
            B->setObjectName("hc.rule."+Key);
            B->setAutoDefault(false);
            tag::BindScreenFont(B,12);
            Tools->addWidget(B);
            connect(B,&QPushButton::clicked,this,Fn);
            return B;
        };
        Button(tr("새 규칙"),"new",[this] {
            if (data_.rows_.size()>=64) return;
            auto R=Document::Example().rows_.last().toObject();
            R["title"]=tr("새 규칙");
            R["enabled"]=true;
            data_.rows_.append(R);
            data_.lua_=data_.Generate();
            load(int(data_.rows_.size()-1));
        });
        Button(tr("복제"),"clone",[this] {
            if (data_.rows_.size()>=64 || list_->currentRow()<0) return;
            const int Row=list_->currentRow();
            data_.rows_.insert(Row+1,QJsonValue(data_.rows_[Row]));
            data_.lua_=data_.Generate();
            load(Row+1);
        });
        Button(tr("삭제"),"remove",[this] {
            if (list_->currentRow()<0 || data_.rows_.size()<2) return;
            data_.rows_.removeAt(list_->currentRow());
            data_.lua_=data_.Generate();
            load(0);
        });
        auto Divider=[Tools] {
            auto* Line=new QFrame;
            Line->setFrameShape(QFrame::VLine);
            Tools->addWidget(Line);
        };
        Divider();
        auto* Sim=Button(tr("시뮬레이션"),"simulate",[this]{simulate();});
        Sim->setGlyph(fm::ui::glyph::Play);
        const QKeySequence SimulateKey(defaults::RuleSimulationKey);
        Sim->setKeyHint(SimulateKey.toString(QKeySequence::NativeText));
        Sim->setShortcut(SimulateKey);
        run_=Button(tr("실행"),"run",[this]{execute();});
        Divider();
        Button(tr("자동 실행 등록…"),"schedule",[this]{
            if (!plan_ && !source_->text().trimmed().isEmpty()) { registerAfter_=true; simulate(); }
            else schedule();
        })->setGlyph(fm::ui::glyph::Clock);
        Divider();
        auto* More=new QToolButton;
        More->setText("…");
        More->setObjectName("hc.rule.more");
        auto* Commands=new QMenu(More);
        More->setMenu(Commands);
        More->setPopupMode(QToolButton::InstantPopup);
        auto Command=[this,Commands](QString Text,QString Key,auto Fn) {
            auto* Action=Commands->addAction(Text,this,Fn);
            Action->setObjectName("hc.rule."+Key);
            return Action;
        };
        Command(tr("저장"),"save",[this]{
            if (save_ && save_(data_,{})) status_->setText(tr("저장했습니다."));
            else status_->setText(tr("저장할 수 없습니다. 이름과 구문을 확인하세요."));
        });
        Command(tr("가져오기"),"import",[this] {
            QFile F(QFileDialog::getOpenFileName(this,tr("가져오기"),{},tr("정리 규칙 (*.hcrule)")));
            if (F.fileName().isEmpty()) return;
            auto D=F.open(QIODevice::ReadOnly) ? Document::Read(F.read(1024*1024+1)) : std::nullopt;
            if (!D) { status_->setText(tr("규칙 형식이나 버전을 확인하세요.")); return; }
            data_=*D;
            load(0);
            status_->setText(tr("가져온 규칙입니다. 자동 실행 등록 전에 다시 승인하세요."));
        });
        Command(tr("내보내기"),"export",[this] {
            auto File=QFileDialog::getSaveFileName(this,tr("내보내기"),QFileInfo(name_).completeBaseName()+".hcrule",tr("정리 규칙 (*.hcrule)"));
            if (File.isEmpty()) return;
            QSaveFile Out(File);
            const auto Bytes=QJsonDocument(data_.Json()).toJson();
            if (!Out.open(QIODevice::WriteOnly) || Out.write(Bytes)!=Bytes.size() || !Out.commit())
                status_->setText(tr("규칙 파일을 저장할 수 없습니다."));
        });
        Tools->addStretch();
        Tools->addWidget(new QLabel(tr("대상")));
        source_=new QLineEdit;
        source_->setMinimumWidth(160);
        source_->setObjectName("hc.rule.source");
        source_->setPlaceholderText(tr("원본 폴더"));
        Tools->addWidget(source_,1);
        auto* PickSource=new QToolButton;
        PickSource->setText("…");
        Tools->addWidget(PickSource);
        Tools->addWidget(More);
        connect(PickSource,&QToolButton::clicked,this,[this]{
            const auto Path=QFileDialog::getExistingDirectory(this,tr("대상에 폴더 추가"),{},QFileDialog::ShowDirsOnly|QFileDialog::DontResolveSymlinks);
            if (Path.isEmpty()) return;
            auto Paths=source_->text().split(';',Qt::SkipEmptyParts);
            if (!Paths.contains(Path,Qt::CaseInsensitive)) Paths.append(Path);
            source_->setText(Paths.join("; "));
        });
        const auto Settings=settings::AppSettings().CommittedObject();
        const auto Auto=Settings["general"].toObject()["tags"].toObject()["auto"].toObject();
        maximum_=qBound(100,Auto["maximum"].toInt(5000),5000);
        retention_=Auto["retention"].toInt(30);
        scope_=new QWidget(this);
        scope_->hide();
        cache_=new QCheckBox(scope_);
        dest_=new QLineEdit(scope_);
        dest_->setObjectName("hc.rule.destination");
        manual_=Command(tr("범위 설정…"),"scope",[this] {
            QDialog Box(this);
            Box.setWindowTitle(tr("범위 설정"));
            auto* Form=new QFormLayout(&Box);
            auto* Dest=new QLineEdit(dest_->text());
            Form->addRow(tr("목적지 루트"),Dest);
            QList<QCheckBox*> Choices;
            for (const auto& Pair : QList<QPair<QString,QString>>{{"move",tr("이동")},{"copy",tr("복사")},{"rename",tr("이름 바꾸기")},{"setTags",tr("태그 쓰기")}}) {
                auto* C=new QCheckBox(Pair.second);
                C->setObjectName(Pair.first);
                C->setChecked(data_.Spec().actions_.contains(Pair.first));
                Choices.append(C);
                Form->addRow(C);
            }
            auto* Policy=new QComboBox;
            for (int I=0;I<conflict_->count();++I) Policy->addItem(conflict_->itemText(I),conflict_->itemData(I));
            Policy->setCurrentIndex(Policy->findData(data_.Spec().conflict_));
            Form->addRow(tr("충돌"),Policy);
            auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
            Form->addRow(Buttons);
            connect(Buttons,&QDialogButtonBox::accepted,&Box,&QDialog::accept);
            connect(Buttons,&QDialogButtonBox::rejected,&Box,&QDialog::reject);
            if (!Box.exec()) return;
            QJsonArray Allowed;
            for (auto* C : Choices) if (C->isChecked()) Allowed.append(C->objectName());
            data_.scope_["actions"]=Allowed;
            data_.scope_["conflict"]=Policy->currentData().toString();
            dest_->setText(Dest->text());
            refresh();
        });
        auto* Banner=new fm::ui::Banner(fm::ui::Banner::Warn,fm::ui::glyph::Warning,{});
        Banner->setObjectName("hc.rule.banner");
        Banner->setActionsAtEnd(true);
        warning_=Banner->findChild<QLabel*>();
        warning_->setObjectName("hc.rule.warning");
        warning_->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);
        connect(warning_,&QLabel::linkActivated,this,[this]{if (!running_) {editScript_=true; accept();}});
        Layout->addWidget(Banner);
        restore_=Banner->addAction(tr("마지막 규칙으로 다시 생성"));
        restore_->setObjectName("hc.rule.restore");
        connect(restore_,&QPushButton::clicked,this,[this] {
            hc::ui::MessageDialog M(QMessageBox::Warning,tr("다시 생성"),tr("마지막 규칙으로 Lua를 다시 생성하면 직접 수정한 내용이 사라집니다. 다시 생성할까요?"),QMessageBox::NoButton,this);
            auto* Yes=M.addButton(tr("다시 생성"),QMessageBox::AcceptRole);
            M.setDefaultButton(M.addButton(tr("취소"),QMessageBox::RejectRole));
            M.exec();
            if (M.clickedButton()!=Yes) return;
            data_.lua_=data_.Generate();
            load(0);
        });
        auto* Body=new QSplitter;
        Layout->addWidget(Body,1);
        auto* Left=new QWidget;
        Body->addWidget(Left);
        auto* Column=new QVBoxLayout(Left);
        Column->setContentsMargins(0,0,0,0);
        auto Strip=[](QBoxLayout* Box,const QString& Title) {
            auto* Head=new fm::ui::PanelTabStrip;
            Head->newTabButton()->hide();
            Head->setPaneActive(true);
            auto* Bar=Head->tabBar();
            Bar->setMovable(false);
            Bar->setTabsClosable(false);
            if (!Title.isEmpty()) Bar->addTab(Title);
            Box->addWidget(Head);
            return Bar;
        };
        Column->setSpacing(0);
        Strip(Column,tr("규칙 (위에서부터 첫 일치)"));
        list_=new QListWidget;
        list_->setObjectName("hc.rule.list");
        list_->setSpacing(3);
        list_->setItemDelegate(new RuleCards(list_));
        list_->setDragDropMode(QAbstractItemView::InternalMove);
        list_->setDefaultDropAction(Qt::MoveAction);
        connect(list_->model(),&QAbstractItemModel::rowsMoved,this,[this](const QModelIndex&,int From,int,const QModelIndex&,int To){
            if (loading_ || !editable_) return;
            if (To>From) --To;
            const auto Moved=data_.rows_.takeAt(From);
            data_.rows_.insert(To,Moved);
            data_.lua_=data_.Generate();
            refresh();
            QTimer::singleShot(0,this,[this]{select(list_->currentRow());});
        });
        Column->addWidget(list_);
        auto* Right=new QWidget;
        Body->addWidget(Right);
        Body->setStretchFactor(0,0);
        Body->setStretchFactor(1,1);
        Left->setMinimumWidth(252);
        auto* Stack=new QVBoxLayout(Right);
        Stack->setContentsMargins(0,0,0,0);
        Stack->setSpacing(2);
        header_=Strip(Stack,tr("규칙"));
        connect(header_,&QTabBar::tabBarDoubleClicked,this,[this](int){
            if (!editable_) return;
            bool Ok=false;
            auto Name=QInputDialog::getText(this,tr("규칙 이름"),tr("이름"),QLineEdit::Normal,title_->text(),&Ok);
            if (Ok && !Name.trimmed().isEmpty()) title_->setText(Name.trimmed());
        });
        header_->setToolTip(tr("두 번 눌러 이름 바꾸기"));
        editor_=new QGroupBox;
        Stack->addWidget(editor_);
        auto* Form=new QFormLayout(editor_);
        Form->setContentsMargins(8,6,8,7);
        title_=new QLineEdit(scope_);
        chips_=new QHBoxLayout;
        chips_->setSpacing(4);
        Form->addRow(tr("조건"),chips_);
        auto* Actions=new QHBoxLayout;
        action_=new QComboBox;
        for (const auto& Pair : QList<QPair<QString,QString>>{{"move",tr("이동")},{"copy",tr("복사")},{"rename",tr("이름 바꾸기")},{"setTags",tr("태그 쓰기")},{"skip",tr("그대로")}})
            action_->addItem(Pair.second,Pair.first);
        Actions->addWidget(action_);
        roots_=new QComboBox;
        roots_->setObjectName("hc.rule.root");
        roots_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        roots_->setMinimumContentsLength(13);
        Actions->addWidget(roots_);
        auto* Browse=new QToolButton;
        Browse->setText("…");
        Actions->addWidget(Browse);
        connect(Browse,&QToolButton::clicked,this,[this]{
            auto Root=QFileDialog::getExistingDirectory(this,tr("목적지 루트 추가"),roots_->currentText(),QFileDialog::ShowDirsOnly|QFileDialog::DontResolveSymlinks);
            if (Root.isEmpty()) return;
            if (roots_->findText(Root)<0) roots_->addItem(Root);
            roots_->setCurrentText(Root);
        });
        auto* Mask=new fm::ui::MaskEdit;
        pattern_=Mask;
        pattern_->setObjectName("hc.rule.pattern");
        Actions->addWidget(pattern_,1);
        auto* Tokens=new QToolButton;
        Tokens->setText("[ ]");
        Tokens->setToolTip(tr("경로 토큰"));
        auto* Palette=new fm::ui::TokenPalette(this);
        Palette->setWindowFlags(Qt::Popup);
        fm::ui::InputPopup::install(Palette);
        QList<fm::ui::MaskEdit::Completion> Suggestions;
        QList<fm::ui::TokenPalette::Item> Items;
        for (const auto& Key : QStringList{"name","ext","yyyy","MM","albumArtist|artist","album","track:00","title","year","video.show","video.season","video.episode"}) {
            Suggestions.append({Key,caption(Key),tr("경로")});
            Items.append({Key,"["+Key+"]",caption(Key),tr("경로")});
        }
        Mask->setCompletions(Suggestions);
        Mask->setTokenBackground(QColor(144,92,230,55));
        connect(Mask,&QLineEdit::textChanged,this,[Mask](const QString& Text){
            static const QRegularExpression Token(R"(\[[^\]]+\]|\{[^\}]+\})");
            auto It=Token.globalMatch(Text);
            QList<fm::ui::MaskEdit::Span> Spans;
            while (It.hasNext()) {
                const auto M=It.next();
                Spans.append({int(M.capturedStart()),int(M.capturedLength()),fm::ui::RenameTone::Meta});
            }
            Mask->setSpans(Spans);
        });
        Palette->setItems(Items);
        connect(Tokens,&QToolButton::clicked,this,[Tokens,Palette]{
            Palette->move(Tokens->mapToGlobal(QPoint(-320,Tokens->height())));
            Palette->show();
            Palette->filterEdit()->setFocus();
        });
        connect(Palette,&fm::ui::TokenPalette::insertRequested,this,[Palette,Mask](QString Body,bool Raw,bool Stay){
            Mask->insertToken(Body,Raw);
            if (!Stay) Palette->hide();
        });
        Actions->addWidget(Tokens);
        tag_=new QLineEdit;
        tag_->setPlaceholderText(tr("태그 키"));
        value_=new QLineEdit;
        value_->setPlaceholderText(tr("새 값"));
        Actions->addWidget(tag_);
        Actions->addWidget(value_);
        Form->addRow(tr("동작"),Actions);
        auto* Exceptions=new QHBoxLayout;
        conflict_=new QComboBox;
        conflict_->addItem(tr("충돌: 이름 뒤에 번호"),"number");
        conflict_->addItem(tr("충돌: 동일 내용이면 휴지통"),"recycleIdentical");
        conflict_->addItem(tr("충돌: 건너뜀"),"skip");
        conflict_->addItem(tr("충돌: 덮어쓰기"),"replace");
        missing_=new QComboBox;
        missing_->addItems({tr("태그 부족: 건너뛰고 보고"),tr("태그 부족: _로 대체")});
        write_=new QComboBox;
        write_->addItems({tr("태그 쓰기: 하지 않음"),tr("태그 쓰기: 지정 값 쓰기")});
        for (auto* C : {conflict_,missing_,write_}) Exceptions->addWidget(C);
        Form->addRow(tr("예외"),Exceptions);
        for (auto* Field : {source_,dest_,pattern_}) hc::theme::BindCodeFont(Field);
        pages_=Strip(Stack,{});
        tabs_=new QTabWidget;
        tabs_->setObjectName("hc.rule.tabs");
        Stack->addWidget(tabs_,1);
        view_=new PlanPreview(tabs_);
        tabs_->addTab(view_,tr("미리보기"));
        code_=new QPlainTextEdit;
        code_->setReadOnly(true);
        hc::theme::BindCodeFont(code_);
        tabs_->addTab(code_,tr("생성된 스크립트"));
        log_=new QTableWidget(0,4);
        log_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        log_->verticalHeader()->hide();
        log_->setHorizontalHeaderLabels({tr("시각"),tr("실행 주체"),tr("결과"),{}});
        log_->setColumnWidth(0,165);
        log_->setColumnWidth(1,145);
        log_->setColumnWidth(3,130);
        log_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);
        tabs_->addTab(log_,tr("실행 기록"));
        tabs_->tabBar()->hide();
        for (int I=0;I<tabs_->count();++I) pages_->addTab(tabs_->tabText(I));
        connect(pages_,&QTabBar::currentChanged,tabs_,&QTabWidget::setCurrentIndex);
        connect(tabs_,&QTabWidget::currentChanged,pages_,&QTabBar::setCurrentIndex);
        auto* Bottom=new QHBoxLayout;
        Layout->addLayout(Bottom);
        status_=new QLabel;
        status_->setTextFormat(Qt::PlainText);
        status_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        Bottom->addWidget(status_,1);
        stop_=new QPushButton(tr("중지"));
        stop_->setAutoDefault(false);
        Bottom->addWidget(stop_);
        Bottom->addWidget(new QLabel(tr("시뮬레이션은 사용자 파일을 변경하지 않습니다")));
        connect(stop_,&QPushButton::clicked,this,[this]{stopSource_.request_stop();});
        connect(list_,&QListWidget::currentRowChanged,this,&RuleDialog::select);
        connect(list_,&QListWidget::itemChanged,this,[this](QListWidgetItem* Item){
            if (loading_ || !editable_) return;
            const int I=list_->row(Item);
            auto Row=data_.rows_[I].toObject();
            Row["enabled"]=Item->checkState()==Qt::Checked;
            data_.rows_[I]=Row;
            data_.lua_=data_.Generate();
            refresh();
        });
        for (auto* F : {title_,pattern_,tag_,value_}) connect(F,&QLineEdit::textChanged,this,&RuleDialog::updateRow);
        for (auto* C : {action_,missing_,conflict_,roots_}) connect(C,&QComboBox::currentIndexChanged,this,&RuleDialog::updateRow);
        for (auto* F : {source_,dest_}) connect(F,&QLineEdit::textChanged,this,&RuleDialog::refresh);
        connect(write_,&QComboBox::activated,this,[this](int On){
            if (On) action_->setCurrentIndex(action_->findData("setTags"));
            else if (action_->currentData()=="setTags") action_->setCurrentIndex(action_->findData("skip"));
        });
        load(1);
        busy(false);
        history();
    }

    void RuleDialog::load(int Index)
    {
        loading_=true;
        editable_=data_.Generated();
        for (const auto& Key : {"new","clone","remove"}) findChild<QPushButton*>("hc.rule."+QString(Key))->setEnabled(editable_);
        const auto S=data_.Spec();
        source_->setText(QDir::toNativeSeparators(S.Roots().join("; ")));
        dest_->setText(data_.scope_["destination"].toString());
        manual_->setVisible(data_.rows_.isEmpty());
        cache_->setChecked(!config_.isEmpty() && data_.scope_["cache"].toBool());
        cache_->setEnabled(!config_.isEmpty());
        list_->clear();
        for (const auto V : data_.rows_) {
            const auto R=V.toObject();
            auto* Item=new QListWidgetItem(R["title"].toString()+"\n"+caption(R["kind"].toString())+
                summary(R["fields"].toString())+" → "+action_->itemText(action_->findData(R["action"].toString()))+(R["action"]=="move" && !R["pattern"].toString().contains("{name}") && !R["pattern"].toString().contains("[name]") ? tr(" + 이름") : QString{}),list_);
            Item->setCheckState(R["enabled"].toBool()?Qt::Checked:Qt::Unchecked);
            Item->setSizeHint(QSize(0,qMax(54,list_->fontMetrics().height()*2+12)));
        }
        const bool Has=!data_.rows_.isEmpty();
        list_->parentWidget()->setVisible(Has);
        editor_->setVisible(Has);
        list_->setEnabled(editable_);
        editor_->setEnabled(editable_);
        restore_->setVisible(!editable_ && Has);
        warning_->parentWidget()->setVisible(!editable_);
        header_->parentWidget()->setVisible(Has);
        header_->setEnabled(editable_);
        warning_->setText((Has ? tr("스크립트 전용 — Lua를 직접 고쳐서 이 화면에서는 편집할 수 없습니다. 아래는 마지막으로 생성한 규칙의 요약이며, 실제로 실행되는 내용과 다를 수 있습니다.")
            : tr("스크립트 전용 — 현재 Lua 원문을 표시합니다."))+" <a href='edit'>"+tr("스크립트 편집기에서 열기")+"</a>");
        tabs_->setTabText(1,editable_?tr("생성된 스크립트"):tr("현재 스크립트"));
        pages_->setTabText(1,tabs_->tabText(1));
        if (!Has) tabs_->setCurrentIndex(1);
        loading_=false;
        list_->setCurrentRow(qMin(Index,list_->count()-1));
        refresh();
    }

    void RuleDialog::rebuildConditions()
    {
        while (auto* Item=chips_->takeAt(0)) {
            if (auto* W=Item->widget()) { W->hide(); W->deleteLater(); }
            delete Item;
        }
        auto Link=[this](QString Text) {
            auto* B=new QToolButton;
            B->setText(Text);
            B->setAutoRaise(true);
            tag::BindScreenFont(B,12);
            chips_->addWidget(B);
            return B;
        };
        for (int I=0;I<conditions_.size();++I) {
            auto C=conditions_[I].toObject();
            if (I) connect(Link(C["or"].toBool()?tr("또는"):tr("그리고")),&QToolButton::clicked,this,[this,I,C]() mutable {
                C["or"]=!C["or"].toBool();
                conditions_[I]=C;
                updateRow();
                rebuildConditions();
            });
            const auto Op=C["op"].toString(), V=C["value"].toString();
            auto* B=new fm::ui::ChipButton(Op=="eq"?caption(V):Op=="empty"?tr("비어 있음"):Op=="contains"?tr("포함 ")+V:tr("비어 있지 않음"));
            B->setGlyph(fm::ui::glyph::None);
            B->setMonospace(false);
            B->setFieldPrefix(caption(C["field"].toString()));
            B->setAutoDefault(false);
            chips_->addWidget(B);
            connect(B,&QPushButton::clicked,this,[this,I]{editCondition(I);});
        }
        connect(Link(tr("+ 조건")),&QToolButton::clicked,this,[this]{editCondition(-1);});
        chips_->addStretch();
    }

    void RuleDialog::editCondition(int Index)
    {
        if (!editable_) return;
        const auto C=Index<0?QJsonObject{}:conditions_[Index].toObject();
        QDialog Box(this,Qt::Popup);
        fm::ui::InputPopup::install(&Box);
        auto* Form=new QFormLayout(&Box);
        Form->addRow(new QLabel(QStringLiteral("▴")));
        auto* Field=new QComboBox;
        Field->addItem(tr("형식"),"kind");
        for (const auto K : {"name","ext","photo.taken","video.show","video.season","video.episode","albumArtist|artist"})
            Field->addItem(caption(K),K);
        for (const auto& Def : tag::Schema) {
            auto Key=QString::fromUtf8(Def.id_.data(),Def.id_.size());
            if (!Key.startsWith("tag.")) continue;
            Key=Key.mid(4);
            Field->addItem(caption(Key),Key);
        }
        const auto Key=C["field"].toString();
        if (!Key.isEmpty() && Field->findData(Key)<0) Field->addItem(caption(Key),Key);
        Field->setCurrentIndex(qMax(0,Field->findData(Key)));
        Form->addRow(tr("필드"),Field);
        auto* Op=new QComboBox;
        Op->addItem(tr("비어 있지 않음"),"exists");
        Op->addItem(tr("비어 있음"),"empty");
        Op->addItem(tr("같음"),"eq");
        Op->addItem(tr("포함"),"contains");
        Op->setCurrentIndex(qMax(0,Op->findData(C["op"].toString())));
        Form->addRow(tr("연산"),Op);
        auto* Value=new QComboBox;
        Value->setEditable(true);
        for (auto K : {"audio","image","video"}) Value->addItem(caption(K),K);
        Value->setCurrentText(Field->currentData()=="kind"?caption(C["value"].toString()):C["value"].toString());
        Form->addRow(tr("값"),Value);
        auto Adjust=[=] {
            const bool Kind=Field->currentData()=="kind";
            Op->setEnabled(!Kind);
            if (Kind) Op->setCurrentIndex(2);
            Value->setEnabled(Op->currentIndex()>=2);
        };
        connect(Field,&QComboBox::currentIndexChanged,&Box,Adjust);
        connect(Op,&QComboBox::currentIndexChanged,&Box,Adjust);
        Adjust();
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        auto* Remove=Buttons->addButton(tr("삭제"),QDialogButtonBox::DestructiveRole);
        Remove->setVisible(Index>=0);
        connect(Remove,&QPushButton::clicked,&Box,[&]{Box.done(2);});
        connect(Buttons,&QDialogButtonBox::accepted,&Box,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Box,&QDialog::reject);
        Form->addRow(Buttons);
        if (auto* Anchor=qobject_cast<QWidget*>(sender())) {
            Box.adjustSize();
            auto At=Anchor->mapToGlobal(QPoint(0,Anchor->height()));
            const auto Screen=Anchor->screen()->availableGeometry();
            At.setX(qBound(Screen.left(),At.x(),qMax(Screen.left(),Screen.right()-Box.width())));
            if (At.y()+Box.height()>Screen.bottom()) At.setY(At.y()-Anchor->height()-Box.height());
            Box.move(At);
        }
        const int Result=Box.exec();
        if (!Result) return;
        if (Result==2) conditions_.removeAt(Index);
        else {
            const int K=Value->findText(Value->currentText());
            const auto Text=Field->currentData()=="kind" && K>=0?Value->itemData(K).toString():Value->currentText();
            const QJsonObject Next{{"field",Field->currentData().toString()},{"op",Op->currentData().toString()},{"value",Text},{"or",C["or"].toBool()}};
            if (Index<0) conditions_.append(Next);
            else conditions_[Index]=Next;
        }
        updateRow();
        rebuildConditions();
    }

    void RuleDialog::select(int Index)
    {
        if (loading_ || Index<0 || Index>=data_.rows_.size()) return;
        loading_=true;
        const auto R=data_.rows_[Index].toObject();
        title_->setText(R["title"].toString());
        header_->setTabText(0,tr("규칙 %1 · %2").arg(Index+1).arg(title_->text()));
        conditions_=R["conditions"].toArray();
        if (!R.contains("conditions")) {
            if (!R["kind"].toString().isEmpty()) conditions_.append(QJsonObject{{"field","kind"},{"op","eq"},{"value",R["kind"]}});
            for (auto K : R["fields"].toString().split(',',Qt::SkipEmptyParts)) conditions_.append(QJsonObject{{"field",K},{"op","exists"}});
        }
        rebuildConditions();
        pattern_->setText(QDir::toNativeSeparators(R["pattern"].toString()).replace('{','[').replace('}',']'));
        action_->setCurrentIndex(action_->findData(R["action"].toString()));
        missing_->setCurrentIndex(R["fallback"].toBool());
        conflict_->setCurrentIndex(qMax(0,conflict_->findData(R["conflict"].toString(data_.Spec().conflict_))));
        roots_->clear();
        for (const auto V : data_.rows_) {
            const auto Root=V.toObject()["destination"].toString(dest_->text());
            if (roots_->findText(Root)<0) roots_->addItem(Root);
        }
        roots_->setCurrentText(R["destination"].toString(dest_->text()));
        roots_->setToolTip(QDir::toNativeSeparators(roots_->currentText()));
        tag_->setText(R["tag"].toString());
        value_->setText(R["value"].toString());
        const bool Write=action_->currentData()=="setTags";
        write_->setCurrentIndex(Write);
        tag_->setVisible(Write);
        value_->setVisible(Write);
        pattern_->setVisible(!Write);
        loading_=false;
    }

    void RuleDialog::updateRow()
    {
        const int I=list_->currentRow();
        if (loading_ || !editable_ || I<0) return;
        auto R=data_.rows_[I].toObject();
        R["title"]=title_->text();
        header_->setTabText(0,tr("규칙 %1 · %2").arg(I+1).arg(title_->text()));
        R["conditions"]=conditions_;
        QStringList Fields;
        R["kind"]="";
        for (const auto V : conditions_) {
            const auto C=V.toObject();
            if (C["field"]=="kind") R["kind"]=C["value"];
            else Fields.append(C["field"].toString());
        }
        R["fields"]=Fields.join(',');
        R["action"]=action_->currentData().toString();
        R["destination"]=roots_->currentText();
        roots_->setToolTip(QDir::toNativeSeparators(roots_->currentText()));
        R["conflict"]=conflict_->currentData().toString();
        R["pattern"]=pattern_->text();
        R["fallback"]=missing_->currentIndex()!=0;
        R["tag"]=tag_->text();
        R["value"]=value_->text();
        data_.rows_[I]=R;
        const QSignalBlocker Block(list_);
        list_->item(I)->setText(title_->text()+"\n"+caption(R["kind"].toString())+summary(Fields.join(','))+" → "+action_->currentText());
        const bool Write=action_->currentData()=="setTags";
        write_->setCurrentIndex(Write);
        tag_->setVisible(Write);
        value_->setVisible(Write);
        pattern_->setVisible(!Write);
        data_.lua_=data_.Generate();
        refresh();
    }

    void RuleDialog::refresh()
    {
        if (loading_) return;
        auto& S=data_.scope_;
        S["source"]=source_->text();
        S["destination"]=dest_->text();
        S["companions"]=settings::AppSettings().CommittedObject()["options"].toObject()["companions"].toObject();
        S["cache"]=cache_->isChecked();
        code_->setPlainText(data_.lua_);
        if (plan_ || view_->findChild<QTableWidget*>()->rowCount()) {
            plan_.reset();
            view_->Show(nullptr);
            if (preview_) preview_({});
        }
        tabs_->setTabText(0,tr("미리보기"));
        pages_->setTabText(0,tabs_->tabText(0));
        run_->setEnabled(false);
        status_->setText(tr("대상 폴더를 지정하고 F5로 시뮬레이션하세요."));
    }

    void RuleDialog::reject()
    {
        if (running_) { stopSource_.request_stop(); return; }
        QDialog::reject();
    }

    void RuleDialog::busy(bool On)
    {
        running_=On;
        tools_->setEnabled(!On);
        scope_->setEnabled(!On);
        list_->setEnabled(!On && editable_);
        editor_->setEnabled(!On && editable_);
        restore_->setEnabled(!On);
        log_->setEnabled(!On);
        stop_->setVisible(On);
        if (On) stopSource_={};
    }

    void RuleDialog::simulate()
    {
        if (running_) return;
        const bool Register=std::exchange(registerAfter_,false);
        refresh();
        auto Spec=data_.Spec();
        auto Ticket=Approve(Spec,QDateTime::currentSecsSinceEpoch()+600);
        if (!Ticket.HasValue()) { status_->setText(hc::ui::ErrorText(Ticket.Failure())); return; }
        busy(true);
        tabs_->setCurrentIndex(0);
        status_->setText(tr("시뮬레이션 중…"));
        auto Opt=options_ ? options_(stopSource_.get_token()) : Options{};
        Opt.config_=config_;
        Opt.stop_=stopSource_.get_token();
        Opt.memoryOnly_=true;
        auto* Watch=new QFutureWatcher<storage::Result<Plan>>(this);
        QElapsedTimer Clock;
        Clock.start();
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Clock,Register] {
            auto Reply=Watch->result();
            Watch->deleteLater();
            busy(false);
            if (stopSource_.stop_requested()) { status_->setText(tr("중지했습니다.")); return; }
            if (!Reply.HasValue()) { status_->setText(hc::ui::ErrorText(Reply.Failure())); return; }
            plan_=std::move(Reply.Value());
            const auto Targets=view_->Show(&*plan_);
            if (preview_) preview_(Targets);
            int Extra=0;
            for (const auto& E : plan_->Items()) Extra+=E.companion_;
            const auto N=plan_->Items().size();
            tabs_->setTabText(0,tr("미리보기 %1").arg(N-Extra));
            pages_->setTabText(0,tabs_->tabText(0));
            status_->setText(N>maximum_ ? tr("%1건을 초과했습니다. 범위를 줄이세요.").arg(maximum_) :
                tr("시뮬레이션 %1초 · 파일 %2 (+ 딸린 파일 %3) · 메타 캐시 적중 %4 · 새로 읽음 %5").arg(Clock.elapsed()/1000.,0,'f',1)
                    .arg(N-Extra).arg(Extra).arg(plan_->Hits()).arg(plan_->Reads()));
            run_->setEnabled(N && N<=maximum_ && !config_.isEmpty());
            if (Register) schedule();
        });
        Watch->setFuture(QtConcurrent::run([Spec,A=Ticket.Value(),Opt]{return Simulate(Spec,A,Opt);}));
    }

    bool RuleDialog::confirm(Document& Candidate,bool Registration)
    {
        const auto Spec=Candidate.Spec();
        if (Spec.actions_.isEmpty() || (Candidate.rows_.isEmpty() && !Candidate.scope_.contains("conflict"))) {
            status_->setText(tr("… 메뉴의 범위 설정에서 허용 동작과 충돌 정책을 선택하세요."));
            return false;
        }
        QDialog Box(this);
        Box.setObjectName("hc.rule.approval");
        Box.setWindowTitle(Registration?tr("자동 실행 등록 · 승인 범위"):tr("승인 범위 확인"));
        Box.setMinimumWidth(565);
        auto* Form=new QFormLayout(&Box);
        Form->setContentsMargins(18,16,18,16);
        Form->setVerticalSpacing(12);
        auto Line=[Form](QString Key,QString Value) {
            auto* Label=new QLabel(Value);
            Label->setWordWrap(true);
            Label->setTextFormat(Qt::PlainText);
            Label->setTextInteractionFlags(Qt::TextSelectableByMouse);
            Form->addRow(Key,Label);
        };
        Line(tr("원본 루트"),QDir::toNativeSeparators(Spec.Roots().join('\n')));
        QStringList Destinations,Policies;
        auto Add=[&](const QString& Name,const QString& Destination,const QString& Policy){
            if (!Destinations.contains(Destination)) Destinations<<Destination;
            Policies<<Name+" · "+conflict_->itemText(conflict_->findData(Policy));
        };
        for (const auto V : Spec.routes_) {
            const auto R=V.toObject();
            if (R["enabled"].toBool()) Add(R["title"].toString().section(" — ",0,0),R["destination"].toString(),R["conflict"].toString());
        }
        if (Spec.routes_.isEmpty()) Add(tr("Lua"),Spec.destination_,Spec.conflict_);
        Line(tr("목적지 루트"),QDir::toNativeSeparators(Destinations.join('\n')));
        QStringList Counts;
        int Outside=0;
        if (plan_) for (const auto& E : plan_->Items()) Outside+=E.outside_;
        for (const auto& Key : Spec.actions_) {
            int Count=0;
            if (plan_) for (const auto& E : plan_->Items()) Count+=E.action_==Key && !E.outside_;
            Counts<<action_->itemText(action_->findData(Key))+" "+QString::number(Count);
        }
        Line(tr("허용 동작"),Counts.join(" · "));
        if (Outside) Line(tr("범위 밖"),tr("%1건 · 해당 동작에서 실행을 중지합니다.").arg(Outside));
        Line(tr("충돌 정책"),Policies.join('\n'));
        QStringList Companions;
        for (const auto K : {"move","copy","rename"}) if (Spec.companions_[K].toBool())
            Companions<<action_->itemText(action_->findData(K));
        Line(tr("딸린 파일"),Companions.isEmpty()?tr("처리하지 않음"):tr("파일 작업 설정 · ")+Companions.join(", "));
        auto* Cache=new QCheckBox(tr("메타데이터 DB 채우기 허용"));
        Cache->setChecked(Candidate.scope_["cache"].toBool());
        Form->addRow(tr("DB 채우기"),Cache);
        Line(tr("만료"),Registration?tr("등록 해제 또는 승인 범위·스크립트 변경 시"):tr("승인 후 10분 이내 · 한 번만 실행"));
        auto* Buttons=new QDialogButtonBox;
        auto* Yes=Buttons->addButton(Registration?tr("승인하고 등록"):tr("승인하고 실행"),QDialogButtonBox::AcceptRole);
        Yes->setAutoDefault(false);
        Buttons->addButton(tr("취소"),QDialogButtonBox::RejectRole)->setDefault(true);
        connect(Buttons,&QDialogButtonBox::accepted,&Box,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Box,&QDialog::reject);
        Form->addRow(Buttons);
        Box.resize(565,Form->sizeHint().height());
        if (Box.exec()!=QDialog::Accepted) return false;
        Candidate.scope_["cache"]=Cache->isChecked();
        cache_->setChecked(Cache->isChecked());
        return true;
    }

    void RuleDialog::execute(QString Reverse)
    {
        if (running_ || (Reverse.isEmpty() && !plan_)) return;
        const bool Back=!Reverse.isEmpty();
        if (Back) {
            if (hc::ui::MessageDialog::question(this,tr("계획 확인"),tr("이 실행을 되돌릴까요?"),
                QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        } else if (!confirm(data_,false)) return;
        busy(true);
        run_->setEnabled(false);
        status_->setText(tr("처리 중…"));
        auto Jobs=operations::FileJobService::Acquire(operations::FileJobService::Events(),true,true,2);
        auto* Watch=new QFutureWatcher<Report>(this);
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Back] {
            const auto R=Watch->result();
            Watch->deleteLater();
            busy(false);
            if (!Back && plan_) view_->Show(&*plan_,&R);
            if (preview_) preview_({});
            plan_.reset();
            int Done=0;
            for (const auto& O : R.rows_) Done+=O.completed_;
            status_->setText(tr("완료 %1 · 보류 및 건너뜀 %2  %3").arg(Done).arg(R.rows_.size()-Done).arg(R.error_));
            history();
        });
        auto Opt=options_ ? options_(stopSource_.get_token()) : Options{};
        Opt.stop_=stopSource_.get_token();
        Opt.config_=config_;
        Opt.memoryOnly_=!cache_->isChecked();
        Watch->setFuture(QtConcurrent::run([Jobs,Work=plan_,Reverse,Back,Name=name_,Spec=data_.Spec(),Opt,
            Run=Execution{config_,stopSource_.get_token(),{},true,maximum_}]() mutable {
            Report R;
            if (Back) R=Undo(*Jobs,Reverse,Run);
            else {
                auto A=Approve(Spec,QDateTime::currentSecsSinceEpoch()+600);
                if (!A.HasValue()) return Report{Work->Run(),"rule-approval"};
                if (!Opt.memoryOnly_ || Spec.definition_!=Work->Spec().definition_) {
                    const auto Approved=Simulate(Spec,A.Value(),Opt);
                    if (!Approved.HasValue() || !Work->SameRows(Approved.Value())) return Report{Work->Run(),"rule-stale"};
                    Work=Approved.Value();
                }
                R=Execute(*Jobs,*Work,Work->Hash(),Run);
            }
            if (!RecordRun(Run.config_,Name,QObject::tr("사용자 · HC"),R,Back)) R.error_="rule-history";
            return R;
        }));
    }

    void RuleDialog::history()
    {
        log_->setRowCount(0);
        const auto Runs=History(config_,retention_);
        QSet<QString> Reversed;
        for (const auto V : Runs) {
            const auto J=V.toObject();
            if (J["undo"].toBool() && !J["held"].toInt()) Reversed.insert(J["undoOf"].toString());
        }
        for (auto V : Runs) {
            const auto J=V.toObject();
            if (J["name"].toString()!=name_) continue;
            const int I=log_->rowCount();
            log_->insertRow(I);
            log_->setItem(I,0,new QTableWidgetItem(QDateTime::fromSecsSinceEpoch(J["time"].toInteger()).toString("yyyy-MM-dd HH:mm")));
            log_->setItem(I,1,new QTableWidgetItem(J["actor"].toString()));
            log_->setItem(I,2,new QTableWidgetItem(tr("%1 %2 · 건너뜀 %3 · 확인 대기 %4").arg(J["undo"].toBool()?tr("되돌림"):tr("완료"))
                .arg(J["done"].toInt()).arg(J["skip"].toInt()).arg(J["held"].toInt())));
            if (J["undo"].toBool()) continue;
            const bool Held=J["held"].toInt()>0;
            auto* Link=new QLabel;
            Link->setAlignment(Qt::AlignCenter);
            log_->setCellWidget(I,3,Link);
            if (!Held && Reversed.contains(J["run"].toString())) {
                Link->setText(tr("되돌림됨"));
                Link->setEnabled(false);
                continue;
            }
            if (!Held && !J["done"].toInt()) continue;
            const auto Text=Held?tr("확인할 항목 열기 %1").arg(J["held"].toInt()):tr("되돌리기");
            Link->setText("<a href='run'>"+Text+"</a>");
            connect(Link,&QLabel::linkActivated,this,[this,J] {
                if (J["held"].toInt()) {
                    QStringList Notes;
                    if (J["cancelled"].toBool()) Notes<<tr("실행 중단");
                    if (!J["error"].toString().isEmpty()) Notes<<J["error"].toString();
                    for (auto Issue : J["issues"].toArray()) Notes<<tr("%1행 · %2").arg(Issue.toObject()["row"].toInt()+1).arg(Issue.toObject()["reason"].toString());
                    hc::ui::MessageDialog::information(this,tr("확인 대기 · 다시 시뮬레이션하세요"),Notes.join('\n'));
                    return;
                }
                execute(J["run"].toString());
            });
        }
    }

    void RuleDialog::schedule()
    {
        QDialog Box(this);
        Box.setWindowTitle(tr("자동 실행 등록"));
        auto* Form=new QFormLayout(&Box);
        auto* Mode=new QComboBox;
        Mode->addItem(tr("수동"),"manual");
        Mode->addItem(tr("매일"),"daily");
        Mode->addItem(tr("매주"),"weekly");
        Mode->addItem(tr("간격"),"interval");
        const auto Old=data_.schedule_;
        Mode->setCurrentIndex(qMax(0,Mode->findData(Old["mode"].toString())));
        Form->addRow(tr("일정"),Mode);
        auto* Day=new QComboBox;
        for (auto C : tr("월화수목금토일")) Day->addItem(QString(C));
        Day->setCurrentIndex(Old["day"].toInt(1)-1);
        Form->addRow(tr("요일"),Day);
        auto* Time=new QTimeEdit(QTime::fromString(Old["time"].toString("09:30"),"HH:mm"));
        Time->setDisplayFormat("HH:mm");
        Form->addRow(tr("시각"),Time);
        auto Number=[&](QString Key,QString Label) {
            auto* V=new QSpinBox;
            V->setRange(1,1440);
            V->setValue(Old[Key].toInt(5));
            Form->addRow(Label,V);
            return V;
        };
        auto* Interval=Number("minutes",tr("간격(분)"));
        auto* Watch=new QCheckBox(tr("원본 폴더 변경 시"));
        Watch->setChecked(Old["watch"].toBool());
        Form->addRow(Watch);
        auto* Delay=Number("delay",tr("모아서 실행(분)"));
        auto* Jobs=new QCheckBox(tr("파일 작업 완료 시"));
        Jobs->setChecked(Old["jobs"].toBool());
        Form->addRow(Jobs);
        auto* Details=new QLabel(tr("저장하기 전에 승인 범위를 확인합니다."));
        Details->setTextFormat(Qt::PlainText);
        Details->setWordWrap(true);
        Form->addRow(Details);
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
        Form->addRow(Buttons);
        connect(Buttons,&QDialogButtonBox::accepted,&Box,&QDialog::accept);
        connect(Buttons,&QDialogButtonBox::rejected,&Box,&QDialog::reject);
        if (!Box.exec()) return;
        auto D=data_;
        D.schedule_={{"mode",Mode->currentData().toString()},{"day",Day->currentIndex()+1},{"time",Time->time().toString("HH:mm")},
            {"minutes",Interval->value()},{"watch",Watch->isChecked()},{"delay",Delay->value()},{"jobs",Jobs->isChecked()}};
        const bool Register=Mode->currentIndex() || Watch->isChecked() || Jobs->isChecked();
        if (Register && !plan_) {
            status_->setText(tr("등록하려면 먼저 시뮬레이션으로 계획을 확인하세요."));
            return;
        }
        if (Register && !confirm(D,true)) return;
        auto Spec=D.Spec();
        QByteArray Proof;
        if (Mode->currentIndex() || Watch->isChecked() || Jobs->isChecked()) {
            auto A=Approve(Spec,253402300799LL);
            if (!A.HasValue()) { status_->setText(hc::ui::ErrorText(A.Failure())); return; }
            Proof=hc::system::ProtectUserData(A.Value().hash_);
            if (Proof.isEmpty()) { status_->setText(tr("사용자 승인을 저장할 수 없습니다.")); return; }
        }
        if (!save_ || !save_(D,Proof)) { status_->setText(tr("등록하지 못했습니다.")); return; }
        data_=D;
        refresh();
        status_->setText(tr("저장했습니다. ")+D.Subtitle());
    }
}
