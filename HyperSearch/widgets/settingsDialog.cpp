#include "stdafx.h"
#include "settingsDialog.hpp"

/// 모듈
#include "runtime/backgroundController.hpp"
#include "runtime/fontBinding.hpp"
#include "runtime/hcSettingsReader.hpp"
#include "previewPane.hpp"
#include "queryEdit.hpp"
#include "resultView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtDialogOutline.hpp"

/// 외부 라이브러리
#include <fmstyle/PaperFluentChrome.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QKeyEvent>
#include <QScrollBar>
#include <QShortcut>
#include <QWindow>

namespace hc::search
{
    using namespace settingsUi;
    namespace
    {
        const QString Footer = "초안 · 적용/확인으로 저장 · 취소로 이전 설정 유지";
        class Navigation final : public QToolButton {
        public:
            using QToolButton::QToolButton;
            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                const auto& C = themeColorsFor(this);
                if (hasFocus() || (isEnabled() && underMouse())) P.fillRect(rect(),C[T::AccentSoft]);
                if (isChecked()) P.fillRect(0,0,3,height(),C[T::Accent]);
                P.setPen(C[isEnabled() ? T::Fg : T::Fg3]);
                P.drawText(rect().adjusted(32,0,-16,0),Qt::AlignVCenter,text());
            }
        };
    }

    void SearchWindow::RequestSettings()
    {
        emit settingsRequested();
        if (!services_.settings_) return;
        if (auto* Open = findChild<SettingsDialog*>(); Open && Open->isVisible()) {
            Open->raise();
            Open->activateWindow();
            return;
        }
        hideCompletion();
        auto* Dialog = new SettingsDialog(this,services_,session_->Stats());
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog,&SettingsDialog::applied,this,&SearchWindow::applyPreferences);
        Dialog->open();
    }

    void SearchWindow::refreshAppearance()
    {
        const FontBinding Fonts(prefs_.pages_["font"].toObject(),services_.product_);
        refreshFaces(this);
        results_->Apply(prefs_.pages_,services_.product_);
        preview_->Configure(prefs_.pages_["dock"].toObject(),Fonts.preview_);
        edit_->setFont(face(this,16));
        updateBar();
        const bool Two = prefs_.pages_["list"].toObject()["lines"].toInt()==2;
        buttons_["one"]->setChecked(!Two);
        buttons_["two"]->setChecked(Two);
        update();
    }

    void SearchWindow::applyPreferences()
    {
        const auto Before = prefs_.pages_["search"].toObject();
        const auto OldDock = prefs_.pages_["dock"].toObject();
        const auto Previous = prefs_.facets_;
        prefs_ = services_.settings_->Current();
        refreshAppearance();
        if (OldDock!=prefs_.pages_["dock"].toObject()) applyDocks(OldDock);
        if (Previous!=prefs_.facets_) {
            setGroups();
            chips_.clear();
            for (const auto& G : std::as_const(groups_))
                for (const auto& O : G.options_)
                    if (counter_.Selected().value(G.id_).contains(O.id_)) chips_.append({G.chip_,O.label_,O.expression_});
            syncConditions();
        }
        bindKeys();
        const auto Search = prefs_.pages_["search"].toObject();
        input_.limit_ = Search["pageSize"].toInt();
        input_.hide_ = Search["hideInaccessible"].toBool();
        input_.allowFallback_ = services_.automatic_ && Search["everythingFallback"].toBool();
        for (const auto Field : {"pageSize","hideInaccessible","everythingFallback","initials","partialLast"}) {
            if (Before[Field] != Search[Field]) {
                search(true);
                break;
            }
        }
        updateBar();
    }

    SettingsDialog::SettingsDialog(QWidget* Parent,WindowServices Services,QJsonObject Stats)
        : QDialog(Parent,Qt::Dialog | Qt::FramelessWindowHint), services_(std::move(Services)), stats_(std::move(Stats)),
          draft_(services_.settings_->Current())
    {
        setObjectName("settingsDialog");
        setWindowTitle(tr("HyperSearch 설정"));
        setWindowIcon(QIcon(tray::Icon));
        setFixedSize(1200,800);
        // HC 설정 창과 같은 활성 상태 테두리. 자식은 절대 위치라 안쪽 여백 2px 은 배치에 영향이 없다.
        hc::ui::InstallDialogOutline(this);
        const auto& Status = services_.settings_->Runtime();
        if (!Status.error_.isEmpty()) failure_ = {SettingsResult::Hotkey,Status.error_};
        else if (Status.logonFailed_) failure_ = {SettingsResult::Logon,tr("Windows 로그온 시작 설정을 변경하지 못했습니다.")};

        class Caption final : public QToolButton {
        public:
            using QToolButton::QToolButton;
            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                const auto& C = themeColorsFor(this);
                if (underMouse()) P.fillRect(rect(),C[T::Danger]);
                P.setPen(fm::style::paperFluentChrome(C).titleFg);
                P.setRenderHint(QPainter::Antialiasing);
                P.drawLine(20,12,28,20);
                P.drawLine(20,20,28,12);
            }
        };
        auto* Close = new Caption(this);
        Close->setObjectName("settingsClose");
        Close->setGeometry(1152,0,48,32);
        Close->setAccessibleName(tr("닫기"));
        Close->setFocusPolicy(Qt::NoFocus);
        connect(Close,&QToolButton::clicked,this,&QDialog::reject);
        find_ = Find(this,"settingsFind",tr("설정 찾기"),{16,48,223,32});
        auto* Hint = Label(find_,"Ctrl+F",{172,0,48,32},12,T::Fg3);
        connect(find_,&QLineEdit::textChanged,Hint,[Hint](QString Value){ Hint->setVisible(Value.isEmpty()); });
        connect(new QShortcut(QKeySequence::Find,this),&QShortcut::activated,this,[this] {
            find_->setFocus();
            find_->selectAll();
        });
        find_->installEventFilter(this);
        scroll_ = new QScrollArea(this);
        scroll_->setGeometry(288,32,880,704);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll_->setBackgroundRole(QPalette::Window);
        scroll_->setFocusPolicy(Qt::NoFocus);

        const auto Add = [this](QString Name,QString Title,int Y,QString Description = {},
            void (SettingsDialog::*Build)(QWidget*) = nullptr) {
            auto* Nav = new Navigation(this);
            nav_[Name] = Nav;
            Nav->setGeometry(0,Y,255,32);
            Nav->setObjectName("nav."+Name);
            Nav->setText(Title);
            setFace(Nav,15);
            Nav->setCheckable(true);
            Nav->setFocusPolicy(Qt::StrongFocus);
            Nav->setEnabled(Build != nullptr);
            Nav->installEventFilter(this);
            connect(Nav,&QAbstractButton::clicked,this,[this,Name]{ SelectPage(Name); });
            if (!Build) return;
            auto* Page = new Strip(this,"page."+Name,0);
            pages_[Name] = Page;
            Page->setFixedSize(880,704);
            Page->hide();
            Label(Page,Title,{0,24,Name=="font" ? 661 : 880,28},20)->setObjectName("title."+Name);
            Label(Page,Description,{0,56,880,16},12,T::Fg2);
            (this->*Build)(Page);
        };
        Label(this,tr("일반"),{16,104,200,16},12,T::Fg3);
        Label(this,tr("검색"),{16,172,200,16},12,T::Fg3);
        Label(this,tr("화면"),{16,272,200,16},12,T::Fg3);
        Label(this,tr("키보드"),{16,436,200,16},12,T::Fg3);
        Label(this,tr("정보"),{16,504,200,16},12,T::Fg3);
        Add("general",tr("일반 · 시작"),124,tr("창을 여는 방법, 알림 영역 · 전역 단축키, HC 와 주고받는 방법을 정합니다."),&SettingsDialog::generalPage);
        Add("search",tr("검색"),192,tr("검색어를 어떻게 읽고 결과를 어떻게 받을지 정합니다. 색인 범위 · 엔진은 HC 설정 › 파일 색인에서 정합니다."),&SettingsDialog::searchPage);
        Add("complete",tr("자동 완성 · 기록"),224,tr("검색어 칸 아래 후보와 최근 · 저장한 검색을 정합니다."),&SettingsDialog::completionPage);
        Add("list",tr("결과 목록"),292,tr("행 · 열 · 목록 모양을 정합니다."),&SettingsDialog::listPage);
        Add("font",tr("글꼴"),324,tr("화면 글꼴 하나가 기준이고 결과 목록 글꼴은 영역별에서 정합니다. 처음 값은 HC 설정에서 가져옵니다."),&SettingsDialog::fontPage);
        Add("dock",tr("필터 · 미리 보기"),356,tr("두 도구 창의 처음 상태와 필터 묶음 · 종류 정의를 정합니다."),&SettingsDialog::dockPage);
        Add("look",tr("모양"),388,tr("테마 · 강조색은 HC 설정을 따릅니다."),&SettingsDialog::lookPage);
        if (auto* Reader = services_.reader_) connect(Reader,&HcSettingsReader::changed,this,[this,Reader]{
            services_.product_ = Reader->Product();
            refreshTheme();
        });
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,&SettingsDialog::refreshTheme,Qt::QueuedConnection);
        Add("keys",tr("단축키"),456,tr("검색 창 안에서 쓰는 키입니다."),&SettingsDialog::keysPage);
        Add("about",tr("색인 · 정보"),524,tr("색인기 상태와 이 프로그램 정보입니다."),&SettingsDialog::aboutPage);
        footer_ = Label(this,Footer,{32,761,872,16},12,T::Fg2);
        const auto Action = [this](QString Name,QString Text,int X,int W,QString Key,auto Fn) {
            auto* B = Button(this,Name,Text,{X,753,W,32},Name=="ok" ? BarButton::Primary : BarButton::Normal);
            B->setShortcut(QKeySequence(Key));
            connect(B,&QAbstractButton::clicked,this,Fn);
        };
        Action("cancel",tr("취소(C)"),918,83,"Alt+C",&QDialog::reject);
        Action("apply",tr("적용(A)"),1008,83,"Alt+A",[this]{ apply(false); });
        Action("ok",tr("확인(O)"),1099,85,"Alt+O",[this]{ apply(true); });
        connect(find_,&QLineEdit::textChanged,this,&SettingsDialog::filter);
        SelectPage("general");
        setFocus();
    }

    void SettingsDialog::paintEvent(QPaintEvent*)
    {
        QPainter P(this);
        const auto& C = themeColorsFor(this);
        const auto Chrome = fm::style::paperFluentChrome(C);
        QLinearGradient Wash(0,0,0,31);
        Wash.setColorAt(0,Chrome.titleTop);
        Wash.setColorAt(1,Chrome.titleBottom);
        P.fillRect(rect(),C[T::Win]);
        P.fillRect(0,0,width(),32,Wash);
        P.setPen(Chrome.titleFg);
        P.setFont(face(this,12));
        P.drawText(QRect(40,0,1080,32),Qt::AlignVCenter,windowTitle());
        P.fillRect(0,32,255,704,C[T::Surface]);
        P.fillRect(255,32,1,704,C[T::Grid]);
        P.fillRect(0,31,width(),1,C[T::Grid]);
        P.fillRect(0,736,width(),64,C[T::Foot]);
        P.fillRect(0,736,width(),1,C[T::Line]);
        P.setRenderHint(QPainter::Antialiasing);
        P.setPen(QPen(Chrome.titleFg,1.5));
        P.drawEllipse(QPointF(23,15),4.5,4.5);
        P.drawLine(QLine(26,18,30,22));
        P.setPen(Qt::NoPen);
        P.setBrush(C[failure_.error_ == SettingsResult::Save ? T::Danger : T::Ok]);
        P.drawEllipse(16,765,8,8);
    }

    void SettingsDialog::mousePressEvent(QMouseEvent* Event)
    {
        if (Event->button()==Qt::LeftButton && Event->position().y()<32 && windowHandle())
            windowHandle()->startSystemMove();
        else QDialog::mousePressEvent(Event);
    }

    void SettingsDialog::SelectPage(const QString& Name)
    {
        if (!pages_.contains(Name)) return;
        if (Name != current_) {
            if (current_=="keys" && !keyCard_->isHidden()) {
                keyChanged({});
                keyCard_->hide();
                pages_["keys"]->setFixedHeight(704);
            }
            if (auto* Old = scroll_->takeWidget()) {
                Old->hide();
                Old->setParent(this);
            }
            current_ = Name;
            scroll_->setWidget(pages_[Name]);
            pages_[Name]->show();
            scroll_->verticalScrollBar()->setValue(0);
        }
        for (auto* Nav : nav_) Nav->setChecked(Nav == nav_[Name]);
    }

    void SettingsDialog::filter(const QString& Text)
    {
        const auto Needle = Text.simplified();
        QWidget* Target = nullptr;
        match_ = nullptr;
        QString First;
        for (auto* Nav : findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
            const auto Id = nav_.key(Nav);
            if (!pages_.contains(Id)) continue;
            auto* Page = pages_[Id];
            QWidget* Hit = nullptr;
            for (auto* Widget : Page->findChildren<QWidget*>()) {
                const auto Match = (Widget->accessibleName()+" "+Widget->toolTip()+" "+Widget->objectName()).contains(Needle,Qt::CaseInsensitive);
                if (!Match) continue;
                Hit = Widget;
                while (Hit->parentWidget()!=Page && !Hit->property("card").toBool()) Hit = Hit->parentWidget();
                break;
            }
            Nav->setVisible(Hit || Needle.isEmpty());
            if (Hit && First.isEmpty()) {
                Target = Hit;
                First = Id;
            }
        }
        if (Needle.isEmpty() || !Target) return;
        match_ = Target;
        SelectPage(First);
        scroll_->ensureWidgetVisible(Target);
        fm::ui::highlightSetting(Target);
    }

    bool SettingsDialog::eventFilter(QObject* Object,QEvent* Event)
    {
        if (keys_ && Object==keys_->viewport() && Event->type()==QEvent::MouseButtonRelease) {
            const auto Pos = static_cast<QMouseEvent*>(Event)->position().toPoint();
            const int Row = keys_->rowAt(Pos.y());
            keyColumn_ = 0;
            if (Row>=0 && keys_->columnAt(Pos.x())==1) {
                int X = keys_->columnViewportPosition(1)+12;
                for (const auto& Id : Commands()[Row].ids_) {
                    const auto Value = PrettyKey(page("keys")[Id].toString());
                    if (!Value.isEmpty()) {
                        X += fm::ui::keyCapSize(Value).width()+6;
                        if (Pos.x()<X) break;
                    }
                    ++keyColumn_;
                }
            }
        }
        if (Event->type()!=QEvent::KeyPress) return QDialog::eventFilter(Object,Event);
        const int Key = static_cast<QKeyEvent*>(Event)->key();
        if (Object==find_ && Key==Qt::Key_Escape && !find_->text().isEmpty()) {
            find_->clear();
            return true;
        }
        if (Object==keys_) {
            const int Row = keys_->currentRow();
            if (Row<0) return false;
            if (Key==Qt::Key_Left || Key==Qt::Key_Right) {
                const int N = Commands()[Row].ids_.size();
                keyColumn_ = (keyColumn_+N+(Key==Qt::Key_Left ? -1 : 1))%N;
                pages_["keys"]->findChild<QWidget*>("changeKey")->setToolTip(Commands()[Row].label_.split(" · ").value(keyColumn_));
                return true;
            }
            if (Key!=Qt::Key_Enter && Key!=Qt::Key_Return) return false;
            editKey(Row,keyColumn_);
            return true;
        }
        auto* Nav = qobject_cast<QAbstractButton*>(Object);
        if (Key==Qt::Key_Return || Key==Qt::Key_Enter || Key==Qt::Key_Right && Nav) {
            if (Nav) SelectPage(nav_.key(Nav));
            auto* Page = pages_[current_];
            auto* Group = match_ && match_->isVisible() && match_->property("card").toBool() ? match_ : Page;
            for (auto* Item : Group->findChildren<QWidget*>()) {
                if (Item->isVisible() && Item->isEnabled() && (Item->focusPolicy() & Qt::TabFocus)) {
                    Item->setFocus(Qt::TabFocusReason);
                    break;
                }
            }
            return true;
        }
        if (Key==Qt::Key_Up || Key==Qt::Key_Down) {
            QList<QAbstractButton*> Items;
            for (auto* B : findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly))
                if (nav_.values().contains(B) && B->isEnabled() && !B->isHidden()) Items.append(B);
            if (Items.empty()) return true;
            int I = Items.indexOf(Nav);
            I = (I + (Key==Qt::Key_Up ? -1 : 1) + Items.size()) % Items.size();
            SelectPage(nav_.key(Items[I]));
            Items[I]->setFocus();
            return true;
        }
        return QDialog::eventFilter(Object,Event);
    }

    void SettingsDialog::keyPressEvent(QKeyEvent* Event)
    {
        if (Event->key()==Qt::Key_Escape && !find_->text().isEmpty()) {
            find_->clear();
            find_->setFocus();
        } else if (Event->key()==Qt::Key_Return || Event->key()==Qt::Key_Enter) {
            if (auto* B = qobject_cast<QAbstractButton*>(focusWidget())) B->click();
            else apply(true);
        } else QDialog::keyPressEvent(Event);
    }

    void SettingsDialog::apply(bool Close)
    {
        const auto PreviousFont = services_.settings_->Current().pages_["font"].toObject();
        auto Next = draft_;
        if (Next.pages_["general"].toObject()["globalEnabled"].toBool() && page("keys")["global"].toString().isEmpty()) {
            SelectPage("keys");
            editKey(0,0);
            return;
        }
        Next.history_.SetLimit(page("complete")["historyLimit"].toInt());
        failure_ = services_.apply_ ? services_.apply_(Next) : SaveSettings(*services_.settings_,Next);
        const bool SaveError = failure_.error_ == SettingsResult::Save;
        auto Palette = footer_->palette();
        Palette.setColor(QPalette::WindowText,themeColorsFor(this)[SaveError ? T::Danger : T::Fg2]);
        footer_->setPalette(Palette);
        footer_->setText(SaveError ? failure_.message_ : Footer);
        updateGeneral();
        update();
        if (failure_.error_!=SettingsResult::None) {
            if (!SaveError) {
                find_->clear();
                SelectPage("general");
            }
            return;
        }
        const bool FontsChanged = PreviousFont != page("font");
        draft_ = services_.settings_->Current();
        if (FontsChanged) {
            InstallSearchTheme(services_.product_,page("font"));
            refreshTheme();
        }
        refreshSaved(saved_->currentRow());
        emit applied();
        if (Close) accept();
    }
}
