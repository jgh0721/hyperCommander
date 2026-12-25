#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "queryEdit.hpp"
#include "searchStyle.hpp"
#include "queryCompleter.hpp"
#include "refineBar.hpp"
#include <QShortcut>
#include "resultView.hpp"
#include "runtime/hcBridge.hpp"
#include "runtime/fontBinding.hpp"
#include "runtime/hcSettingsReader.hpp"

/// 고유 라이브러리
#include "UniqueLibs/productTheme.hpp"

/// 외부 라이브러리
#include <fmwidgets/WindowChrome.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/PaperFluentChrome.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCloseEvent>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace hc::search
{
    namespace
    {
        // WindowChrome의 WindowFrame, 크기 조절, 시스템 메뉴와 Snap 처리는 그대로 둔다.
        class TitleBar final : public fm::ui::WindowChrome
        {
        public:
            explicit TitleBar(QWidget* Window) : WindowChrome(Window, Window)
            {
                setObjectName("searchTitle");
                connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed,
                    this, &TitleBar::arrange);
                arrange();
            }

        protected:
            bool eventFilter(QObject* Object, QEvent* Event) override
            {
                const bool Handled = WindowChrome::eventFilter(Object, Event);
                if (Event->type() == QEvent::ActivationChange || Event->type() == QEvent::WindowStateChange
                    || Event->type() == QEvent::FontChange) arrange();
                return Handled;
            }

            void paintEvent(QPaintEvent*) override
            {
                using namespace fm::style;
                const auto& Colors = themeColorsFor(this);
                const auto Paper = paperFluentChrome(Colors);
                QPainter P(this);
                const bool Active = window()->isActiveWindow();
                const auto Ink = Active ? Paper.titleFg : Colors[fm::style::Token::Fg2];
                if (Active) {
                    QLinearGradient Wash(0, 0, 0, height() - 1);
                    Wash.setColorAt(0, Paper.titleTop);
                    Wash.setColorAt(1, Paper.titleBottom);
                    P.fillRect(rect(), Wash);
                } else {
                    P.fillRect(rect(), Colors[fm::style::Token::Surface]);
                }
                P.fillRect(0, height() - 1, width(), 1, Colors[fm::style::Token::Grid]);
                // Main의 16px 돋보기는 창·작업 표시줄의 문서 아이콘과 별개다.
                P.save();
                P.setRenderHint(QPainter::Antialiasing);
                P.translate(16, (height() - 16) / 2);
                P.setPen(QPen(Ink, 1.5, Qt::SolidLine, Qt::FlatCap));
                P.drawEllipse(QPointF(7, 7), 4.5, 4.5);
                P.drawLine(QLineF(10.5, 10.5, 14, 14));
                P.restore();
                P.setPen(Ink);
                const QRect Text(40, 0, std::max(0, width() - 40 - 3 * 56), height());
                P.drawText(Text, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                    fontMetrics().elidedText(window()->windowTitle(), Qt::ElideMiddle, Text.width()));
            }

        private:
            // 공용 캡션의 10px 비트맵을 축소하면 × 교차점과 사각형의 1px 선이 흐려진다.
            // Main의 8px 좌표로 직접 그린다. 최대화 상태의 복원 기호는 WindowChrome이 맡는다.
            QIcon caption(const QString& Name) const
            {
                const auto& Colors = fm::style::themeColorsFor(this);
                const auto Ink = window()->isActiveWindow() ? fm::style::paperFluentChrome(Colors).titleFg
                    : Colors[fm::style::Token::Fg2];
                QIcon Icon;
                for (int Pixels : {8, 10, 12, 14, 16, 20, 24, 32}) {
                    QPixmap Glyph(Pixels, Pixels);
                    Glyph.fill(Qt::transparent);
                    QPainter P(&Glyph);
                    P.scale(Pixels / 8., Pixels / 8.);
                    P.setRenderHint(QPainter::Antialiasing);
                    P.setPen(QPen(Ink, 1., Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
                    if (Name == "fm.window.minimize") P.drawLine(QLineF(0,4,8,4));
                    else if (Name == "fm.window.maximize") {
                        P.fillRect(0,0,8,1,Ink);
                        P.fillRect(0,7,8,1,Ink);
                        P.fillRect(0,1,1,6,Ink);
                        P.fillRect(7,1,1,6,Ink);
                    } else {
                        // Qt의 1px 대각선 전용 경로는 이웃 픽셀의 가장자리를 생략한다.
                        if (Pixels == 8) P.setPen(QPen(Ink, 1.1, Qt::SolidLine, Qt::FlatCap));
                        P.drawLine(QLineF(.5,.5,7.5,7.5));
                        P.drawLine(QLineF(.5,7.5,7.5,.5));
                        // 1배율에서는 가장자리만 평활화하고 두 대각선의 중심은 제목 글자색을 유지한다.
                        if (Pixels == 8) for (int I = 1; I <= 6; ++I) {
                            P.fillRect(I,I,1,1,Ink);
                            P.fillRect(7-I,I,1,1,Ink);
                        }
                    }
                    P.end();
                    Icon.addPixmap(Glyph);
                }
                return Icon;
            }

            void arrange()
            {
                const int Height = std::max(32, fontMetrics().height() + 10);
                setFixedHeight(Height);
                layout()->setSpacing(8);
                for (auto* Button : findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
                    Button->setFixedSize(48, Height);
                    Button->setIconSize(QSize(8, 8));
                    if (Button->objectName() != "fm.window.maximize" || !window()->isMaximized())
                        Button->setIcon(caption(Button->objectName()));
                }
            }
        };
    }

    void InstallSearchTheme(const QJsonObject& Product, const QJsonObject& Fonts)
    {
        using Manager = fm::style::ThemeManager;
        auto& Theme = Manager::instance();
        Theme.setDesign(theme::ProductDesign);
        if (!Theme.isInstalled()) Theme.install(*qApp);
        const auto General = Product["general"].toObject();
        const auto Mode = General["themeMode"].toString("light");
        Theme.setColorScheme(theme::ReadProductScheme(Product["appearance"].toObject()["watercolorTheme"].toObject()));
        Theme.setDarkTitleBar(General["darkTitleBar"].toBool(true));
        Theme.setScheme(Mode == "dark" ? Manager::Scheme::Dark : Mode == "light" ? Manager::Scheme::Light : Manager::Scheme::System);
        const FontBinding Binding(Fonts,Product);
        // 내장 뷰어의 열기와 크기 변경은 이 프로세스의 ThemeManager를 읽는다.
        // 결과 목록과 필터의 고정폭 글꼴은 FontBinding에서 별도로 가져온다.
        qApp->setProperty("searchMono",Binding.mono_);
        Theme.setMonoFont(Binding.preview_.family(),Binding.preview_.pixelSize());
        Theme.setUiFontPx(Binding.screen_.pixelSize());
        auto Font = qApp->font();
        Font.setFamily(Binding.screen_.family());
        Font.setPixelSize(Binding.screen_.pixelSize());
        qApp->setFont(Font);
    }

    SearchWindow::SearchWindow(WindowServices Services) : services_(std::move(Services))
    {
        resize(1540, 900);
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0, 0, 0, 0);
        Layout->setSpacing(0);
        Layout->addWidget(new TitleBar(this));
        setMinimumSize(920, 480);
        if (auto* Reader = services_.reader_) {
            services_.product_ = Reader->Product();
            connect(Reader,&HcSettingsReader::changed,this,[this,Reader]{
                services_.product_ = Reader->Product();
                refreshAppearance();
            });
        }
        if (services_.settings_) prefs_ = services_.settings_->Current();
        searchDefaults();
        const auto Last = prefs_.pages_["layout"].toObject();
        if (prefs_.pages_["dock"].toObject()["restore"].toBool() && !Last["geometry"].toString().isEmpty())
            restoreGeometry(QByteArray::fromBase64(Last["geometry"].toString().toLatin1()));
        const bool Restore = prefs_.pages_["general"].toObject()["open"] == "last" && !Last["lastQuery"].toString().isEmpty();
        if (Restore) {
            options_ = Last["lastOptions"].toInt();
            content_ = Last["lastContent"].toBool();
            scope_ = Last["lastScope"].toString();
        }
        session_ = new SearchSession(services_.open_,services_.peers_,this);
        buildMenus(Layout);
        buildBar(Layout);
        edit_->setFont(face(this,16));
        buildStatus(Layout);
        edit_->installEventFilter(this);
        buildCompletion();
        bindKeys();
        chooseScope(scope_);
        updateBar();
        auto* Escape = new QShortcut(QKeySequence(Qt::Key_Escape),this);
        Escape->setAutoRepeat(false);
        connect(Escape,&QShortcut::activated,this,&SearchWindow::escape);
        connect(session_, &SearchSession::changed, this, [this] {
            const auto Stats = session_->Stats();
            if (Stats["volumes"].isArray()) services_.volumes_ = Stats["volumes"].toArray();
            if (const auto& Caps = session_->Capabilities())
                changePage("layout",{{"knownOptions",int(Caps->options_ & index::SdkOptions)},{"knownService",Caps->service_ || Stats["mode"] == "service"}});
            if (!session_->TagsAvailable() && suggesting_ && candidates_.tagsAvailable_) {
                candidates_.tagsAvailable_ = false;
                updateCompletion();
            }
            if (!session_->TagsAvailable() && session_->Status() == IndexSession::State::Failed && input_.query_.Media()) {
                search(false);
                return;
            }
            if (session_->Status() == IndexSession::State::Reading && !session_->Cache().Received()) {
                selected_ = -1;
                processed_ = 0;
                pendingSearch_ = true;
            }
            if (session_->Status() == IndexSession::State::Results) {
                // 다른 PC의 드라이브는 그 PC가 답한 뒤에 안다. 필터만 다시 만들고 선택은 남긴다.
                bool Rebuild = pendingSearch_ || layout_ != session_->Layout();
                layout_ = session_->Layout();
                if (pendingSearch_) setGroups();
                else if (session_->Many()) {
                    results_->Remember();
                    if (setGroups()) Rebuild = true;
                    if (!Rebuild) results_->Forget();
                }
                if (pendingSearch_) {
                    if (!remote_ && !session_->Cache().Complete() && !session_->Everything()
                        && refine_->Stack().Plan({},false).action_ == RefinePlan::Action::Requery) {
                        stepCounts_ = {session_->Cache().ReceivedRows().size()};
                        refine();
                        return;
                    }
                }
                filterRows(Rebuild,!pendingSearch_);
                pendingSearch_ = false;
            }
            updateBar();
            {
                // Qtitan의 행 재설정이 입력 중인 검색어 칸의 포커스를 가져가기도 한다.
                const auto Focus = QApplication::focusWidget();
                QScopedValueRollback Guard(updatingResults_,Focus == edit_ || Focus == refine_->Edit());
                updateStatus();
                if (updatingResults_ && results_->isAncestorOf(QApplication::focusWidget())) Focus->setFocus();
            }
            if (session_->Status() == IndexSession::State::Results) {
                receiveRows();
                if (!remote_ && session_->Cache().Complete() && input_.query_.Valid() && !query_.trimmed().isEmpty()
                    && !prefs_.pages_["complete"].toObject()["confirmedOnly"].toBool(true)) {
                    auto History = prefs_.history_;
                    History.Record(query_, SearchHistory::Event::Completed);
                    if (History.Recent() != prefs_.history_.Recent()) persist(History);
                }
            }
        });
    }

    void SearchWindow::searchDefaults()
    {
        const auto Options = prefs_.pages_["search"].toObject();
        options_ = Options["options"].toInt();
        content_ = Options["content"].toBool();
        scope_ = Options["scope"].toString();
        input_.limit_ = Options["pageSize"].toInt(1000);
        input_.hide_ = Options["hideInaccessible"].toBool(true);
        input_.allowFallback_ = services_.automatic_ && Options["everythingFallback"].toBool();
        input_.descending_ = Options["descending"].toBool();
        const auto Sort = QStringList{"name", "path", "size", "modified"}.indexOf(Options["sort"].toString());
        input_.sort_ = Sort >= 0 ? index::SortColumn(Sort) : index::SortColumn::Name;
    }

    void SearchWindow::Present(const Launch& Request, bool AllVolumes)
    {
        if (Request.query_) query_ = *Request.query_;
        if (AllVolumes) chooseScope({});
        else if (Request.scope_) {
            hcScope_ = *Request.scope_;
            chooseScope(hcScope_);
        } else reloadPeers();
        edit_->setText(query_);
        search(true);
        if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
        show();
        raise();
        activateWindow();
        edit_->setFocus();
    }

    void SearchWindow::showEvent(QShowEvent* Event)
    {
        QWidget::showEvent(Event);
        session_->SetVisible(true);
    }

    void SearchWindow::hideEvent(QHideEvent* Event)
    {
        saveDocks();
        hideCompletion();
        session_->SetVisible(false);
        QWidget::hideEvent(Event);
    }

    bool SearchWindow::eventFilter(QObject* Object, QEvent* Event)
    {
        if (Object != edit_ && (Event->type() == QEvent::Show || Event->type() == QEvent::Hide
            || Event->type() == QEvent::Resize || Event->type() == QEvent::Move))
            QTimer::singleShot(0,this,&SearchWindow::updateDocks);
        if (Object == edit_ && Event->type() == QEvent::FocusOut && !updatingResults_) hideCompletion();
        if (Object == edit_ && Event->type() == QEvent::KeyPress && !edit_->Composing() && !QApplication::activePopupWidget()) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            if (popup_->Navigate(Key)) return true;
            if (Key->modifiers() == Qt::NoModifier && (Key->key() == Qt::Key_Down || Key->key() == Qt::Key_Up
                || Key->key() == Qt::Key_PageUp || Key->key() == Qt::Key_PageDown) && results_->Navigate(Key)) return true;
        }
        return QWidget::eventFilter(Object,Event);
    }

    void SearchWindow::keyPressEvent(QKeyEvent* Event)
    {
        if (Event->key() == Qt::Key_Escape && Event->modifiers() == Qt::NoModifier) {
            if (!Event->isAutoRepeat()) escape();
        }
        else if (!edit_->Composing() && results_->Navigate(Event)) Event->accept();
        else QWidget::keyPressEvent(Event);
    }

    const index::SearchRow* SearchWindow::selected() const
    {
        const auto& Rows = session_->Cache().Rows();
        return selected_ >= 0 && selected_ < Rows.size() ? &Rows[selected_] : nullptr;
    }

    void SearchWindow::Select(int Row)
    {
        results_->Select(Row);
    }

    // 설정 창에서 아직 적용하지 않은 다른 항목은 그대로 둔다.
    void SearchWindow::changePage(const QString& Page, const QJsonObject& Changes)
    {
        auto Merge = [&](Preferences& Target) {
            auto Values = Target.pages_[Page].toObject();
            for (auto I = Changes.begin(); I != Changes.end(); ++I) Values[I.key()] = I.value();
            Target.pages_[Page] = Values;
        };
        const auto Before = prefs_.pages_[Page].toObject();
        Merge(prefs_);
        auto* Settings = services_.settings_;
        if (!Settings || Before == prefs_.pages_[Page].toObject()) return;
        auto Draft = Settings->Draft();
        Settings->Draft() = Settings->Current();
        Merge(Settings->Draft());
        if (Settings->Apply()) Merge(Draft);
        Settings->Draft() = Draft;
    }

    bool SearchWindow::persist(const SearchHistory& History)
    {
        if (auto* Settings = services_.settings_) {
            auto Previous = Settings->Draft();
            Settings->Draft() = Settings->Current();
            Settings->Draft().history_ = History;
            auto Layout = Settings->Draft().pages_["layout"].toObject();
            Layout["lastQuery"] = query_;
            Layout["lastScope"] = scope_;
            Layout["lastOptions"] = int(input_.query_.options_);
            Layout["lastContent"] = input_.query_.content_;
            Settings->Draft().pages_["layout"] = Layout;
            const bool Saved = Settings->Apply();
            if (Saved) {
                Previous.history_ = History;
                Previous.pages_["layout"] = Layout;
            }
            Settings->Draft() = Previous;
            if (!Saved) return false;
        }
        prefs_.history_ = History;
        return true;
    }

    void SearchWindow::closeEvent(QCloseEvent* Event)
    {
        if (resident_) {
            Event->ignore();
            hide();
        } else {
            Event->accept();
            emit closed();
        }
    }
}
