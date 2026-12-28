#include "stdafx.h"
#include "tagDetailView.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "lyricsPage.hpp"
#include "tagLookupDialog.hpp"
#include "tagFont.hpp"
#include "workInfoDialog.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/Button.h>
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"
#include "UniqueLibs/meta/tagEngines.hpp"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QTableWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QFormLayout>
#include <QDialogButtonBox>
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include <fmwidgets/Label.h>
#include <fmwidgets/Menu.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/SegmentedControl.h>
#include "UniqueLibs/areaFontBinding.hpp"
#include <fmstyle/StylePaint.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagDetailView, "hc.tag.tagDetailView")

namespace hc::tag
{
    using namespace fm::ui;

    TagDetailView::TagDetailView(TagView* Source,QWidget* Parent)
        : CViewT(Parent), source_(Source)
    {
        setObjectName("tagDetail");
        auto* Save=new QShortcut(QKeySequence::fromString(hc::defaults::edit::Shortcut("file.save"),QKeySequence::PortableText),this);
        Save->setContext(Qt::WidgetWithChildrenShortcut);
        connect(Save,&QShortcut::activated,Source,&TagView::Save);
        viewMode_=VM_DETAIL;
        useListBackground();
        auto* Root=new QVBoxLayout(this);
        root_=Root;
        Root->setContentsMargins(4,3,4,3);
        auto* Header=new QHBoxLayout;
        header_=Header;
        auto* Title=new ScreenLabel(tr("태그 상세"),Label::SectionTitle);
        title_=Title;
        Title->setTextFormat(Qt::PlainText);
        Title->setElideMode(Qt::ElideMiddle);
        count_=new Label({},Label::Meta);
        // 닫기: 테두리 있는 24 × 24 아이콘 단추. 테두리 없는 X 는 글자처럼 보여 단추인 줄 알기 어렵다.
        auto* Close=new Button;
        Close->setObjectName("tagDetailClose");
        Close->setGlyph(glyph::Close);
        Close->setCompact(true);
        Close->setFixedSize(24,24);
        Close->setToolTip(tr("태그 상세 닫기"));
        Close->setAccessibleName(tr("태그 상세 닫기"));
        Header->addWidget(Title);
        Header->addWidget(count_,1);
        Header->addWidget(Close);
        Root->addLayout(Header);
        auto* Pages=new QStackedWidget;
        Pages->setObjectName("tagDetailPages");
        pages_=Pages;
        form_=new TagForm(Source->Model(),true,Pages);
        Pages->addWidget(form_);
        auto* Artwork=new QWidget;
        auto* Layout=new QVBoxLayout(Artwork);
        art_=new QLabel;
        art_->setAlignment(Qt::AlignCenter);
        auto* Edit=new Button(tr("추가 · 바꾸기 · 삭제…"));
        auto* Extract=new Button(tr("추출…"));
        Layout->addWidget(art_,1);
        Layout->addWidget(Edit);
        Layout->addWidget(Extract);
        Pages->addWidget(Artwork);
        auto* Native=new QWidget;
        auto* Stack=new QVBoxLayout(Native);
        raw_=new QTableWidget(0,4);
        raw_->setObjectName("tagRaw");
        raw_->setHorizontalHeaderLabels({tr("키"),tr("값"),tr("쓰기"),tr("이유")});
        raw_->setSelectionBehavior(QAbstractItemView::SelectRows);
        raw_->setSelectionMode(QAbstractItemView::SingleSelection);
        raw_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        raw_->verticalHeader()->hide();
        raw_->verticalHeader()->setMinimumSectionSize(20);
        raw_->verticalHeader()->setDefaultSectionSize(24);
        raw_->horizontalHeader()->setStretchLastSection(false);
        raw_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);
        raw_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        raw_->setWordWrap(false);
        raw_->setFont(hc::theme::CodeFont());
        raw_->verticalHeader()->setDefaultSectionSize(qMax(24,raw_->fontMetrics().height()+10));
        Stack->addWidget(raw_);
        auto* Bar=new QHBoxLayout;
        auto* Add=new Button(tr("+ 사용자 정의 필드 (MOOD, REPLAYGAIN_* …)"));
        Add->setRole(Button::Link);
        auto* Modify=new Button(tr("편집"));
        auto* Delete=new Button(tr("삭제"));
        Bar->addWidget(Add);
        Bar->addStretch();
        Bar->addWidget(Modify);
        Bar->addWidget(Delete);
        Stack->addLayout(Bar);
        Pages->addWidget(Native);
        auto* Check=new QFutureWatcher<bool>(this);
        connect(Check,&QFutureWatcherBase::finished,this,[this,Check] {
            exif_=Check->result();
            Check->deleteLater();
            refreshRaw();
        });
        Check->setFuture(QtConcurrent::run([]{return bool(meta::AcquireEngine(meta::BundledEngine::ExifTool));}));
        connect(Add,&Button::clicked,this,[this]{editRaw(true);});
        connect(form_,&TagForm::addRaw,this,[this]{editRaw(true);});
        connect(Modify,&Button::clicked,this,[this]{editRaw(false);});
        connect(raw_,&QTableWidget::cellActivated,this,[this]{editRaw(false);});
        connect(Delete,&Button::clicked,this,[this]{editRaw(false,true);});
        Modify->setEnabled(false);
        Delete->setEnabled(false);
        connect(raw_,&QTableWidget::itemSelectionChanged,this,[this,Modify,Delete] {
            const auto* Status=raw_->item(raw_->currentRow(),3);
            Modify->setEnabled(Status && Status->text().isEmpty());
            Delete->setEnabled(Modify->isEnabled());
        });
        technical_=new QPlainTextEdit;
        technical_->setReadOnly(true);
        Pages->addWidget(technical_);
        lyrics_=new LyricsPage(Source,Pages);
        Pages->addWidget(lyrics_);
        hc::theme::BindCodeFont(technical_);
        hc::theme::BindCodeFont(raw_);
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,[this] {
            raw_->verticalHeader()->setDefaultSectionSize(qMax(24,raw_->fontMetrics().height()+10));
        });
        auto* Online=new QStackedWidget;
        auto* Match=new TagLookupDialog(Source,Online);
        auto* Works=new WorkInfoDialog(Source,Online);
        Online->addWidget(Match);
        Online->addWidget(Works);
        Pages->addWidget(Online);
        auto* Selector=new SegmentedControl({tr("태그"),tr("아트워크"),tr("원본"),tr("기술"),tr("가사"),tr("매칭")});
        Selector->setObjectName("tagDetailTabs");
        tabs_=Selector;
        connect(Pages,&QStackedWidget::currentChanged,this,&TagDetailView::showTabs);
        connect(form_,&TagForm::moreRequested,this,&TagDetailView::moreMenu);
        Selector->setSegmentSize(SegmentedControl::Compact);
        Selector->setCurrentIndex(0);
        Root->addWidget(Selector);
        Root->addWidget(Pages,1);
        connect(Selector,&SegmentedControl::currentIndexChanged,Pages,&QStackedWidget::setCurrentIndex);

        const auto Status=[this,Online,Pages,Match,Works] {
            hint_=Pages->currentWidget()!=Online ? QString() :
                Online->currentWidget()==Works ? Works->StatusHint() : Match->StatusHint();
            emit statusChanged();
        };
        connect(Pages,&QStackedWidget::currentChanged,this,Status);
        connect(Online,&QStackedWidget::currentChanged,this,Status);
        connect(Match,&TagLookupDialog::statusChanged,this,Status);
        connect(Works,&WorkInfoDialog::statusChanged,this,Status);
        const auto UpdateTabs=[this,Selector,Online,Works] {
            const auto* Focus=QApplication::focusWidget();
            const bool Editing=Focus && isAncestorOf(Focus);
            auto Names=Selector->items();
            if (Online->currentWidget()==Works) Names[5]=tr("작품 정보");
            for (int I=0;I<Names.size();++I) {
                auto* Tab=Selector->button(I);
                Tab->setProperty("fm.showMnemonic",Editing);
                Tab->setText(Names[I]+(Editing ? " &"+QString::number(I+1) : QString()));
                // Alt+1..6 are dispatched by TagView even while the grid has focus.
                Tab->setShortcut({});
            }
        };
        const auto Bind=[=] {
            // An asynchronous metadata reply must not switch an explicit work lookup
            // back to matching while both media types are still selected.
            const bool Video=Source->VideoLookup() || (Online->currentWidget()==Works && !Source->Targets(Kind::Video).isEmpty());
            Online->setCurrentIndex(Video ? 1 : 0);
            UpdateTabs();
            Match->Bind();
            Works->Bind();
        };
        connect(Pages,&QStackedWidget::currentChanged,Online,[Bind](int I){if (I==5) Bind();});
        connect(Source,&TagView::selectionChanged,Online,Bind);
        connect(Source,&TagView::lookupRequested,this,[=](bool Video) {
            Selector->setCurrentIndex(5);
            Online->setCurrentIndex(Video ? 1 : 0);
            UpdateTabs();
        });
        Bind();
        connect(Close,&Button::clicked,this,&TagDetailView::closeRequested);
        connect(Edit,&Button::clicked,Source,&TagView::ArtworkMenu);
        connect(Extract,&Button::clicked,this,[this]{if (source_) source_->ExtractArt();});
        connect(Source,&TagView::tabRequested,this,[this,Selector,Pages](int Tab,bool Focus) {
            Selector->setCurrentIndex(Tab);
            if (!Focus) return;
            if (Tab==0) form_->FocusFirst();
            else Selector->button(Tab)->setFocus(Qt::OtherFocusReason);
        });
        connect(Source,&TagView::selectionChanged,this,&TagDetailView::refresh);
        connect(Source,&TagView::closed,this,&TagDetailView::closeRequested);
        connect(Source,&QObject::destroyed,this,[this] {
            if (source_) source_.clear();
            emit closeRequested();
        });
        connect(qApp,&QApplication::focusChanged,this,[this,UpdateTabs](QWidget*,QWidget* Current) {
            UpdateTabs();
            if (Current && isAncestorOf(Current)) emit sig_NotifyViewActivated();
        });
        Source->BindForm(form_);
        Source->SetDetail(true);
        refresh();
    }

    void TagDetailView::refreshRaw()
    {
        if (!source_) return;
        const auto Rows=source_->Targets();
        raw_->setRowCount(0);
        QMap<QString,QList<int>> Groups;
        QSet<QString> Keys;
        for (int I : Rows) {
            const auto& R=source_->Model()->Row(I);
            Groups[RawScheme(R.extension_)].append(I);
            for (const auto* Map : {&R.original_.fields_,&R.pending_})
                for (auto It=Map->cbegin();It!=Map->cend();++It)
                    if (It.key().startsWith("tag.raw.")) Keys.insert(It.key());
        }
        auto Sorted=Keys.values();
        Sorted.sort();
        for (const auto& Id : Sorted) {
            const auto Key=ParseRawId(Id);
            if (!Key) continue;
            const auto Targets=Groups.value(Key->scheme_);
            auto Issue=RawIssue(source_->Model()->Row(Targets.isEmpty() ? Rows.first() : Targets.first()).extension_,*Key);
            if (Key->scheme_=="xmp" && !exif_ && Issue.isEmpty()) Issue=tr("내장 ExifTool 확인이 필요합니다.");
            QString Value;
            bool First=true;
            for (int I : (Targets.isEmpty() ? Rows : Targets)) {
                const auto& R=source_->Model()->Row(I);
                if (!Targets.isEmpty() && (!R.detailed_ || R.original_.truncated_)) Issue=tr("전체 값을 읽을 수 없습니다.");
                if (!Targets.isEmpty() && !R.original_.fields_.contains(Id) && !R.pending_.contains(Id)) {
                    if (Targets.size()>1) Value=tr("<여러 값 유지>");
                    First=false;
                    continue;
                }
                if (!R.original_.fields_.contains(Id) && !R.pending_.contains(Id)) continue;
                const auto Text=R.Value(Id).isEmpty() ? tr("<비움>") : FieldText(Id,R.Value(Id));
                Value=First || Value==Text ? Text : tr("<여러 값 유지>");
                First=false;
            }
            const int Row=raw_->rowCount();
            raw_->insertRow(Row);
            int Col=0;
            for (const auto& Text : {Caption(Id),Value,Issue.isEmpty() ? tr("%1 / %2개").arg(Targets.size()).arg(Rows.size()) : tr("읽기 전용"),Issue}) {
                auto* Item=new QTableWidgetItem(Text);
                Item->setToolTip(Text);
                if (Col==3 && !Issue.isEmpty() && Key->scheme_=="hc") Item->setText(tr("기술 정보"));
                Item->setData(Qt::UserRole,Id);
                raw_->setItem(Row,Col++,Item);
            }
        }
        raw_->resizeColumnToContents(0);
        raw_->setColumnWidth(0,qBound(115,raw_->columnWidth(0),210));
        raw_->setColumnWidth(3,105);
    }

    void TagDetailView::editRaw(bool Create,bool Remove)
    {
        if (!source_ || !form_->Valid()) return;
        const auto Rows=source_->Targets();
        const auto* Item=raw_->item(raw_->currentRow(),0);
        if (!Create && (!Item || !raw_->item(raw_->currentRow(),3)->text().isEmpty())) return;
        const auto Id=Create ? QString() : Item->data(Qt::UserRole).toString();
        const auto Key=ParseRawId(Id);
        QMap<QString,QList<int>> Groups;
        for (int I : Rows) {
            const auto& R=source_->Model()->Row(I);
            const auto S=RawScheme(R.extension_);
            if (!S.isEmpty() && (!Key || Key->scheme_==S)) Groups[S].append(I);
        }
        QDialog Dialog(this);
        Dialog.setObjectName("tagRawEdit");
        Dialog.setWindowFlag(Qt::WindowTitleHint);
        Dialog.setWindowTitle(Create ? tr("사용자 정의 필드") : Remove ? tr("원본 키 삭제") : tr("원본 값 편집"));
        Dialog.setMinimumWidth(410);
        auto* Form=new QFormLayout(&Dialog);
        auto* Heading=new QLabel(Dialog.windowTitle());
        Heading->setFont(fm::style::pixelFont(font(),14,QFont::DemiBold));
        Form->addRow(Heading);
        auto* Scheme=new QComboBox;
        for (auto It=Groups.cbegin();It!=Groups.cend();++It)
            Scheme->addItem(tr("%1 · %2 / %3개 파일").arg(It.key()).arg(It.value().size()).arg(Rows.size()),It.key());
        auto* Name=new QLineEdit(Key ? RawName(*Key) : QString());
        Name->setObjectName("tagRawName");
        Name->setReadOnly(!Create);
        auto* Value=new QLineEdit;
        Value->setObjectName("tagRawValue");
        if (Key) {
            const auto& Targets=Groups[Key->scheme_];
            if (Targets.isEmpty()) return;
            const auto Initial=source_->Model()->Row(Targets.first()).Value(Id);
            if (std::all_of(Targets.cbegin(),Targets.cend(),[&](int I){return source_->Model()->Row(I).Value(Id)==Initial;}))
                Value->setText(FieldText(Id,Initial));
            else Value->setPlaceholderText(tr("<여러 값 유지>"));
        }
        Value->setReadOnly(Remove);
        Form->addRow(tr("체계"),Scheme);
        Form->addRow(tr("키"),Name);
        Form->addRow(tr("값"),Value);
        auto* Reason=new QLabel;
        Reason->setWordWrap(true);
        Reason->setTextFormat(Qt::PlainText);
        Form->addRow(Reason);
        auto* Buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("확인"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
        Form->addRow(Buttons);
        connect(Buttons,&QDialogButtonBox::rejected,&Dialog,&QDialog::reject);
        const auto Update=[&] {
            const auto S=Scheme->currentData().toString();
            const auto Targets=Groups.value(S);
            const auto Native=Key.value_or(UserKey(S,Name->text()));
            const auto Field=RawId(Native);
            QString Error;
            if (!source_ || Targets.isEmpty() || Rows!=source_->Targets()) Error=tr("편집할 수 있는 파일을 선택하세요.");
            else {
                Error=RawIssue(source_->Model()->Row(Targets.first()).extension_,Native);
                if (Error.isEmpty() && S=="xmp" && !exif_) Error=tr("내장 ExifTool 확인이 필요합니다.");
                if (Error.isEmpty() && Create) for (int I : Targets) {
                    const auto& R=source_->Model()->Row(I);
                    if (R.original_.fields_.contains(Field) || R.pending_.contains(Field)) Error=tr("이미 있는 키입니다. 원본 탭에서 편집하세요.");
                }
                if (Error.isEmpty() && !Remove && !ParseField(Field,Value->text())) Error=tr("올바른 값을 입력하세요. 지우려면 삭제를 선택하세요.");
            }
            Reason->setText(Error.isEmpty() ? Caption(Field) : Error);
            Buttons->button(QDialogButtonBox::Ok)->setEnabled(Error.isEmpty());
        };
        connect(Scheme,&QComboBox::currentIndexChanged,&Dialog,Update);
        connect(Name,&QLineEdit::textChanged,&Dialog,Update);
        connect(Value,&QLineEdit::textChanged,&Dialog,Update);
        connect(Buttons,&QDialogButtonBox::accepted,&Dialog,&QDialog::accept);
        Update();
        if (Dialog.exec()!=QDialog::Accepted || !source_ || Rows!=source_->Targets()) return;
        const auto S=Scheme->currentData().toString();
        const auto Field=RawId(Key.value_or(UserKey(S,Name->text())));
        const auto New=Remove ? std::optional<Values>(Values{}) : ParseField(Field,Value->text());
        if (!New || !source_->Model()->Apply(Groups.value(S),{{Field,*New}})) {
            hc::ui::MessageDialog::warning(this,tr("원본"),tr("선택한 파일의 전체 태그를 읽은 뒤 다시 시도하세요."));
            return;
        }
        refreshRaw();
    }

    QString TagDetailView::Formats() const
    {
        QStringList Formats;
        if (source_) for (int I : source_->Targets()) {
            const auto Text=source_->Model()->Row(I).TagFormat();
            if (!Text.isEmpty() && !Formats.contains(Text)) Formats.append(Text);
        }
        return Formats.join(" · ");
    }

    void TagDetailView::ShowSource()
    {
        if (!source_) return;
        if (pane_) {
            const auto Rows=source_->Selected();
            title_->setText(Rows.size()==1 ? source_->Model()->Row(Rows.first()).name_ : tr("선택 %1개").arg(Rows.size()));
            count_->setText(tr("태그 상세"));
            return;
        }
        title_->setText(tr("태그 상세"));
        count_->setText((source_->property("fromLeft").toBool() ? tr("· 왼쪽 패널의 선택 %1개") :
            tr("· 오른쪽 패널의 선택 %1개")).arg(source_->Selected().size()));
    }

    void TagDetailView::SetPane(bool On)
    {
        if (pane_==On) return;
        pane_=On;
        root_->setContentsMargins(On ? QMargins() : QMargins(4,3,4,3));
        root_->setSpacing(On ? 0 : style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing));
        header_->setContentsMargins(On ? QMargins(16,8,12,8) : QMargins());
        header_->setSpacing(On ? 8 : 6);
        // 이름이 짧으면 '태그 상세'가 바로 옆에 붙고, 길면 이름이 줄어든다.
        header_->setStretch(0,0);
        title_->setTextRole(Label::SectionTitle);
        title_->SetScreenFont(On ? 16 : 0,QFont::Bold);
        form_->SetPane(On);
        showTabs();
        ShowSource();
        if (source_) source_->ShowArtwork();
    }

    void TagDetailView::showTabs()
    {
        tabs_->setVisible(!pane_ || pages_->currentIndex()!=0);
        const int Side=pane_ && pages_->currentIndex()!=0 ? 16 : 0;
        pages_->setContentsMargins(Side,Side/2,Side,Side/2);
    }

    // 탭 줄을 감춘 상세 칸에서 나머지 필드와 다른 쪽으로 가는 길.
    void TagDetailView::moreMenu()
    {
        fm::ui::Menu Menu(window());
        Menu.setObjectName("tagDetailMore");
        auto* All=Menu.addAction(tr("모든 필드"));
        All->setCheckable(true);
        All->setChecked(form_->Extended());
        connect(All,&QAction::toggled,form_,&TagForm::SetExtended);
        Menu.addAction(tr("사용자 정의 필드 추가…"),this,[this]{editRaw(true);});
        Menu.addSeparator();
        const auto Names=tabs_->items();
        for (int I=1;I<Names.size();++I)
            Menu.addAction(Names[I]+"\tAlt+"+QString::number(I+1),tabs_,[this,I]{tabs_->setCurrentIndex(I);});
        auto* From=form_->MoreButton();
        Menu.exec(From->mapToGlobal(QPoint(0,From->height())));
    }

    void TagDetailView::refresh()
    {
        if (!source_) return;
        const auto Rows=source_->Targets();
        const auto G=++generation_;
        ShowSource();
        raw_->setRowCount(0);
        technical_->clear();
        lyrics_->Bind();
        art_->clear();
        if (Rows.isEmpty()) return;
        QTimer::singleShot(0,this,[this,G,Rows] {
            if (!source_ || generation_!=G) return;
            const auto& R=source_->Model()->Row(Rows.first());
            auto Keys=R.original_.fields_.keys();
            Keys.sort();
            QStringList Tech;
            for (const auto& K : Keys) {
                const auto Text=Strings(R.original_.fields_.value(K)).join(" · ");
                if (K.startsWith("tag.raw.")) continue;
                if (auto* F=Definition(K); F && F->technical_) Tech.append(Caption(K)+"   "+Text);
            }
            refreshRaw();
            technical_->setPlainText(Tech.join('\n'));
            const auto Art=R.Value("tag.artwork");
            if (Art.isEmpty()) { art_->setText(tr("저장된 표지가 없습니다.")); return; }
            const auto Ref=std::get<meta::BinaryRef>(Art.first().value_);
            const auto Image=QImage::fromData(R.images_.value(Ref.sha256_),Ref.mime_=="image/png" ? "png" : "jpeg");
            art_->setPixmap(QPixmap::fromImage(Image.scaled(256,256,Qt::KeepAspectRatio,Qt::SmoothTransformation)));
        });
    }

    void TagDetailView::EnsureKeyboardFocusOnView() const { if (source_) source_->FocusEditor(); }
    void TagDetailView::ApplyColorScheme(const TyColorScheme& Colors)
    {
        setFont(Colors.Dialog_Font);
        if (pane_) title_->SetScreenFont(16,QFont::Bold);
        raw_->setFont(hc::theme::CodeFont());
        raw_->verticalHeader()->setDefaultSectionSize(qMax(24,raw_->fontMetrics().height()+10));
        technical_->setFont(hc::theme::CodeFont());
    }
    void TagDetailView::CloseView()
    {
        ++generation_;
        if (source_) {
            disconnect(source_,nullptr,this,nullptr);
            source_->SetDetail(false);
            source_->EnsureKeyboardFocusOnView();
            source_.clear();
        }
    }
}

QJsonObject hc::tag::TagDetailView::CaptureView() const
{
    return {{"kind","tag"},{"tab",pages_->currentIndex()}};
}

void hc::tag::TagDetailView::RestoreView(const QJsonObject& State)
{
    const int Tab=State["tab"].toInt();
    if (Tab>=0 && Tab<pages_->count()) tabs_->setCurrentIndex(Tab);
}
