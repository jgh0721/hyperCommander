#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "queryEdit.hpp"
#include "queryCompleter.hpp"
#include "previewPane.hpp"
#include "resultView.hpp"
#include "UniqueLibs/shellContextMenu.hpp"
#include "searchStyle.hpp"
#include "runtime/hcBridge.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/locationMime.hpp"

/// 외부 라이브러리
#include <fmstyle/FmStyle.h>
#include <fmstyle/MenuIcons.h>
#include <fmwidgets/StatusDot.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QClipboard>
#include <QDesktopServices>
#include <QHelpEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <QApplication>
#include <QMenu>
#include <QShortcut>
#include <QStyleOptionMenuItem>
#include <QToolTip>

namespace hc::search
{
    namespace
    {
        struct Heading { QString label_; int x_, width_, popup_; };
        const QList<Heading> Titles{
            {"파일(F)",8,71,280}, {"편집(E)",87,71,280}, {"보기(V)",166,73,268}, {"검색(S)",246,71,300},
            {"즐겨찾기(B)",325,102,280}, {"도구(T)",435,71,260}, {"도움말(H)",515,89,240}, {"설정",0,88,260}
        };
        const QStringList Sorts{"이름","경로","크기","수정한 날짜"};
        const QStringList Toggles{"case","word","path","regex"};

        class PopupStyle final : public fm::style::FmStyle
        {
        public:
            PopupStyle() : FmStyle(fm::style::Design::PaperFluent) {}
            int styleHint(StyleHint H, const QStyleOption* O, const QWidget* W, QStyleHintReturn* Out) const override
            {
                // 묶음 머리글을 구분선으로 줄이지 않는다.
                return H == SH_Menu_SupportsSections ? 1 : FmStyle::styleHint(H,O,W,Out);
            }
            int pixelMetric(PixelMetric M, const QStyleOption* O, const QWidget* W) const override
            {
                if (M == PM_MenuPanelWidth) return 1;
                if (M == PM_MenuHMargin) return 0;
                if (M == PM_MenuVMargin) return 4;
                if (M == PM_SubMenuOverlap) return -2;
                return FmStyle::pixelMetric(M,O,W);
            }
            QSize sizeFromContents(ContentsType Type, const QStyleOption* O, const QSize& S, const QWidget* W) const override
            {
                const auto* Item = qstyleoption_cast<const QStyleOptionMenuItem*>(O);
                if (Type == CT_MenuItem && Item)
                    return {W->width()-2, Item->menuItemType != QStyleOptionMenuItem::Separator ? 32 : Item->text.isEmpty() ? 9 : 24};
                return FmStyle::sizeFromContents(Type,O,S,W);
            }
        };

        class Popup final : public QMenu
        {
        public:
            Popup(QWidget* Parent, int Width) : QMenu(Parent)
            {
                auto* Style = new PopupStyle;
                Style->setParent(this);
                setStyle(Style);
                setObjectName("popup");
                setAttribute(Qt::WA_TranslucentBackground);
                setFixedWidth(Width);
            }

        protected:
            void mouseReleaseEvent(QMouseEvent* Event) override
            {
                auto* A = actionAt(Event->position().toPoint());
                if (A && A->isEnabled() && A->property("keep").toBool()) A->trigger();
                else QMenu::mouseReleaseEvent(Event);
            }

