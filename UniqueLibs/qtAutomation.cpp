#include "qtAutomation.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "automation/scriptEditor.hpp"
#include "automation/ruleDialog.hpp"
#include "automation/planExecutor.hpp"
#include "jobs/fileJobService.hpp"
#include "meta/metaService.hpp"
#include <QtWidgets>
#include <QtConcurrent/QtConcurrentRun>
#include "UniqueLibs/areaFontBinding.hpp"
#include <fmstyle/StylePaint.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Menu.h>
#include "UniqueLibs/menuIcons.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "tag/tagFont.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include <QCheckBox>
#include "commandUiConfig.hpp"
#include <QDynamicPropertyChangeEvent>
#include "commonLibs/scripting/scriptExecution.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QAction>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include "settings/appSettings.hpp"
#include "qtDialogFrame.hpp"
#include <QToolBar>

namespace hc::automation {
namespace {
class ScriptCardDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& Option,const QModelIndex&) const override
    {
        return {120,Option.fontMetrics.height()+QFontMetrics(fm::style::pixelFont(Option.font,11)).height()+15};
    }
    void paint(QPainter* P,const QStyleOptionViewItem& O,const QModelIndex& I) const override
    {
        using T=fm::style::Token;
        const auto& C=fm::style::ThemeManager::instance().colors();
        const bool Selected=O.state.testFlag(QStyle::State_Selected);
        const auto Box=O.rect.adjusted(1,0,-1,-1);
        P->save();
        P->setRenderHint(QPainter::Antialiasing);
        P->setBrush(C[Selected ? T::AccentSoft : T::Surface]);
        P->setPen(C[Selected ? T::Accent : T::Line]);
        P->drawRoundedRect(Box,4,4);
        const auto Lines=I.data().toString().split('\n');
        auto Area=Box.adjusted(9,5,-6,-4);
        auto Font=O.font;
        Font.setWeight(QFont::DemiBold);
        P->setFont(Font);
        P->setPen(C[T::Fg]);
        P->drawText(Area,Qt::AlignLeft|Qt::AlignTop,P->fontMetrics().elidedText(Lines.value(0),Qt::ElideMiddle,Area.width()));
        Area.setTop(Area.top()+P->fontMetrics().height()+1);
        P->setFont(fm::style::pixelFont(O.font,11));
        P->setPen(C[T::Fg2]);
        P->drawText(Area,Qt::AlignLeft|Qt::AlignTop,P->fontMetrics().elidedText(Lines.value(1),Qt::ElideRight,Area.width()));
        P->restore();
    }
};

// Use the same tab strip and focus indication as the file panels.
QFrame* scriptPane(QSplitter* Parent,QTabBar*& Tabs,const QString& Title={},QToolButton* More=nullptr)
{
    auto* Pane=new QFrame(Parent);
    Pane->setObjectName("scriptPane");
    auto* Box=new QVBoxLayout(Pane);
    Box->setContentsMargins(1,1,1,1);
    Box->setSpacing(0);
    auto* Strip=new fm::ui::PanelTabStrip(Pane);
    Strip->newTabButton()->hide();
    Tabs=Strip->tabBar();
    Tabs->setMovable(false);
    Tabs->setTabsClosable(false);
    if (!Title.isEmpty()) Tabs->addTab(Title);
    if (More) {
        More->setAutoRaise(true);
        More->setFixedSize(23,22);
        Strip->layout()->addWidget(More);
    }
    Box->addWidget(Strip);
    auto Refresh=[Pane,Strip,Tabs] {
        using T=fm::style::Token;
        const auto& C=fm::style::ThemeManager::instance().colors();
        const bool Active=Strip->isPaneActive();
        Pane->setStyleSheet(QStringLiteral("QFrame#scriptPane {background:%1; border:1px solid %2;}")
            .arg(C[T::Surface].name(),C[Active ? T::Accent : T::Line].name()));
        Tabs->setStyleSheet(QStringLiteral("QTabBar::tab{padding:4px 9px;border:1px solid transparent;color:%1;}"
            "QTabBar::tab:selected{background:%2;border:1px solid %3;border-bottom-color:%2;color:%4;font-weight:600;}")
            .arg(C[T::Fg2].name(),C[T::Surface].name(),C[T::Line].name(),C[T::Fg].name()));
    };
    QObject::connect(qApp,&QApplication::focusChanged,Pane,[Pane,Strip,Refresh](QWidget*,QWidget* Focus) {
        const bool Active=Focus && Pane->isAncestorOf(Focus);
        if (Strip->isPaneActive()!=Active) { Strip->setPaneActive(Active); Refresh(); }
    });
    QObject::connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,Pane,Refresh);
    Refresh();
    return Pane;
}