            bool event(QEvent* Event) override
            {
                if (Event->type() != QEvent::ToolTip) return QMenu::event(Event);
                auto* Tip = static_cast<QHelpEvent*>(Event);
                const auto* A = actionAt(Tip->pos());
                const auto Reason = A ? A->property("reason").toString() : QString{};
                if (Reason.isEmpty()) QToolTip::hideText();
                else QToolTip::showText(Tip->globalPos(),Reason,this);
                return true;
            }

            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                const auto& C = themeColorsFor(this);
                frame(P, rect(), C[T::Surface], C[T::Line], 8);
                for (auto* A : actions()) {
                    const auto R = actionGeometry(A);
                    if (A->isSeparator() && !A->text().isEmpty()) {
                        P.setPen(C[T::Fg3]);
                        P.setFont(face(this,12));
                        P.drawText(R.adjusted(12,0,-12,0),Qt::AlignVCenter,A->text());
                        const auto State = A->property("state").toString();
                        if (State.isEmpty()) continue;
                        const int X = R.x()+12+P.fontMetrics().horizontalAdvance(A->text())+8;
                        P.drawText(R.adjusted(X-R.x()+16,0,-12,0),Qt::AlignVCenter,State);
                        fm::ui::paintStatusDot(P,QPointF(X+4,R.y()+12),
                            fm::ui::statusColor(this,T(A->property("tone").toInt())),A->property("hollow").toBool());
                        continue;
                    }
                    if (A->isSeparator()) {
                        P.fillRect(R.x(),R.center().y(),R.width(),1,C[T::Grid]);
                        continue;
                    }
                    if (activeAction() == A || (A->menu() && A->menu()->isVisible())) P.fillRect(R,C[T::AccentSoft]);
                    P.save();
                    if (!A->isEnabled()) P.setOpacity(.45);
                    const auto Icon = QRect(R.left()+12,R.top()+8,16,16);
                    if (A->isChecked()) {
                        if (A->property("radio").toBool()) {
                            P.setPen(Qt::NoPen);
                            P.setBrush(C[T::Fg2]);
                            P.setRenderHint(QPainter::Antialiasing);
                            P.drawEllipse(QRectF(Icon).adjusted(5.5,5.5,-5.5,-5.5));
                        } else paintGlyph(&P,G::Check,Icon,C[T::Fg2]);
                    } else if (!A->icon().isNull()) A->icon().paint(&P,Icon);
                    const bool Bold = A->property("bold").toBool();
                    P.setFont(face(this,15,Bold));
                    P.setPen(C[T::Fg]);
                    const auto Label = A->text().section('\t',0,0);
                    P.drawText(R.adjusted(36,0,-12,0), Qt::AlignVCenter,
                        P.fontMetrics().elidedText(Label,Qt::ElideRight,R.width()-60));
                    P.setPen(C[T::Fg3]);
                    P.setFont(face(this,12,Bold));
                    if (A->menu()) paintGlyph(&P,G::ChevronRight,QRect(R.right()-25,R.top()+10,12,12),C[T::Fg2]);
                    else P.drawText(R.adjusted(0,0,-12,0), Qt::AlignVCenter | Qt::AlignRight, A->property("keyLabel").toString());
                    P.restore();
                }
            }
        };
    }

    void SearchWindow::buildMenus(QVBoxLayout* Layout)
    {
        auto* Bar = new Strip(this,"menuRow",40);
        Layout->addWidget(Bar);
        auto* Row = Bar->Row();
        Row->addStretch();
        for (int I = 0; I < Titles.size(); ++I) {
            const auto& Title = Titles[I];
            auto* B = new BarButton(Bar, "menu"+QString::number(I), Title.label_, Title.width_,32,
                I == 7 ? BarButton::Normal : BarButton::Flat);
            menus_.append(B);
            if (I == 7) {
                auto* Index = new BarButton(Bar,"index",{},124,32);
                Index->setToolTip(tr("색인 상태 · 도구 › 색인 상태"));
                buttons_["index"] = Index;
                connect(Index,&QToolButton::clicked,this,[this] { run("index"); });
                Row->addWidget(Index);
                B->glyph_ = G::ChevronDown;
                Row->addWidget(B);
            } else {
                B->move(Title.x_,4);
                auto* Key = new QShortcut(QKeySequence("Alt+" + Title.label_.right(2).left(1)), this);
                connect(Key,&QShortcut::activated,this,[this,I] { showMenu(I); });
            }
            connect(B,&QToolButton::clicked,this,[this,I] { showMenu(I); });
        }
    }

    void SearchWindow::bindKeys()
    {
        for (auto* Key : findChildren<QShortcut*>("searchCommand",Qt::FindDirectChildrenOnly)) delete Key;
        const auto Keys = prefs_.pages_["keys"].toObject();
        const auto Hint = [this](QString Name,QString Id) {
            auto* B = dynamic_cast<BarButton*>(findChild<QToolButton*>(Name));
            if (!B) return;
            const auto Text = CommandKey(prefs_,Id);
            const auto Space = B->width()-B->fontMetrics().horizontalAdvance(B->text())-24;
            B->hint_ = B->fontMetrics().elidedText(Text,Qt::ElideRight,Space);
            B->setToolTip(B->text()+KeySuffix(prefs_,Id));
            B->update();
        };
        Hint("refine","refine");
        Hint("tryPath","path");
        Hint("tryContent","content");
        if (auto* Follow = findChild<QToolButton*>("follow")) Follow->setToolTip(CommandKey(prefs_,"follow"));
        popup_->setProperty("keys",Keys);
        for (const auto& Row : Commands()) for (const auto& Id : Row.ids_) {
            if (Id == "global" || Keys[Id].toString().isEmpty()) continue;
            const auto Sequence = QKeySequence::fromString(Keys[Id].toString());
            auto* Key = new QShortcut(Sequence,this);
            Key->setObjectName("searchCommand");
            // Qt는 설정의 Enter(숫자판)와 기본 Enter(Return)를 별도 키로 구분한다.
            if (Sequence == QKeySequence(Qt::CTRL | Qt::Key_Enter))
                Key->setKeys({Sequence,QKeySequence(Qt::CTRL | Qt::Key_Return)});
            connect(Key,&QShortcut::activated,this,[this,Id] { run(Id); });
        }
    }

    void SearchWindow::openLocation(const QString& Path)
    {
        if (prefs_.pages_["general"].toObject()["location"] == "explorer" && !Path.startsWith("hc://")) {
            if (services_.fileAction_) services_.fileAction_("explorer",{Path});
            else if (auto* Item = ILCreateFromPathW(reinterpret_cast<LPCWSTR>(Path.utf16()))) {
                SHOpenFolderAndSelectItems(Item,0,nullptr,0);
                ILFree(Item);
            }
        } else if (services_.bridge_) services_.bridge_->OpenLocation(Path);
    }

    void SearchWindow::context(int Column, QPoint Global)
    {
        headColumn_ = Column;
        auto* Menu = new Popup(this,Column < 0 ? 290 : 240);
        fillMenu(Menu,Column < 0 ? 13 : 14);
        connect(Menu,&QMenu::aboutToHide,Menu,&QMenu::deleteLater);
        Menu->popup(Global);
    }

    void SearchWindow::showMenu(int Index)
    {
        auto* B = Index < 8 ? menus_[Index] : buttons_["scope"];
        reloadPeers();
        const bool Peers = Index == 8 && !computers_.empty();
        auto* Menu = new Popup(this, Peers ? 400 : Index < 8 ? Titles[Index].popup_ : 280);
        fillMenu(Menu,Index);
        if (Menu->isEmpty()) { Menu->deleteLater(); return; }
        B->setProperty("active",true);
        B->update();
        connect(Menu,&QMenu::aboutToHide,this,[Menu,B] {
            B->setProperty("active",false);
            B->update();
            Menu->deleteLater();
        });
        auto At = B->mapToGlobal(QPoint(0,B->height()+(Peers ? 4 : 2)));
        if (Index == 7 || Peers) At.rx() += B->width() - Menu->width() + (Peers ? 3 : 0);
        Menu->popup(At);
    }

    void SearchWindow::fillMenu(QMenu* Menu, int Index)
    {
        const auto Keys = prefs_.pages_["keys"].toObject();
        auto Add = [&](QString Label, QString Id = {}, QString Icon = {}, QString Key = {}, bool Enabled = true) {
            if (Keys.contains(Id)) Key = Keys[Id].toString().replace("Down","↓");
            auto* A = Menu->addAction(Label);
            A->setProperty("keyLabel",Key);
            A->setObjectName(Id);
            const auto Reason = Id.isEmpty() ? QString{} : denied(Id);
            A->setProperty("reason",Reason);
            A->setEnabled(!Id.isEmpty() && Enabled && Reason.isEmpty() && (!buttons_.contains(Id) || buttons_[Id]->isEnabled()));
            if (!Icon.isEmpty()) A->setIcon(fm::style::menuIcon(Icon,Menu));
            connect(A,&QAction::triggered,this,[this,Id] { run(Id); });
            return A;
        };
        auto Check = [](QAction* A, bool On, bool Radio = false) {
            A->setCheckable(true);
            A->setChecked(On);
            A->setProperty("radio",Radio);
        };
        auto Sub = [&](QString Label, int Id, QString Icon = {}) {
            auto* Child = new Popup(Menu, Id == 8 && !computers_.empty() ? 400 : Id == 8 || Id == 12 ? 280 : 240);
            Child->setTitle(Label);
            if (!Icon.isEmpty()) Child->setIcon(fm::style::menuIcon(Icon, Menu));
            Menu->addMenu(Child);
            fillMenu(Child,Id);
            return Child;
        };
        auto Save = [&] { Add("지금 검색 저장…","save","star"); };
        switch (Index) {
        case 0:
            Add("열기","open","open","Enter",selected())->setProperty("bold",true);
            Add("원본 위치 열기","location","folder",{},services_.bridge_ && selected());
            Add("HC 패널로 보내기","send","twopanel");
            Add("탐색기 메뉴…","shell","layout","Shift+Enter",selected());
            Menu->addSeparator();
            Save();
            Menu->addSeparator();
            Add("창 닫기","close","wsclose","Alt+F4");
            Add("HyperSearch 끝내기","exit","power");
            break;
        case 1:
            Add("실행 취소","undo","undo","Ctrl+Z",edit_->isUndoAvailable());
            Add("다시 실행","redo","redo","Ctrl+Y",edit_->isRedoAvailable());
            Menu->addSeparator();
            Add("잘라내기","cut","cut","Ctrl+X",edit_->hasSelectedText());
            Add("복사","copy","copy","Ctrl+C",edit_->hasSelectedText() || selected());
            Add("붙여넣기","paste","paste","Ctrl+V");
            Menu->addSeparator();
            Add("모두 선택","all",{},"Ctrl+A");
            Menu->addSeparator();
            Sub("경로 복사",12);
            Add("검색 초기화","resetSearch",{},"Esc");
            break;
        case 2:
            Check(Add("필터 창","filter"),buttons_["filter"]->isChecked());
            Check(Add("미리 보기 창","preview"),buttons_["preview"]->isChecked());
            Menu->addSeparator();
            for (auto Id : {"one","two","autoLines"}) Check(Add(buttons_[Id]->text(),Id),buttons_[Id]->isChecked(),true);
            Menu->addSeparator();
            Sub("정렬",10)->setIcon(fm::style::themedGlyphIcon(G::SortAscending,Menu));
            Sub("열",11,"table");
            Menu->addSeparator();
            Check(Add("선택 따라가기","follow"),preview_->Following());
            Menu->addSeparator();
            Add("글꼴 · 모양…","theme","font");
            break;
        case 3:
            Add("다시 찾기","refresh","refresh");
            Add("결과 안에서 찾기","refine","find");
            Add("자동 완성 열기","complete");
            Add("최근 검색","recent");
            Menu->addSeparator();
            Check(Add("이름","name"),!input_.query_.content_,true);
            Check(Add("내용","content"),input_.query_.content_,true);
            Menu->addSeparator();
            for (int I = 0; I < Toggles.size(); ++I)
                Check(Add(QStringList{"대소문자 구분","단어 단위","경로까지 찾기","정규식"}[I],Toggles[I]),options_ & (1u << I));
            Menu->addSeparator();
            Sub("범위",8,"locate");
            break;
        case 4:
            Save();
            Menu->addSeparator();
            for (const auto& Saved : prefs_.history_.Saved())
                Menu->addAction(Saved.name_,this,[this,Saved] { restore(Saved); });
            Menu->addSeparator();
            Add("저장한 검색 관리…",{},"gear");
            break;
        case 5:
            Add("HyperCommander 열기","hc","twopanel");
            Add("색인 상태…","index","findindex");
            Menu->addSeparator();
            Add("설정…","settings","gear");
            break;
        case 6:
            Add("단축키 목록",{},"keyboard");
            Menu->addSeparator();
            Add("HyperSearch 정보",{},"info");
            break;
        case 7:
            Add("설정 열기…","settings","gear")->setProperty("bold",true);
            Menu->addSeparator();
            for (auto Label : {"일반 · 시작","검색","자동 완성 · 기록","결과 목록","글꼴","필터 · 미리 보기","모양","단축키","색인 · 정보"})
                Add(Label);
            break;
        case 8:
            fillScopes(Menu);
            break;
        case 10:
            for (int I = 0; I < Sorts.size(); ++I) Check(Add(Sorts[I],"sort"+QString::number(I),{},{},!(input_.query_.content_ && I == 1)),int(input_.sort_) == I && !input_.byPc_,true);
            if (session_->Many()) Check(Add("PC","sort"+QString::number(ResultModel::Pc)),input_.byPc_,true);
            Menu->addSeparator();
            Check(Add("오름차순","asc"),!input_.descending_,true);
            Check(Add("내림차순","desc"),input_.descending_,true);
            break;
        case 11:
            for (int I = 0; I <= ResultModel::Attributes; ++I)
                Check(Add(results_->Model()->Heading(I),"column"+QString::number(I),{},{},
                    I && !(I == 1 && results_->IsTwoLine())),results_->Visible(I));
            break;
        case 12:
            Add("전체 경로","full",{},"Ctrl+Shift+C",selected());
            Add("이름","fileName",{},{},selected());
            Add("상위 폴더 경로","parent",{},{},selected());
            break;
        case 13:
            Add("열기","open","open","Enter",selected())->setProperty("bold",true);
            Add("원본 위치 열기","location","folder","Ctrl+Enter",services_.bridge_ && selected());
            Add("HC 패널로 보내기","send","twopanel");
            Menu->addSeparator();
            Add("복사","copyFiles","copy","Ctrl+C");
            Sub("경로 복사",12);
            Menu->addSeparator();
            Add("연결 프로그램 선택…","openWith",{},{},selected() && !(selected()->attributes_ & FILE_ATTRIBUTE_DIRECTORY));
            Add("Windows 속성…","properties","open","Alt+Enter");
            Menu->addSeparator();
            Add("탐색기 메뉴…","shell","layout","Shift+Enter");
            break;
        case 15: {
            const bool Have = !preview_->Current().path_.isEmpty();
            Check(Add("선택 따라가기","follow"),preview_->Following());
            Menu->addSeparator();
            Add("연결 프로그램 선택…","pvOpenWith",{},{},Have);
            Add("경로 복사","pvCopy","copy","Ctrl+Shift+C",Have);
            Menu->addSeparator();
            Add("미리 보기 설정…","pvSettings","gear");
            break;
        }
        case 14:
            Add("오름차순 정렬","headAsc",{},{},sortable(headColumn_))->setIcon(fm::style::themedGlyphIcon(G::SortAscending,Menu));
            Add("내림차순 정렬","headDesc",{},{},sortable(headColumn_));
            Menu->addSeparator();
            Sub("열 표시",11,"table");
            Menu->addSeparator();
            Add("이 열 너비 맞춤","fit");
            Add("모든 열 너비 맞춤","fitAll");
            Add("열 너비 초기화","resetWidths");
            break;
        }
    }

    void SearchWindow::restore(const SavedSearch& Saved)
    {
        const auto Before = scope_;
        chooseScope(Saved.scope_);
        // 저장한 PC가 모두 등록 해제되었으면 다른 곳을 대신 찾지 않고 범위를 고르게 한다.
        const bool Gone = notice_ == PeerNotice::Dropped && scope_.isEmpty() && !SearchScope::Parse(Saved.scope_).Find({});
        if (Gone) {
            notice_ = PeerNotice::Unregistered;
            scope_ = Before;
        }
        options_ = Saved.options_;
        content_ = Saved.content_;
        auto Source = Saved.query_;
        QList<Condition> Restored;
        // 본문 모드는 문구 하나만 서버에 보낸다. 저장 당시 뒤에 붙인 필터는 수신 행에 다시 적용한다.
        if (content_ && Source.startsWith("content:\"")) {
            const auto End = Source.lastIndexOf('"');
            if (End > 8) {
                const auto Suffix = Source.mid(End+1).trimmed();
                Source = Source.mid(9,End-9);
                if (!Suffix.isEmpty()) {
                    const auto Filters = ParseQuery(Suffix);
                    for (const auto& Term : Filters.tokens_) {
                        const auto Expression = Suffix.mid(Term.range_.start_,Term.range_.length_);
                        Condition Chip{Term.key_,Term.value_,Expression};
                        for (const auto& Group : prefs_.facets_)
                            for (const auto& Item : Group.options_)
                                if (Item.expression_ == Expression) Chip = {Group.chip_,Item.label_,Expression};
                        Restored.append(Chip);
                    }
                }
            }
        }
        edit_->setText(Source);
        SetConditions(Restored);
        if (Gone) {
            readQuery(true);
            session_->Cancel();
            updateBar();
            updateStatus();
            showMenu(8);
            return;
        }
        search(true);
    }

    void SearchWindow::recordOpen(const QString& Query)
    {
        auto History = prefs_.history_;
        History.Record(Query,SearchHistory::Event::Opened);
        persist(History);
    }

    void SearchWindow::fileAction(const QString& Id, bool Preview)
    {
        if (!selected() && !Preview) return;
        // 다른 PC의 항목은 언제나 hc 주소로 다룬다. 같은 경로가 이 PC에도 있을 수 있다.
        const auto Address = [this](const index::SearchRow& Row) {
            const auto Uri = originOf(&Row).uri_;
            return Uri.isEmpty() ? QDir::toNativeSeparators(Row.path_) : Uri;
        };
        const auto& Shown = preview_->Origin().uri_;
        const auto Current = !Preview ? Address(*selected()) :
            Shown.isEmpty() ? QDir::toNativeSeparators(preview_->Current().path_) : Shown;
        QStringList Paths;
        const bool Multiple = Id == "copyFiles" || Id == "full" || Id == "fileName" || Id == "parent" || Id == "shell";
        if (Multiple && !Preview)
            for (const auto I : results_->Selected()) Paths << Address(session_->Cache().Rows().at(I));
        if (Paths.isEmpty()) Paths << Current;
        const auto Remote = [](const QString& Path) { return Path.startsWith("hc://"); };
        if (Id == "full" || Id == "fileName" || Id == "parent") {
            for (auto& Path : Paths) {
                if (Id == "fileName") Path = QFileInfo(Remote(Path) ? PeerPath(Path) : Path).fileName();
                else if (Id == "parent") Path = Remote(Path) ? Path.section('/',0,-2) :
                    QDir::toNativeSeparators(QFileInfo(Path).absolutePath());
            }
            QApplication::clipboard()->setText(Paths.join("\r\n"));
        } else if (Id == "copyFiles" && std::any_of(Paths.cbegin(),Paths.cend(),Remote)) {
            auto* Data = new QMimeData;
            Data->setData(remote::LocationMime,remote::EncodeLocations(Paths));
            QApplication::clipboard()->setMimeData(Data);
        } else if (Remote(Current)) {
            // 이 PC에서만 쓰는 명령은 denied가 먼저 막는다. 여기서는 여는 일만 한다.
            if (Id != "open") return;
            const bool Opened = services_.openPeer_ && services_.openPeer_(Current);
            if (!Opened && services_.bridge_) services_.bridge_->OpenLocation(Current);
            if ((Opened || services_.bridge_) && input_.query_.Valid()) recordOpen(query_);
        } else if (Id == "copyFiles") {
            QList<QUrl> Urls;
            for (const auto& Path : Paths) Urls << QUrl::fromLocalFile(Path);
            auto* Data = new QMimeData;
            Data->setUrls(Urls);
            QApplication::clipboard()->setMimeData(Data);
        } else if (services_.fileAction_) {
            if (services_.fileAction_(Id,Paths) && Id == "open" && input_.query_.Valid()) recordOpen(query_);
        } else if (Id == "open") {
            if (QDesktopServices::openUrl(QUrl::fromLocalFile(Current)) && input_.query_.Valid()) recordOpen(query_);
        } else if (Id == "shell") {
            POINT At{};
            GetCursorPos(&At);
            auto* Owner = reinterpret_cast<void*>(winId());
            if (!OpenShellContextMenuForObjects(Paths,At.x,At.y,Owner) && Paths.size() > 1)
                OpenShellContextMenuForObjects({Current},At.x,At.y,Owner);
        } else if (Id == "properties") {
            SHELLEXECUTEINFOW Info{sizeof(SHELLEXECUTEINFOW)};
            Info.hwnd = reinterpret_cast<HWND>(winId());
            Info.fMask = SEE_MASK_INVOKEIDLIST;
            Info.lpVerb = L"properties";
            Info.lpFile = reinterpret_cast<LPCWSTR>(Current.utf16());
            Info.nShow = SW_SHOWNORMAL;
            ShellExecuteExW(&Info);
        } else if (Id == "openWith") {
            OPENASINFO Info{reinterpret_cast<LPCWSTR>(Current.utf16()),nullptr,OAIF_EXEC};
            SHOpenWithDialog(reinterpret_cast<HWND>(winId()),&Info);
        }
    }

    void SearchWindow::run(const QString& Id)
    {
        if ((buttons_.contains(Id) && !buttons_[Id]->isEnabled()) || !denied(Id).isEmpty()) return;
        if (Id == "follow") preview_->ToggleFollow();
        else if (Id == "pvMore") {
            auto* More = preview_->findChild<QAbstractButton*>("pvMore");
            auto* Menu = new Popup(this,290);
            fillMenu(Menu,15);
            connect(Menu,&QMenu::aboutToHide,Menu,&QMenu::deleteLater);
            Menu->popup(More->mapToGlobal(QPoint(More->width()-Menu->width(),-2-Menu->sizeHint().height())));
        } else if (Id == "pvSettings") {
            emit settingsPageRequested("dock");
            RequestSettings();
        } else if (Id.startsWith("pv")) {
            const auto& Item = preview_->Current();
            if (Item.path_.isEmpty()) return;
            const auto& Uri = preview_->Origin().uri_;
            const auto Path = Uri.isEmpty() ? QDir::toNativeSeparators(Item.path_) : Uri;
            if (Id == "pvLocation") {
                openLocation(Path);
            } else if (Id == "pvOpen" && (Item.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
                if (services_.bridge_) services_.bridge_->SendToPanel(Path,true,true);
            } else fileAction(Id == "pvCopy" ? "full" : Id == "pvOpenWith" ? "openWith" : "open",true);
        } else if (Id == "close") close();
        else if (Id == "exit") emit closed();
        else if (Id == "filter" || Id == "preview" || Id == "refine") toggleDock(Id);
        else if (Id == "one" || Id == "two" || Id == "autoLines") {
            results_->SetLines(Id == "one" ? 1 : Id == "two" ? 2 : 3);
            syncLineButtons();
        } else if (Id.startsWith("column")) results_->Toggle(Id.mid(6).toInt());
        else if (Id == "fit" || Id == "fitAll") results_->Fit(Id == "fit" ? headColumn_ : -1);
        else if (Id == "resetWidths") results_->ResetWidths();
        else if (Id == "headAsc" || Id == "headDesc") {
            sortBy(headColumn_,Id == "headDesc");
        } else if (Id == "settings") RequestSettings();
        else if (Id == "save") save();
        else if (Id == "undo") edit_->undo();
        else if (Id == "redo") edit_->redo();
        else if (Id == "copy" && edit_->hasSelectedText()) edit_->copy();
        else if (Id == "copy") fileAction("copyFiles");
        else if (Id == "cut") edit_->cut();
        else if (Id == "paste") edit_->paste();
        else if (Id == "all") edit_->selectAll();
        else if (Id == "scope") showMenu(8);
        else if (Id == "recent" || Id == "complete") {
            if (edit_->Composing()) return;
            edit_->setFocus();
            if (Id == "recent") {
                edit_->end(false);
                if (!edit_->text().isEmpty() && !edit_->text().endsWith(' ')) edit_->insert(" ");
            }
            complete(true);
        }
        else if (Id == "resetSearch") resetSearch();
        else if (Id == "clear") {
            edit_->clear();
            edit_->setFocus();
            search(true);
        } else if (Toggles.contains(Id)) {
            options_ ^= 1u << Toggles.indexOf(Id);
            search(true);
        } else if (Id == "name" || Id == "content") {
            content_ = Id == "content";
            if (!content_ && query_.trimmed().startsWith("content:",Qt::CaseInsensitive)) edit_->setText(input_.query_.expression_);
            search(true);
        } else if (Id.startsWith("sort")) sortBy(Id.mid(4).toInt(),input_.descending_);
        else if (Id == "asc" || Id == "desc") {
            input_.descending_ = Id == "desc";
            search(true);
        } else if (Id == "reconnect" || Id == "dropPc") reconnectPeers(Id == "dropPc");
        else if (Id == "dismiss") {
            notice_ = PeerNotice::None;
            updateStatus();
        } else if (Id == "refresh") search(true);
        else if (Id == "start") session_->Retry(true);
        else if (Id == "fallback") session_->Fallback();
        else if (Id == "unfilter") SetConditions({});
        else if (Id == "index" || Id == "theme" || Id == "hc" || Id == "addPc") {
            if (!services_.bridge_) return;
            if (Id == "hc") services_.bridge_->OpenCommander();
            else if (Id == "addPc") services_.bridge_->OpenSettings(HcBridge::Page::AddPc);
            else services_.bridge_->OpenSettings(Id == "index" ? HcBridge::Page::FileIndex : HcBridge::Page::Theme);
        } else if (const auto* Row = selected()) {
            const auto Uri = originOf(Row).uri_;
            const auto Path = Uri.isEmpty() ? QDir::toNativeSeparators(Row->path_) : Uri;
            if (Id == "location") openLocation(Path);
            else if (Id == "send" && services_.bridge_)
                services_.bridge_->SendToPanel(Path,Row->attributes_ & FILE_ATTRIBUTE_DIRECTORY,
                    prefs_.pages_["general"].toObject()["send"] != "active");
            else if (Id == "open" && (Row->attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
                if (services_.bridge_) services_.bridge_->SendToPanel(Path,true,true,
                    [Window = QPointer<SearchWindow>(this), Query = input_.query_.Valid() ? query_ : QString{}] {
                        if (Window && !Query.isEmpty()) Window->recordOpen(Query);
                    });
            }
            else fileAction(Id);
        }
    }
}