class AutomationDialog final : public QDialog {
public:
    AutomationDialog(QWidget* Parent, std::function<Host()> MakeHost, hc::settings::Repository* Settings, const QString& Id, bool Run, std::function<void()> Changed, RuleOptions Options = {})
        : QDialog(Parent), makeHost_(std::move(MakeHost)), settings_(Settings), changed_(std::move(Changed)), options_(std::move(Options)) {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName("hc.automationDialog");
        resize(1180,760);
        setWindowFlags(windowFlags()|Qt::WindowMaximizeButtonHint|Qt::WindowMinimizeButtonHint);
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(8,6,8,5);
        Layout->setSpacing(5);
        auto* Tools=new QHBoxLayout;
        Tools->setSpacing(4);
        Layout->addLayout(Tools);
        const auto Button=[&](const QString& Text,const QString& Name,const QKeySequence& Key,auto Fn) {
            auto* B=new fm::ui::Button(Text,this);
            B->setRole(fm::ui::Button::Subtle);
            B->setCompact(true);
            hc::tag::BindScreenFont(B,12);
            B->setKeyHint(Key.toString(QKeySequence::NativeText));
            B->setObjectName("hc.automation."+Name);
            B->setAutoDefault(false);
            Tools->addWidget(B);
            connect(B,&QPushButton::clicked,this,Fn);
            if (!Key.isEmpty()) connect(new QShortcut(Key,this),&QShortcut::activated,B,&QPushButton::click);
            return B;
        };
        run_=Button(tr("실행"),"run",QKeySequence("F5"),[this]{ run(); });
        static_cast<fm::ui::Button*>(run_)->setGlyph(fm::ui::glyph::Play);
        simulate_=Button(tr("시뮬레이션"),"simulate",QKeySequence("Shift+F5"),[this]{ runRule(false); });
        auto* Modes=new QButtonGroup(this);
        for (auto* B : {run_,simulate_}) {
            Modes->addButton(B);
            B->setCheckable(true);
        }
        auto Refresh=[this] {
            using T=fm::style::Token;
            const auto& C=fm::style::ThemeManager::instance().colors();
            QPixmap Icon(32,32);
            Icon.fill(Qt::transparent);
            QPainter P(&Icon);
            P.setRenderHint(QPainter::Antialiasing);
            P.scale(2,2);
            P.setPen(QPen(C[T::Warn],1.3));
            P.drawRect(QRectF(2,3,5,4));
            P.drawRect(QRectF(9,9,5,4));
            P.drawPolyline(QPolygonF{{4.5,7},{4.5,11},{9,11}});
            P.end();
            simulate_->setIcon(QIcon(Icon));
            simulate_->setIconSize(QSize(16,16));
        };
        Refresh();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,Refresh);
        stop_=Button(tr("중지"),"stop",{},[this] {
            if (execution_) execution_->Cancel();
            if (lua_) lua_->Cancel();
            update();
        });
        stop_->setEnabled(false);
        auto* Separator=new QFrame(this);
        Separator->setFrameShape(QFrame::VLine);
        Separator->setFixedHeight(18);
        Tools->addWidget(Separator);
        Button(tr("문법 검사"),"check",{},[this] {
            source_->Check();
            if (checkSource()) status(tr("문법 검사를 마쳤습니다."));
            if (!source_->Problems().isEmpty()) output_->setCurrentIndex(1);
        });
        Button(tr("API 도움말"),"help",QKeySequence("F1"),[this] { help_->show(); source_->Help(); });
        generated_=Button(tr("규칙 편집기로 열기"),"generated",{},[this]{runRule(false);});
        Tools->addStretch();
        Tools->addWidget(new QLabel(tr("실행 프로필"),this));
        language_=new QComboBox(this);
        language_->setObjectName("hc.automation.language");
        language_->addItem(tr("명령 DSL"),"dsl");
        language_->addItem(tr("수동 실행 · 30초 · 8 MiB"),"lua");
        language_->addItem(tr("규칙 실행 · 5분 · 64 MiB"),"rule");
        language_->setMinimumWidth(220);
        Tools->addWidget(language_);

        auto* Body=new QSplitter(Qt::Horizontal,this);
        Body->setChildrenCollapsible(false);
        Layout->addWidget(Body,1);
        auto* More=new QToolButton;
        More->setText("…");
        More->setToolTip(tr("저장 및 속성"));
        QTabBar* Caption=nullptr;
        auto* Left=scriptPane(Body,Caption,tr("스크립트"),More);
        auto* Library=static_cast<QVBoxLayout*>(Left->layout());
        choices_=new QListWidget(Left);
        choices_->setObjectName("hc.automation.saved");
        choices_->setContextMenuPolicy(Qt::CustomContextMenu);
        choices_->setFrameShape(QFrame::NoFrame);
        choices_->setSpacing(3);
        choices_->setItemDelegate(new ScriptCardDelegate(choices_));
        choices_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,[this]{ fitLibrary(); });
        Library->addWidget(choices_,1);
        auto* New=new fm::ui::Button(tr("+ 새 스크립트"),Left);
        New->setRole(fm::ui::Button::Link);
        New->setCompact(true);
        New->setAutoDefault(false);
        Library->addWidget(New,0,Qt::AlignLeft);
        library_=new QGroupBox(tr("속성"),Left);
        Library->addWidget(library_);
        Library->addStretch();
        auto* Form=new QFormLayout(library_);
        Form->setRowWrapPolicy(QFormLayout::WrapAllRows);
        title_=new QLineEdit(library_);
        title_->setObjectName("hc.automation.title");
        Form->addRow(tr("이름"),title_);
        shortcut_=new QKeySequenceEdit(library_);
        shortcut_->setObjectName("hc.automation.shortcut");
        Form->addRow(tr("단축키 (Ctrl+Alt 조합)"),shortcut_);
        toolbar_=new QCheckBox(tr("도구 모음에 표시"),library_);
        toolbar_->setObjectName("hc.automation.toolbar");
        Form->addRow(toolbar_);
        auto* Save=new QPushButton(tr("저장"),library_);
        Save->setObjectName("hc.automation.save");
        auto* Remove=new QPushButton(tr("삭제"),library_);
        Remove->setObjectName("hc.automation.remove");
        Save->setAutoDefault(false);
        Remove->setAutoDefault(false);
        Form->addRow(Save,Remove);
        library_->hide();
        connect(More,&QToolButton::clicked,this,[this] { library_->setVisible(!library_->isVisible()); });
        connect(New,&QPushButton::clicked,this,[this] {
            if (running_) return;
            if (drafts_.contains(QString{}) || (current_.isEmpty() && dirty_)) {
                status(tr("작성 중인 새 스크립트를 먼저 저장하세요."));
                activate({});
                return;
            }
            activate({});
            language_->setCurrentIndex(1);
            source_->SetText({});
            library_->show();
            title_->setFocus();
        });
        connect(Save,&QPushButton::clicked,this,[this] { save(false); });
        connect(Remove,&QPushButton::clicked,this,[this] {
            if (!current_.isEmpty() && hc::ui::MessageDialog::question(this,tr("스크립트 삭제"),
                tr("「%1」을 삭제하시겠습니까?").arg(title_->text()))==QMessageBox::Yes) save(true);
        });
        connect(new QShortcut(QKeySequence::fromString(hc::defaults::edit::Shortcut("file.save"),QKeySequence::PortableText),this),&QShortcut::activated,this,[this] {
            if (running_ || !libraryWritable_) return;
            if (title_->text().trimmed().isEmpty()) { library_->show(); title_->setFocus(); }
            else save(false);
        });
        connect(choices_,&QListWidget::customContextMenuRequested,this,[this,More,Save,Remove](QPoint Point) {
            QMenu Menu;
            Menu.addAction(tr("속성"),More,&QToolButton::click);
            Menu.addAction(tr("저장"),Save,&QPushButton::click);
            Menu.addAction(tr("삭제"),Remove,&QPushButton::click);
            Menu.exec(choices_->viewport()->mapToGlobal(Point));
        });
        auto* Center=new QSplitter(Qt::Vertical,Body);
        Center->setChildrenCollapsible(false);
        auto* Edit=scriptPane(Center,tabs_);
        tabs_->setTabsClosable(true);
        tabs_->setObjectName("hc.script.tabs");
        connect(Edit->findChild<fm::ui::PanelTabStrip*>(),&fm::ui::PanelTabStrip::closeTabRequested,tabs_,&QTabBar::tabCloseRequested);
        auto* Stack=static_cast<QVBoxLayout*>(Edit->layout());
        source_=new ScriptEditor(Edit);
        hc::theme::BindCodeFont(source_);
        Stack->addWidget(source_,1);
        auto* Results=scriptPane(Center,output_);
        auto* Pages=new QStackedWidget(Results);
        Results->layout()->addWidget(Pages);
        connect(output_,&QTabBar::currentChanged,Pages,&QStackedWidget::setCurrentIndex);
        output_->setObjectName("hc.script.results");
        Results->setMinimumHeight(102);
        log_=new QPlainTextEdit(output_);
        log_->setReadOnly(true);
        log_->setMaximumBlockCount(1000);
        issues_=new QListWidget(output_);
        issues_->setObjectName("hc.script.issues");
        preview_=new QListWidget(output_);
        preview_->setUniformItemSizes(true);
        for (QWidget* W : std::initializer_list<QWidget*>{log_,issues_,preview_}) hc::theme::BindCodeFont(W);
        for (auto* Page : std::initializer_list<QFrame*>{log_,issues_,preview_}) {
            Page->setFrameShape(QFrame::NoFrame);
            Pages->addWidget(Page);
        }
        output_->addTab(tr("출력"));
        output_->addTab(tr("문제"));
        output_->addTab(tr("계획 미리보기"));
        Center->setStretchFactor(0,1);
        Center->setSizes({480,150});
        help_=scriptPane(Body,Caption,tr("API 도움말"));
        auto* Docs=new QVBoxLayout;
        Docs->setContentsMargins(10,8,10,6);
        static_cast<QVBoxLayout*>(help_->layout())->addLayout(Docs,1);
        signature_=new QLabel(help_);
        signature_->setObjectName("hc.script.signature");
        signature_->setWordWrap(true);
        signature_->setTextFormat(Qt::PlainText);
        Docs->addWidget(signature_);
        description_=new QTextBrowser(help_);
        description_->setFrameShape(QFrame::NoFrame);
        Docs->addWidget(description_,1);
        auto* Footer=new QLabel(tr("hc API 설명 1곳에서 생성 · 문서와 같음"),help_);
        hc::tag::BindScreenFont(Footer,11);
        Docs->addWidget(Footer);
        const auto ApplyFont=[this] {
            auto Font=hc::theme::CodeFont();
            Font.setWeight(QFont::DemiBold);
            signature_->setFont(Font);
            auto Palette=signature_->palette();
            Palette.setColor(QPalette::WindowText,fm::style::ThemeManager::instance().colors()[fm::style::Token::AccentFg]);
            signature_->setPalette(Palette);
            description_->setFont(QApplication::font());
            if (language_->currentData()!="dsl") source_->Help();
        };
        ApplyFont();
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::fontsChanged,this,ApplyFont);
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,ApplyFont);
        Body->setStretchFactor(1,1);
        Body->setSizes({190,700,270});

        auto* Bar=new QHBoxLayout;
        Layout->addLayout(Bar);
        mode_=new QLabel(this);
        Bar->addWidget(mode_);
        if (auto* Badge=source_->LanguageBadge()) {
            Badge->setParent(this);
            Bar->addWidget(Badge);
        }
        position_=new QLabel(this);
        Bar->addWidget(position_);
        write_=new QCheckBox(tr("이번 실행에서 파일 변경 허용"),this);
        write_->setObjectName("hc.automation.write");
        Bar->addWidget(write_);
        status_=new QLabel(this);
        status_->setObjectName("hc.automation.status");
        status_->setTextFormat(Qt::PlainText);
        status_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        Bar->addWidget(status_,1);
        counts_=new QLabel(this);
        counts_->setObjectName("hc.script.counts");
        Bar->addWidget(counts_);
        connect(source_,&ScriptEditor::Documentation,this,[this](const QString& Signature,const QString& Help) {
            signature_->setText(Signature);
            description_->setHtml(Help);
        });
        connect(source_,&ScriptEditor::Moved,this,[this] { position_->setText(source_->Position()); });
        connect(source_,&ScriptEditor::Edited,this,[this] {
            if (!loading_) { dirty_=true; refreshTitle(); }
        });
        connect(source_,&ScriptEditor::Checked,this,[this] { diagnostics(); });
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,[this]{ diagnostics(); });
        connect(issues_,&QListWidget::itemActivated,this,[this](QListWidgetItem* Item) { source_->ShowProblem(issues_->row(Item)); });
        connect(language_,&QComboBox::currentIndexChanged,this,[this] {
            write_->setChecked(false);
            if (!loading_) dirty_=true;
            profile();
        });
        connect(choices_,&QListWidget::currentRowChanged,this,[this](int Row) {
            if (Row>=0) activate(choices_->item(Row)->data(Qt::UserRole).toString());
        });
        connect(tabs_,&QTabBar::currentChanged,this,[this](int Index) {
            if (Index>=0) activate(tabs_->tabData(Index).toString());
        });
        connect(tabs_,&QTabBar::tabCloseRequested,this,[this](int Index) {
            const auto Id=tabs_->tabData(Index).toString();
            if (drafts_.contains(Id) || (current_==Id && dirty_)) {
                if (hc::ui::MessageDialog::question(this,tr("탭 닫기"),tr("저장하지 않은 변경을 버릴까요?"))!=QMessageBox::Yes) return;
            }
            drafts_.remove(Id);
            if (current_==Id) dirty_=false;
            tabs_->removeTab(Index);
            if (tabs_->count()==0) activate({},true);
        });
        timer_=new QTimer(this);
        timer_->setInterval(10);
        connect(timer_,&QTimer::timeout,this,[this] {
            if (execution_) execution_->Tick();
            if (lua_) lua_->Tick();
            update();
        });
        connect(this,&QDialog::finished,this,[this] {
            timer_->stop();
            if (execution_) execution_->Cancel();
            if (lua_) lua_->Cancel();
        });
        if (Settings) {
            config_=QFileInfo(Settings->FileName()).absolutePath();
            store_=std::make_unique<LibraryStore>(*Settings);
            auto Loaded=store_->Load();
            if (!Loaded.HasValue()) status(hc::ui::ErrorText(Loaded.Failure()));
            else { libraryWritable_=true; scripts_=std::move(Loaded.Value()); }
            if (QFileInfo::exists(QDir(config_).filePath("meta/meta.db"))) {
                auto* Fields=new QFutureWatcher<QStringList>(this);
                connect(Fields,&QFutureWatcher<QStringList>::finished,this,[this,Fields] {
                    source_->SetFields(Fields->result());
                    Fields->deleteLater();
                });
                Fields->setFuture(QtConcurrent::run([Config=config_] { return meta::Service::Shared(Config)->RawFields(); }));
            }
        }
        library_->setEnabled(libraryWritable_);
        refill(Id);
        source_->setFocus();
        if (Run && libraryWritable_ && current_==Id && !Id.isEmpty()) QTimer::singleShot(0,this,[this] { run(); });
    }
private:
    void status(const QString& Text)
    {
        if (status_->text()==Text) return;
        status_->setText(Text);
        status_->setToolTip(Text);
        if (!running_ && log_) log_->appendPlainText(QTime::currentTime().toString("[hh:mm:ss] ")+Text);
    }
    void refreshTitle()
    {
        QString Name=title_->text().trimmed();
        if (Name.isEmpty()) Name=tr("새 스크립트");
        if (!Name.contains('.')) Name+=language_->currentData()=="dsl" ? ".dsl" : ".lua";
        setWindowTitle(tr("스크립트 편집기 — %1").arg(Name));
        const auto Index=tabs_->currentIndex();
        if (Index>=0) tabs_->setTabText(Index,Name+(dirty_ ? " ●" : ""));
    }
    void diagnostics()
    {
        issues_->clear();
        using T=fm::style::Token;
        const auto& Colors=fm::style::ThemeManager::instance().colors();
        int Warnings=0;
        const auto Source=source_->Text();
        for (const auto& P : source_->Problems()) {
            Warnings+=P.warning_;
            const auto Prefix=Source.left(P.offset_);
            const auto Text=tr("%1행 %2열 · %3%4").arg(Prefix.count('\n')+1).arg(P.offset_-Prefix.lastIndexOf('\n')).arg(P.message_)
                .arg(P.fix_.isEmpty() ? QString{} : tr(" · 빠른 수정 Alt+Enter"));
            auto* Item=new QListWidgetItem((P.warning_ ? QStringLiteral("⚠  ") : QStringLiteral("⨂  "))+Text,issues_);
            Item->setForeground(Colors[P.warning_ ? T::Warn : T::Danger]);
            Item->setToolTip(P.original_.isEmpty() ? Text : P.original_);
        }
        output_->setTabText(1,tr("문제 %1").arg(issues_->count()));
        counts_->setText(tr("오류 %1 · 경고 %2").arg(issues_->count()-Warnings).arg(Warnings));
        auto D=document_;
        D.lua_=Source;
        generated_->setText(!D.rows_.isEmpty() && !D.Generated() ? tr("스크립트 전용") : tr("규칙 편집기로 열기"));
    }
    void profile()
    {
        const auto Language=language_->currentData().toString();
        const bool Rule=Language=="rule";
        mode_->setText(Rule ? tr("Lua 5.4 · 규칙 실행 모드 · UTF-8") :
            Language=="lua" ? tr("Lua 5.4 · 수동 실행 모드 · UTF-8") : tr("명령 DSL · UTF-8"));
        write_->setVisible(!Rule);
        simulate_->setEnabled(!running_ && Rule);
        generated_->setEnabled(!running_ && Rule);
        (Rule ? simulate_ : run_)->setChecked(true);
        source_->SetProfile(Language);
        position_->setText(source_->Position());
        if (Language=="dsl") {
            signature_->setText("invoke \"command\" {}");
            description_->setPlainText(tr("시작한 탭과 선택 항목을 사용합니다. 각 명령이 끝나면 다음 줄을 실행합니다."));
        } else source_->Help();
        refreshTitle();
    }
    void fitLibrary()
    {
        choices_->doItemsLayout();
        choices_->setMaximumHeight(choices_->count() ? (choices_->sizeHintForRow(0)+6)*choices_->count()+6 : 0);
    }
    void refill(const QString& Id)
    {
        QSignalBlocker Lock(choices_);
        choices_->clear();
        for (const auto& S : scripts_) {
            const auto Profile=S.language_=="rule" ? tr("규칙 실행") : S.language_=="lua" ? tr("수동 실행") : tr("명령 DSL");
            const auto D=rules::Document::Read(QJsonDocument(S.document_).toJson());
            const auto Info=D ? D->Subtitle() : QString{};
            auto* Item=new QListWidgetItem(S.title_+"\n"+(Info.isEmpty()?Profile:Info)+(S.shortcut_.isEmpty() ? QString{} : " · "+S.shortcut_),choices_);
            Item->setToolTip(Item->text());
            Item->setData(Qt::UserRole,S.id_);
        }
        fitLibrary();
        activate(Id,true);
    }
    void activate(QString Id,bool Reload=false)
    {
        if (running_ || (!Reload && Id==current_ && tabs_->count())) return;
        QSignalBlocker TabLock(tabs_),ListLock(choices_);
        if (!Reload && dirty_) {
            document_.lua_=source_->Text();
            drafts_[current_]={current_,title_->text(),source_->Text(),shortcut_->keySequence().toString(QKeySequence::PortableText),toolbar_->isChecked(),language_->currentData().toString(),document_.Json()};
        }
        int Row=-1,Index=-1;
        for (int I=0; I<scripts_.size(); ++I) if (scripts_[I].id_==Id) Row=I;
        if (Row<0) Id.clear();
        for (int I=0; I<tabs_->count(); ++I) if (tabs_->tabData(I).toString()==Id) Index=I;
        if (Index<0) { Index=tabs_->addTab(QString{}); tabs_->setTabData(Index,Id); }
        tabs_->setCurrentIndex(Index);
        choices_->setCurrentRow(Row);
        current_=Id;
        SavedScript S;
        S.source_="version 1\ninvoke \"hc.navigate.refresh\" {}\n";
        if (Row>=0) S=scripts_[Row];
        dirty_=drafts_.contains(Id);
        if (dirty_) S=drafts_.value(Id);
        loading_=true;
        document_=rules::Document::Read(QJsonDocument(S.document_).toJson()).value_or(rules::Document{});
        document_.lua_=S.source_;
        title_->setText(S.title_);
        shortcut_->setKeySequence(QKeySequence(S.shortcut_,QKeySequence::PortableText));
        toolbar_->setChecked(S.toolbar_);
        write_->setChecked(false);
        language_->setCurrentIndex(language_->findData(S.language_));
        if (!saved_ || source_->Text()!=S.source_) source_->SetText(S.source_);
        saved_=false;
        loading_=false;
        profile();
    }
    void save(bool Remove) {
        if (!settings_ || !store_) return; auto Scripts = scripts_; QString Id = current_;
        const auto Existing = std::find_if(Scripts.begin(),Scripts.end(),[&](const auto& Script) { return Script.id_ == Id; });
        if (Remove) { if (Existing == Scripts.end()) return; Scripts.erase(Existing); Id.clear(); }
        else {
            const auto Shortcut = shortcut_->keySequence();
            const auto CoreKeys = hc::ui::EffectiveShortcuts(settings_->Read(hc::settings::Section::General).toObject(), settings_->Read(hc::settings::Section::Shortcuts).toObject());
            if (Shortcut.count() == 1 && CoreKeys.contains(Shortcut[0])) { status(tr("파일 관리자 명령에서 사용하는 단축키입니다.")); return; }
            if (!Shortcut.isEmpty() && parentWidget()) for (auto* Action : parentWidget()->findChildren<QAction*>()) {
                if ((Id.isEmpty() || Action->property("hc.scriptId").toString() != Id) && Action->shortcuts().contains(Shortcut)) { status(tr("다른 명령에서 사용하는 단축키입니다.")); return; }
            }
            if (!checkSource()) return;
            if (Id.isEmpty()) Id = QUuid::createUuid().toString(QUuid::Id128);
            SavedScript Script{Id,title_->text().trimmed(),source_->Text(),Shortcut.toString(QKeySequence::PortableText),toolbar_->isChecked()};
            Script.language_ = language_->currentData().toString();
            if (Script.language_=="rule") {
                document_.lua_=Script.source_;
                Script.document_=document_.Json();
                if (Existing!=Scripts.end() && Script.document_==Existing->document_) Script.approval_=Existing->approval_;
                if (registration_) Script.approval_=*registration_;
            }
            if (Existing == Scripts.end()) Scripts.append(std::move(Script)); else *Existing = std::move(Script);
        }
        auto Saved = store_->Save(Scripts); if (!Saved.HasValue()) { status(hc::ui::ErrorText(Saved.Failure())); return; }
        drafts_.remove(current_);
        dirty_=false;
        tabs_->setTabData(tabs_->currentIndex(),Id);
        scripts_ = std::move(Scripts); saved_=true; refill(Id); status(Remove ? tr("삭제했습니다.") : tr("저장했습니다. 파일 변경 권한은 실행마다 선택합니다.")); if (changed_) changed_();
    }
public:
    void Organize(QString From,QString To,std::function<void(QStringList)> Preview)
    {
        if (running_) return;
        if (current_.isEmpty() && dirty_) { show(); raise(); return; }
        activate({});
        title_->setText(tr("미디어 정리.lua"));
        language_->setCurrentIndex(language_->findData("rule"));
        document_=rules::Document::Example();
        document_.scope_["source"]=From;
        document_.scope_["destination"]=To;
        source_->SetText(document_.lua_);
        projection_=std::move(Preview);
        runRule(false);
        projection_={};
    }
private:
    void runRule(bool Execute)
    {
        if (running_ || language_->currentData()!="rule") return;
        document_.lua_=source_->Text();
        if (document_.scope_.isEmpty()) {
            document_.scope_={{"actions",QJsonArray{}}};
        }
        rules::RuleDialog Dialog(this,document_,title_->text(),config_);
        Dialog.options_=options_;
        Dialog.preview_=projection_;
        if (!Dialog.preview_ && parentWidget()) {
            auto* Left=parentWidget()->findChild<QWidget*>("cmpLeftPanel");
            auto* Right=parentWidget()->findChild<QWidget*>("cmpRightPanel");
            const QPointer<QWidget> Other=Right && Right->property("hc.activePanel").toBool() ? Left : Right;
            if (Other) Dialog.preview_=[Other](QStringList Targets) {
                if (Other) QMetaObject::invokeMethod(Other,"ShowRuleTargets",Q_ARG(QStringList,Targets));
            };
        }
        const auto Accept=[this](const rules::Document& D) {
            if (D.Json()!=document_.Json()) {
                document_=D;
                source_->ReplaceText(D.lua_);
                dirty_=true;
                refreshTitle();
            }
        };
        Dialog.save_=[this,Accept](const rules::Document& D,QByteArray Proof){
            Accept(D);
            if (title_->text().trimmed().isEmpty()) title_->setText(tr("미디어 정리.lua"));
            dirty_=true;
            if (!Proof.isEmpty()) registration_=Proof;
            save(false);
            registration_.reset();
            return !dirty_;
        };
        if (Execute) Dialog.setWindowTitle(Dialog.windowTitle()+tr(" · 시뮬레이션 후 실행"));
        Dialog.exec();
        if (Dialog.preview_) Dialog.preview_({});
        Accept(Dialog.Data());
        if (Dialog.EditScript()) { show(); raise(); source_->setFocus(); }
        preview_->clear();
        if (Dialog.Preview()) {
            for (const auto& Item : Dialog.Preview()->Items())
                preview_->addItem((Item.companion_ ? "  ↳ " : "")+Item.action_+"  "+Item.source_.path_+" → "+Item.target_);
            output_->setTabText(2,tr("계획 미리보기 %1").arg(preview_->count()));
            status(tr("시뮬레이션 완료 · 계획 %1건").arg(preview_->count()));
        }
    }
    void run() {
        if (language_->currentData()=="rule") { runRule(true); return; }
        if ((execution_ && execution_->Status() == State::Running) || (lua_ && lua_->IsRunning())) return;
        execution_.reset(); lua_.reset();
        if (language_->currentData() == "lua") {
            if (!checkSource()) return;
            std::set<std::string> Permissions{"navigation"}; if (write_->isChecked()) Permissions.insert("file-write");
            auto Host=makeHost_();
            if (!Host.script_) Host.script_=std::make_shared<script::Services>();
            const auto Lines=std::make_shared<QStringList>();
            manualLog_=Lines;
            Host.script_->readers_=[Factory=Host.script_->readers_,Lines](std::stop_token Stop) {
                auto Reader=Factory ? Factory(Stop) : script::RuleCall{};
                return [Reader,Lines](std::string_view Name,const script::ScriptValue::Object& Args) -> storage::Result<script::ScriptValue> {
                    if (Name=="log") {
                        const auto It=Args.find("text");
                        if (It!=Args.end() && Lines->size()<500)
                            if (const auto* S=std::get_if<std::string>(&It->second.data_)) Lines->append(QString::fromStdString(*S).left(4096));
                        return script::ScriptValue(true);
                    }
                    if (!Reader) return storage::Error{storage::ErrorCategory::StaleRevision,"script-stale-handle"};
                    return Reader(Name,Args);
                };
            };
            lua_ = std::make_unique<script::ScriptExecution>(std::make_shared<script::CommandScriptApi>(std::move(Host), Permissions), source_->Text().toUtf8().toStdString());
            setRunning(true); timer_->start(); update(); return;
        }
        auto Host = makeHost_(); Diagnostic Details; auto Parsed = Compile(source_->Text(), &Details, Host.schema_);
        if (!Parsed.HasValue()) { status(tr("%1행 %2열: %3").arg(Details.line_).arg(Details.column_).arg(Details.message_)); return; }
        if (Host.schema_ && !write_->isChecked()) for (const auto& Step : Parsed.Value()) if (Step.kind_ == StepKind::Invoke) {
            const auto Schema = Host.schema_(Step.command_);
            if (Schema.HasValue() && Schema.Value().permission_ == "file-write") { status(tr("permission-required · 파일 변경 허용을 선택한 후 실행하십시오.")); return; }
        }
        std::set<std::string> Permissions{"navigation"}; if (write_->isChecked()) Permissions.insert("file-write");
        execution_ = std::make_unique<Execution>(std::move(Parsed.Value()), std::move(Host), Permissions, QUuid::createUuid().toString(QUuid::Id128).toStdString());
        setRunning(true); timer_->start(); update();
    }
    bool checkSource() {
        if (language_->currentData() != "dsl") {
            auto Valid = script::CheckLuaSyntax(source_->Text().toUtf8().toStdString());
            if (!Valid.HasValue()) {
                source_->Check();
                if (!source_->Problems().isEmpty()) status(source_->Problems().first().message_);
                output_->setCurrentIndex(1);
            }
            return Valid.HasValue();
        }
        auto Host = makeHost_(); Diagnostic Details; auto Parsed = Compile(source_->Text(), &Details, Host.schema_);
        if (!Parsed.HasValue()) status(tr("%1행 %2열: %3").arg(Details.line_).arg(Details.column_).arg(Details.message_));
        return Parsed.HasValue();
    }
    void setRunning(bool Running) {
        running_=Running;
        generated_->setEnabled(!Running && language_->currentData()=="rule");
        simulate_->setEnabled(!Running && language_->currentData()=="rule");
        tabs_->setEnabled(!Running);
        choices_->setEnabled(!Running);
        source_->SetReadOnly(Running); write_->setEnabled(!Running); language_->setEnabled(!Running);
        run_->setEnabled(!Running); stop_->setEnabled(Running);
        if (library_) library_->setEnabled(!Running && libraryWritable_);
    }
    void update() {
        if (lua_) {
            if (lua_->IsRunning()) { status(tr("Lua 실행 중")); return; }
            lua_->Tick(); timer_->stop(); setRunning(false); write_->setChecked(false);
            if (manualLog_) for (const auto& Line : *manualLog_) log_->appendPlainText(Line);
            manualLog_.reset();
            const auto Outcome = lua_->Outcome();
            status(Outcome && Outcome->HasValue() ? tr("Lua 실행 완료") : tr("Lua 중단: %1").arg(Outcome ? hc::ui::ErrorText(Outcome->Failure()) : tr("결과 없음")));
            return;
        }
        if (!execution_) return;
        if (execution_->Status() == State::Running) { status(tr("%1개 명령 완료 · %2행 실행 중").arg(execution_->CompletedSteps()).arg(execution_->Line())); return; }
        timer_->stop(); setRunning(false); write_->setChecked(false);
        if (library_) library_->setEnabled(libraryWritable_);
        if (execution_->Status() == State::CompletedWithErrors) { status(tr("일부 오류로 완료 · 성공 %1개, 오류 %2개\n%3행: %4").arg(execution_->CompletedSteps()).arg(execution_->Errors().size()).arg(execution_->Errors().front().line_).arg(hc::ui::ErrorText(execution_->Errors().front().error_))); return; }
        status(execution_->Status() == State::Completed ? tr("완료 · %1개 명령").arg(execution_->CompletedSteps())
            : tr("%1행에서 중단: %2").arg(execution_->Line()).arg(hc::ui::ErrorText(*execution_->Failure())));
    }
    std::function<Host()> makeHost_;
    std::unique_ptr<Execution> execution_;
    std::unique_ptr<script::ScriptExecution> lua_;
    QComboBox* language_ = nullptr;
    ScriptEditor* source_;
    QPushButton *simulate_, *generated_;
    QLabel *mode_, *position_, *counts_, *signature_;
    QFrame* help_;
    QTextBrowser* description_;
    QListWidget *preview_, *issues_;
    QPlainTextEdit* log_;
    QTabBar* tabs_;
    QTabBar* output_;
    QHash<QString,SavedScript> drafts_;
    QString current_,config_;
    bool loading_=false, dirty_=false, running_=false, saved_=false;
    rules::Document document_;
    std::optional<QByteArray> registration_;
    std::function<void(QStringList)> projection_;
    std::shared_ptr<QStringList> manualLog_;
    QCheckBox* write_;
    QLabel* status_;
    QPushButton* run_;
    QPushButton* stop_;
    QTimer* timer_;
    QPointer<hc::settings::Repository> settings_;
    std::function<void()> changed_;
    std::unique_ptr<LibraryStore> store_;
    QList<SavedScript> scripts_;
    QGroupBox* library_ = nullptr;
    bool libraryWritable_ = false;
    QListWidget* choices_ = nullptr;
    QLineEdit* title_ = nullptr;
    QKeySequenceEdit* shortcut_ = nullptr;
    QCheckBox* toolbar_ = nullptr;
    RuleOptions options_;
};
class LibraryActions final : public QObject {
public:
    LibraryActions(QMainWindow* Window, hc::settings::Repository& Settings, std::function<Host()> MakeHost,RuleOptions Options)
        : QObject(Window), window_(Window), settings_(&Settings), makeHost_(std::move(MakeHost)), options_(std::move(Options)) {
        Window->installEventFilter(this);
        auto* Command=new QAction(Window);
        Command->setObjectName("hc.automation.organize");
        connect(Command,&QAction::triggered,this,[this,Command] {
            if (!dialog_) dialog_=new AutomationDialog(window_,makeHost_,settings_,{},false,[this]{reload();},options_);
            const QPointer<QObject> Other=Command->property("other").value<QObject*>();
            dialog_->Organize(Command->property("source").toString(),Command->property("destination").toString(),
                [Other](QStringList Targets) {
                    if (Other) QMetaObject::invokeMethod(Other,"ShowRuleTargets",Q_ARG(QStringList,Targets));
                });
            if (dialog_ && !dialog_->isVisible()) dialog_->deleteLater();
        });
        auto* MenuBar = Window->findChild<QMenuBar*>("menubar");
        if (!MenuBar) MenuBar = Window->menuBar();
        // 사용자 메뉴의 '자동화' 구역으로 빌려 쓰는 메뉴 — 메뉴 단색 그림(fm.menuIcon)을 그리도록 fm::ui::Menu.
        menu_ = new fm::ui::Menu(tr("자동화"), MenuBar); MenuBar->addMenu(menu_);
        toolbar_ = Window->addToolBar(tr("자동화")); toolbar_->setObjectName("hc.automationToolbar");
        auto* Edit = menu_->addAction(tr("스크립트 편집·실행…")); Edit->setObjectName("hc.menu.automation");
        hc::ui::SetMenuIcon(Edit, hc::ui::MenuIconKeyForSection(Edit->objectName()));
        connect(Edit,&QAction::triggered,this,[this] { open({},false); }); menu_->addSeparator(); reload();
    }
private:
    bool eventFilter(QObject* Watched, QEvent* Event) override {
        if (Watched == window_ && Event->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(Event)->propertyName() == "hc.shortcutRevision") reload();
        return QObject::eventFilter(Watched, Event);
    }
    void open(const QString& Id, bool Run) {
        if (!window_ || !settings_) return;
        // One live editor per window bounds executions and makes shortcut repeats
        // focus the existing run instead of creating parallel file operations.
        if (dialog_) { dialog_->show(); dialog_->raise(); dialog_->activateWindow(); return; }
        dialog_ = new AutomationDialog(window_,makeHost_,settings_,Id,Run,[Guard=QPointer<LibraryActions>(this)] { if(Guard) Guard->reload(); },options_);
        dialog_->show();
    }
    void reload() {
        qDeleteAll(actions_); actions_.clear(); if (!settings_) return; LibraryStore Store(*settings_); auto Loaded = Store.Load();
        if (!Loaded.HasValue()) { menu_->setToolTip(hc::ui::ErrorText(Loaded.Failure())); toolbar_->hide(); return; }
        for (const auto& Script : Loaded.Value()) {
            auto* Action = new QAction(Script.title_,this); Action->setObjectName("hc.script." + Script.id_); Action->setProperty("hc.scriptId",Script.id_);
            const QKeySequence Shortcut(Script.shortcut_,QKeySequence::PortableText); bool Conflict=false;
            const auto CoreKeys = hc::ui::EffectiveShortcuts(settings_->Read(hc::settings::Section::General).toObject(), settings_->Read(hc::settings::Section::Shortcuts).toObject());
            if (Shortcut.count() == 1 && CoreKeys.contains(Shortcut[0])) Conflict = true;
            if (!Shortcut.isEmpty()) for (const auto* Other : window_->findChildren<QAction*>()) if (Other != Action && Other->shortcuts().contains(Shortcut)) Conflict=true;
            if (!Conflict) Action->setShortcut(Shortcut); else Action->setToolTip(tr("단축키 충돌: 메뉴에서 실행할 수 있습니다."));
            menu_->addAction(Action); if(Script.toolbar_) toolbar_->addAction(Action); actions_.append(Action);
            connect(Action,&QAction::triggered,this,[this,Id=Script.id_] { open(Id,true); });
        }
        toolbar_->setVisible(!toolbar_->actions().isEmpty());
    }
    QPointer<QMainWindow> window_;
    QPointer<hc::settings::Repository> settings_;
    std::function<Host()> makeHost_;
    RuleOptions options_;
    QMenu* menu_;
    QToolBar* toolbar_;
    QList<QAction*> actions_;
    QPointer<AutomationDialog> dialog_;
};
}
QDialog* Show(QWidget* Parent, std::function<Host()> MakeHost, hc::settings::Repository* Settings, QString Id, bool Run, std::function<void()> Changed)
{ auto* Dialog = new AutomationDialog(Parent,std::move(MakeHost),Settings,Id,Run,std::move(Changed)); Dialog->show(); return Dialog; }
void Install(QMainWindow* Window, hc::settings::Repository& Settings, std::function<Host()> MakeHost,RuleOptions Options) { new LibraryActions(Window,Settings,std::move(MakeHost),std::move(Options)); }
}
