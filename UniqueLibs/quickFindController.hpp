#pragma once
#include "productFont.hpp"
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productDefaults.hpp"
#include "quickFindSettings.hpp"
#include "quickFindHighlight.hpp"
#include "commandMgr.hpp"
#include "settings/appSettings.hpp"
#include "UIs/cmpPanel.hpp"
#include "UIs/Components/cmpView.hpp"
#include "UIs/Components/documentPage.hpp"
#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QAction>
#include <QFrame>
#include <QFileInfo>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QPainter>
#include <QProcess>
#include <QSignalBlocker>
#include <QTimer>
#include <QTreeWidget>
#include <QToolButton>
#include <QStyle>
#include <QStyleOptionToolButton>
#include <QPainterPath>
#include <QVBoxLayout>
#include <functional>
#include <QtitanGrid.h>
#include <windows.h>

namespace hc::ui {
class QuickFindMode final : public QToolButton {
public:
    explicit QuickFindMode(QWidget* Parent) : QToolButton(Parent) {}
protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOptionToolButton Option; initStyleOption(&Option); Option.text.clear(); Option.icon = {};
        QPainter Painter(this); style()->drawComplexControl(QStyle::CC_ToolButton, &Option, &Painter, this);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Qt::NoPen); Painter.setBrush(palette().color(QPalette::Highlight));
        const qreal X = width() / 2.0, Y = 2;
        QPainterPath Glyph;
        if (property("cursorMode").toBool()) {
            Glyph.moveTo(X - 5, Y + 3); Glyph.lineTo(X, Y + 3); Glyph.lineTo(X, Y);
            Glyph.lineTo(X + 5, Y + 5); Glyph.lineTo(X, Y + 9); Glyph.lineTo(X, Y + 6); Glyph.lineTo(X - 5, Y + 6);
        } else {
            Glyph.moveTo(X - 6, Y); Glyph.lineTo(X + 6, Y); Glyph.lineTo(X + 2, Y + 5);
            Glyph.lineTo(X + 2, Y + 8); Glyph.lineTo(X - 1, Y + 9); Glyph.lineTo(X - 1, Y + 5);
        }
        Glyph.closeSubpath(); Painter.drawPath(Glyph);
        Painter.setFont(hc::theme::ScaledDialogFont(8.0 / 15)); Painter.setPen(palette().color(QPalette::ButtonText));
        Painter.drawText(QRect(0, height() - 10, width(), 10), Qt::AlignCenter, "Ctrl+S");
    }
};
class QuickFindProgress final : public QWidget {
public:
    explicit QuickFindProgress(QLineEdit* Input) : QWidget(Input), input_(Input)
    {
        setObjectName("hc.quickFind.progress");
        setAttribute(Qt::WA_TransparentForMouseEvents); setFocusPolicy(Qt::NoFocus);
        setAccessibleName(tr("색인 검색 결과를 가져오는 중"));
        animation_.setInterval(30);
        connect(&animation_, &QTimer::timeout, this, [this] { update(); });
        hide();
    }
    void Place() { setGeometry(2, qMax(0, input_->height() - 5), qMax(0, input_->width() - 4), 2); }
    void SetBusy(bool Busy)
    {
        if (Busy == animation_.isActive()) return;
        input_->setProperty("hc.quickFind.busy", Busy);
        if (Busy) { Place(); elapsed_.start(); show(); raise(); animation_.start(); }
        else { animation_.stop(); hide(); }
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        const int Length = qMax(24, width() / 4);
        const int X = int((elapsed_.elapsed() % 1100) * (width() + Length) / 1100) - Length;
        Painter.fillRect(QRect(X, 0, Length, height()), palette().color(QPalette::Highlight));
    }
private:
    QLineEdit* input_;
    QTimer animation_;
    QElapsedTimer elapsed_;
};

class QuickFindController final : public QObject, public QAbstractNativeEventFilter {
public:
    QuickFindController(QWidget* Window, QLineEdit* Find, std::function<CmpPanel*()> Panel,
        std::function<void(const QString&)> Open)
        : QObject(Window), window_(Window), find_(Find), panel_(std::move(Panel)), open_(std::move(Open))
    {
        setObjectName("hc.quickFind.controller");
        progress_ = new QuickFindProgress(Find);
        leadingAction_ = Find->actions().isEmpty() ? nullptr : Find->actions().last();
        mode_ = new QuickFindMode(Find); mode_->setObjectName("hc.quickFind.mode");
        mode_->setFocusPolicy(Qt::NoFocus); mode_->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        mode_->setText("Ctrl+S"); mode_->setIconSize(QSize(12, 12));
        const auto RefreshMode = [this] {
            mode_->setFont(hc::theme::ScaledDialogFont(13.0 / 15));
            mode_->update();
        };
        RefreshMode();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, RefreshMode);
        mode_->hide(); connect(mode_, &QToolButton::clicked, this, [this] { toggleMode(); find_->setFocus(); });
        debounce_.setSingleShot(true); debounce_.setInterval(180);
        connect(&debounce_, &QTimer::timeout, this, [this] { searchEverything(); });
        connect(Find, &QLineEdit::textChanged, this, [this] { if (!composing_) apply(); });
        qApp->installEventFilter(this); qApp->installNativeEventFilter(this);
    }
    ~QuickFindController() override
    {
        qApp->removeEventFilter(this); qApp->removeNativeEventFilter(this);
        cancel();
    }
    void Synchronize()
    {
        if (applying_) return;
        auto* Panel = panel_();
        auto* View = Panel ? Panel->GetFocusView(Panel->CurrentTabIndex()) : nullptr;
        auto* Page = Panel ? Panel->Document() : nullptr;
        if (documentMode_ && Page && Page == source_) { updateDocument(Page); return; }
        if (documentMode_) {
            disconnect(documentChanged_);
            documentMode_ = false;
            find_->setEnabled(true);
            find_->setPlaceholderText(find_->property("hc.folderHint").toString());
        }
        const auto Path = Panel ? Panel->CurrentPath() : QString{};
        // 조합을 확정하기 전의 본문은 검색 질의와 다르다. 같은 화면의 목록 갱신은 입력기에 맡긴다.
        if (View == source_ && Path == sourcePath_ && (composing_ || !preedit_.isEmpty())) return;
        if (quick_ && View == source_ && Path == sourcePath_ &&
            (scope_ == "everything" || (cursor_ && Panel->Search().isEmpty()))) return;
        if (auto* OldView = qobject_cast<CGridView*>(source_.data()); OldView && View != source_)
            if (auto* Old = qobject_cast<CFSModel*>(OldView->BaseModel())) Old->StopEverythingSearch();
        if (source_) {
            source_->setProperty("hc.quickFind.withinBase", within_ ? baseQuery_ : QString{});
            source_->setProperty("hc.quickFind.withinText", find_->text());
            source_->setProperty("hc.quickFind.withinCursor", cursor_);
        }
        cancel(); within_ = false; preedit_.clear(); composing_ = false; source_ = View; sourcePath_ = Path; observeSearchProgress();
        if (Page) {
            if (!find_->property("hc.folderHint").isValid()) find_->setProperty("hc.folderHint", find_->placeholderText());
            documentMode_ = true;
            quick_ = cursor_ = false;
            scope_ = "panel";
            source_ = Page;
            const QSignalBlocker Block(find_);
            const auto Text = Page->property("hc.quickFind.withinText").toString();
            if (find_->text() != Text) find_->setText(Text);
            updateModeHint();
            updateDocument(Page);
            documentChanged_ = connect(Page, &CDocumentPage::changed, this, [this, Page] {
                if (find_ && Page == source_) updateDocument(Page);
            });
            return;
        }
        const auto* Grid = qobject_cast<CGridView*>(View);
        const auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
        if (Model && Model->IsSearchResults()) {
            quick_ = true; cursor_ = false; scope_ = "everything";
            baseQuery_ = View->property("hc.quickFind.withinBase").toString();
            within_ = !baseQuery_.isEmpty() && baseQuery_.normalized(QString::NormalizationForm_C) == Model->EverythingQuery();
            if (within_) cursor_ = View->property("hc.quickFind.withinCursor").toBool();
            const QSignalBlocker Block(find_);
            const auto Text = within_ ? View->property("hc.quickFind.withinText").toString() : Model->EverythingQuery();
            if (find_->text() != Text) find_->setText(Text);
            updateModeHint(); updateHighlight(qobject_cast<CGridView*>(View), find_->text()); updateSearchProgress(); return;
        }
        quick_ = Panel && !Panel->SearchMatch().isEmpty(); scope_ = "panel"; cursor_ = false;
        const QSignalBlocker Block(find_);
        const auto Text = Panel ? Panel->Search() : QString{};
        if (find_->text() != Text) find_->setText(Text);
        updateModeHint();
        if (bookPage()) {
            if (!find_->property("hc.folderHint").isValid()) find_->setProperty("hc.folderHint",find_->placeholderText());
            find_->setPlaceholderText(tr("책장에서 제목 · 작가 찾기  Ctrl+F"));
        } else if (find_->placeholderText() == tr("책장에서 제목 · 작가 찾기  Ctrl+F"))
            find_->setPlaceholderText(find_->property("hc.folderHint").toString());
    }
    bool bookPage() const { return source_ && (source_->objectName() == "books.shelf" || source_->objectName() == "books.info"); }
    void FocusEverything()
    {
        if (documentMode_ || bookPage()) { FocusStandard(); return; }
        if (quick_ && scope_ == "everything" && within_) {
            within_ = false; cursor_ = false;
            { const QSignalBlocker Block(find_); find_->setText(baseQuery_); }
            if (auto* Panel = panel_()) { applying_ = true; Panel->SetSearch({}); applying_ = false; }
            updateModeHint(); updateHighlight(qobject_cast<CGridView*>(source_.data()), baseQuery_);
            find_->setFocus(Qt::ShortcutFocusReason); find_->selectAll(); return;
        }
        auto Config = configuration(); Config.scope_ = "everything"; begin(Config); find_->selectAll();
    }
    void FocusStandard()
    {
        if (documentMode_) {
            if (find_->isEnabled()) { find_->setFocus(Qt::ShortcutFocusReason); find_->selectAll(); }
            return;
        }
        if (!bookPage() && configuration().scope_ == "everything") { FocusEverything(); return; }
        if (auto* Panel = panel_()) { applying_ = true; Panel->StopEverythingSearch(); applying_ = false; }
        quick_ = false; cursor_ = false; within_ = false; scope_ = "panel"; composing_ = false; preedit_.clear(); cancel();
        find_->setPlaceholderText(bookPage() ? tr("책장에서 제목 · 작가 찾기  Ctrl+F") : tr("현재 폴더에서 찾기  Ctrl+F"));
        updateModeHint();
        if (auto* Panel = panel_()) Panel->SetSearch(find_->text());
        find_->setFocus(Qt::ShortcutFocusReason); find_->selectAll();
    }
protected:
    bool nativeEventFilter(const QByteArray& Type, void* Message, qintptr*) override
    {
        if (Type != "windows_generic_MSG" && Type != "windows_dispatcher_MSG") return false;
        const auto* Native = static_cast<MSG*>(Message);
        if (Native->message == WM_IME_STARTCOMPOSITION && listView(QApplication::focusWidget())) {
            const auto Config = configuration();
            if (Config.enabled_ && (Config.activation_ == "typing" ||
                (QApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier)) == (Qt::ControlModifier | Qt::AltModifier))) {
                // Move focus before the Windows input context starts composing.
                // Moving it after the first preedit would reset that context.
                begin(Config);
            }
        }
        return false;
    }
    bool eventFilter(QObject* Object, QEvent* Event) override
    {
        auto* Widget = qobject_cast<QWidget*>(Object);
        if (Object == find_) {
            if (Event->type() == QEvent::Resize || Event->type() == QEvent::Show) { progress_->Place(); placeMode(); }
            if (documentMode_) {
                // 조합 중인 한글은 입력창에서 확정한 다음의 Enter로 찾는다.
                if (Event->type() == QEvent::InputMethod) composing_ = !static_cast<QInputMethodEvent*>(Event)->preeditString().isEmpty();
                if (composing_ || (Event->type() != QEvent::KeyPress && Event->type() != QEvent::ShortcutOverride)) return false;
                const auto* Key = static_cast<QKeyEvent*>(Event);
                const bool Escape = Key->key() == Qt::Key_Escape;
                if (!Escape && Key->key() != Qt::Key_Return && Key->key() != Qt::Key_Enter) return false;
                Event->accept();
                if (Event->type() == QEvent::KeyPress) {
                    auto* Panel = panel_();
                    auto* Page = Panel ? Panel->Document() : nullptr;
                    if (Page && Page == source_) {
                        if (Escape) { find_->clear(); Page->Document()->Focus(); }
                        else if (!find_->text().isEmpty()) Page->SearchFor(find_->text());
                    }
                }
                return true;
            }
            if (Event->type() == QEvent::InputMethod) {
                preedit_ = static_cast<QInputMethodEvent*>(Event)->preeditString();
                composing_ = !preedit_.isEmpty();
                // Run after QLineEdit has processed commit/replacement text.
                QTimer::singleShot(0, this, [this] {
                    if (!composing_ || scope_ == "everything" || configuration().everythingKorean_) apply();
                });
            }
            if (!composing_ && (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) &&
                static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape) {
                Event->accept();
                if (Event->type() == QEvent::KeyPress) {
                    if (within_) { leaveWithin(); return true; }
                    find_->clear(); quick_ = false; cancel();
                    updateModeHint();
                    returnToList();
                }
                return true;
            }
            if ((Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) &&
                (configuration().enabled_ || (quick_ && scope_ == "everything"))) {
                const auto* Key = static_cast<QKeyEvent*>(Event);
                if (Key->keyCombination() == hc::defaults::AuxiliaryShortcut("quickFind.toggleMode")) {
                    Event->accept();
                    if (Event->type() == QEvent::KeyPress && !Key->isAutoRepeat()) {
                        toggleMode();
                    }
                    return true;
                }
            }
            if (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) {
                const auto* Key = static_cast<QKeyEvent*>(Event);
                if (!composing_ && (Key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier &&
                    (Key->key() == Qt::Key_PageUp || Key->key() == Qt::Key_PageDown ||
                        (quick_ && scope_ == "everything" && (Key->key() == Qt::Key_Home || Key->key() == Qt::Key_End)))) {
                    Event->accept();
                    if (Event->type() == QEvent::KeyPress) if (auto* View = qobject_cast<CGridView*>(source_.data())) {
                        auto* Grid = View->BaseView();
                        if (Key->key() == Qt::Key_PageUp) Grid->navigatePageUp();
                        else if (Key->key() == Qt::Key_PageDown) Grid->navigatePageDown();
                        else if (Grid->getRowCount()) Grid->setFocusedRowIndex(Key->key() == Qt::Key_Home ? 0 : Grid->getRowCount() - 1);
                    }
                    return true;
                }
                // Function keys operate on the focused result, even while the query owns focus.
                if (!composing_ && Key->key() >= Qt::Key_F1 && Key->key() <= Qt::Key_F35) {
                    Event->accept();
                    if (Event->type() == QEvent::KeyPress) {
                        returnToList();
                        auto* Target = QApplication::focusWidget();
                        if (Target && Target != find_) {
                            QKeyEvent Copy(QEvent::KeyPress, Key->key(), Key->modifiers(), Key->text(), Key->isAutoRepeat(), Key->count());
                            QApplication::sendEvent(Target, &Copy);
                        }
                    }
                    return true;
                }
                if (quick_ && !composing_ && (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter ||
                    ((scope_ == "everything" || cursor_) && (Key->key() == Qt::Key_Down || Key->key() == Qt::Key_Up)))) {
                    Event->accept();
                    if (Event->type() == QEvent::ShortcutOverride) return true;
                    if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) {
                        returnToList();
                    } else if ((scope_ == "panel" || within_) && cursor_) moveCursor(Key->key() == Qt::Key_Down ? 1 : -1);
                    else if (auto* View = qobject_cast<CGridView*>(source_.data())) {
                        auto* Grid = View->BaseView();
                        if (Key->key() == Qt::Key_Down) Grid->navigateDown(Qt::NoModifier); else Grid->navigateUp(Qt::NoModifier);
                    }
                    return true;
                }
            }
            return false;
        }
        auto* View = listView(Widget);
        if (!View || transferring_) return false;
        if (quick_ && scope_ == "everything" && View == source_ &&
            (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) &&
            static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape) {
            Event->accept(); if (Event->type() == QEvent::KeyPress) {
                if (within_) { leaveWithin(); return true; }
                find_->clear(); quick_ = false; cancel(); returnToList();
                updateModeHint();
            }
            return true;
        }
        const auto Config = configuration(); if (!Config.enabled_) return false;
        if (Event->type() == QEvent::InputMethod && Config.activation_ == "typing") {
            const auto* Input = static_cast<QInputMethodEvent*>(Event);
            if (Input->preeditString().isEmpty() && Input->commitString().isEmpty()) return false;
            transferring_ = true; begin(Config);
            QInputMethodEvent Copy(Input->preeditString(), Input->attributes());
            Copy.setCommitString(Input->commitString(), Input->replacementStart(), Input->replacementLength());
            QApplication::sendEvent(find_, &Copy); transferring_ = false; return true;
        }
        if (Event->type() != QEvent::KeyPress && Event->type() != QEvent::ShortcutOverride) return false;
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (quick_ && cursor_ && (scope_ == "panel" || within_) && View == source_ && !find_->text().isEmpty() &&
            Key->modifiers() == Qt::NoModifier && (Key->key() == Qt::Key_Down || Key->key() == Qt::Key_Up || Key->key() == Qt::Key_Escape)) {
            Event->accept(); if (Event->type() == QEvent::ShortcutOverride) return true;
            if (Key->key() == Qt::Key_Escape) { find_->clear(); quick_ = false; cancel(); }
            else moveCursor(Key->key() == Qt::Key_Down ? 1 : -1);
            return true;
        }
        // 자판에 따라 Shift+/ 가 ? 로 온다. 단축키를 찾는 다른 곳과 같은 방법으로 본다.
        if (!hc::ui::ShortcutCommand(*Key, TyStCommandMgr::GetInstance()->Retrieve()).isEmpty()) return false;
        const auto Modifiers = Key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        const bool Chord = Config.activation_ == "ctrl-alt";
        if (Modifiers != (Chord ? Qt::ControlModifier | Qt::AltModifier : Qt::NoModifier)) return false;
        QString Text = Key->text();
        if (Chord && (Text.isEmpty() || !Text.front().isPrint()) && Key->key() >= Qt::Key_A && Key->key() <= Qt::Key_Z) {
            Text = QString(QChar(Key->key()));
            if (!Key->modifiers().testFlag(Qt::ShiftModifier)) Text = Text.toLower();
        }
        if (Text.isEmpty() || !Text.front().isPrint() || Text.front().isSpace()) return false;
        if (Event->type() == QEvent::ShortcutOverride) { Event->accept(); return true; }
        begin(Config);
        // This event is already translated text. IME preedit is handled above,
        // without flattening it to committed characters.
        QKeyEvent Copy(QEvent::KeyPress, Key->key(), Key->modifiers() & Qt::ShiftModifier, Text, Key->isAutoRepeat(), Key->count());
        QApplication::sendEvent(find_, &Copy); return true;
    }
private:
    void updateDocument(const CDocumentPage* Page)
    {
        const bool Supported = Page->CanFind();
        find_->setEnabled(Supported);
        find_->setPlaceholderText(tr("이 문서에서 찾기  Ctrl+F"));
        const auto Hint = Supported ? tr("Enter를 누르면 이 문서에서 찾습니다. Esc로 문서로 돌아갑니다.")
                                    : tr("이 문서에서는 찾기를 사용할 수 없습니다.");
        find_->setToolTip(Hint);
        find_->setAccessibleDescription(Hint);
    }
    quickfind::Settings configuration() const
    { return quickfind::Settings::FromJson(settings::AppSettings().Read(settings::Section::General).toObject()["quickFind"].toObject()); }
    static bool systemView(const QObject* Object)
    {
        const auto* View = qobject_cast<const CViewT*>(Object);
        return View && View->GetViewMode() == CViewT::VM_SYSTEM;
    }
    CViewT* listView(QWidget* Widget) const
    {
        if (!Widget || Widget->window() != window_ || qobject_cast<QLineEdit*>(Widget) || QApplication::activeModalWidget()) return nullptr;
        for (auto* Parent = Widget; Parent; Parent = Parent->parentWidget()) {
            if (auto* View = qobject_cast<CGridView*>(Parent)) return View->IsEditing() ? nullptr : View;
            // 프로세스·서비스 보기도 글자 입력으로 빠른 찾기를 시작한다.
            if (systemView(Parent)) return static_cast<CViewT*>(Parent);
        }
        return nullptr;
    }
    void begin(const quickfind::Settings& Config)
    {
        cancel(); quick_ = true; scope_ = Config.scope_; cursor_ = Config.result_ == "cursor"; composing_ = false;
        within_ = false; baseQuery_.clear(); preedit_.clear();
        if (scope_ == "everything") cursor_ = false;
        if (auto* Panel = panel_()) { source_ = Panel->GetFocusView(Panel->CurrentTabIndex()); sourcePath_ = Panel->CurrentPath(); }
        // 시스템 보기는 목록을 거르기만 한다(커서 이동·Everything 검색은 파일 목록 기능).
        if (systemView(source_)) { scope_ = "panel"; cursor_ = false; }
        observeSearchProgress();
        find_->setPlaceholderText(scope_ == "everything" ? tr("색인 빠른 찾기") : tr("현재 목록 빠른 찾기"));
        updateModeHint();
        find_->clear(); find_->setFocus(Qt::ShortcutFocusReason);
    }
    void updateModeHint()
    {
        const auto Hint = within_ ? tr("색인 결과 안에서 %1 · 기준 검색: %2 · Ctrl+S: 표시 전환 · Ctrl+Alt+F: 전체 검색 · Esc: 결과 내 검색 해제").arg(cursor_ ? tr("커서 이동") : tr("필터링"), baseQuery_)
            : scope_ == "everything" ? tr("색인 검색 · Ctrl+S: 결과 안에서 커서 이동 · ↑/↓: 결과 이동 · Enter: 파일 패널 · Esc: 원래 폴더")
            : cursor_ ? tr("커서 이동 · ↑/↓: 이전/다음 일치 항목 · Ctrl+S: 필터링으로 전환")
            : tr("필터링 · Ctrl+S: 커서 이동으로 전환");
        find_->setToolTip(Hint); find_->setAccessibleDescription(Hint);
        mode_->setToolTip(Hint); mode_->setAccessibleName(Hint);
        mode_->setProperty("cursorMode", cursor_); mode_->update();
        if (leadingAction_) leadingAction_->setVisible(!quick_);
        mode_->setVisible(quick_); placeMode();
        if (scope_ == "everything") find_->setPlaceholderText(within_ ? tr("결과 내 찾기 · %1").arg(baseQuery_) : tr("색인 빠른 찾기"));
    }
    void placeMode()
    {
        mode_->setGeometry(2, 2, 38, qMax(0, find_->height() - 6));
        const auto Margins = find_->textMargins(); find_->setTextMargins(quick_ ? 42 : 0, Margins.top(), Margins.right(), Margins.bottom());
    }
    QString effectiveQuery() const
    {
        const auto Text = find_->text();
        if (composing_) return Text.left(find_->cursorPosition()).normalized(QString::NormalizationForm_C)
            + preedit_.normalized(QString::NormalizationForm_C) + Text.mid(find_->cursorPosition()).normalized(QString::NormalizationForm_C);
        return Text.normalized(QString::NormalizationForm_C);
    }
    QString matchMode() const
    {
        const auto Config = configuration();
        if (!Config.everythingKorean_) return Config.match_;
        if (scope_ == "panel" && !composing_ && !quickfind::HasInitials(effectiveQuery())) return Config.match_;
        const auto Search = settings::AppSettings().Read(settings::Section::General).toObject()["search"].toObject();
        return "korean:" + Config.match_ + (Search["composing"].toBool(true) && composing_ && find_->cursorPosition() == find_->text().size()
            ? ":" + QString::number(effectiveQuery().size() - 1) : QString{});
    }
    void toggleMode()
    {
        if (composing_ && scope_ == "everything") return;
        if (quick_ && scope_ == "everything") {
            if (!within_) {
                if (find_->text().isEmpty()) return;
                if (debounce_.isActive()) { debounce_.stop(); searchEverything(); }
                baseQuery_ = find_->text(); within_ = true; cursor_ = true;
                const QSignalBlocker Block(find_); find_->clear();
            } else cursor_ = !cursor_;
        } else {
            cancel(); cursor_ = !quick_ || !cursor_; quick_ = true; scope_ = "panel";
            if (auto* Panel = panel_()) { source_ = Panel->GetFocusView(Panel->CurrentTabIndex()); sourcePath_ = Panel->CurrentPath(); }
            if (systemView(source_)) cursor_ = false;
        }
        updateModeHint(); if (!composing_) apply();
    }
    void leaveWithin()
    {
        within_ = false; cursor_ = false;
        { const QSignalBlocker Block(find_); find_->setText(baseQuery_); }
        if (auto* Panel = panel_()) { applying_ = true; Panel->SetSearch({}); applying_ = false; }
        updateModeHint(); updateHighlight(qobject_cast<CGridView*>(source_.data()), baseQuery_);
    }
    void returnToList()
    {
        if (auto* Panel = panel_())
            if (auto* View = Panel->GetFocusView(Panel->CurrentTabIndex())) View->EnsureKeyboardFocusOnView();
    }
    void moveCursor(int Direction)
    {
        if (auto* View = qobject_cast<CGridView*>(source_.data()))
            View->MoveQuickFindCursor(effectiveQuery(), matchMode(), Direction);
    }
    void updateHighlight(CGridView* View, const QString& Query)
    {
        if (!View) return;
        const auto Config = configuration();
        // 패널이 다른 창으로 옮겨 가면 검색 입력란보다 오래 살아 있다.
        View->setProperty("hc.quickFind.text", Query); View->setProperty("hc.quickFind.match", find_ ? matchMode() : QString{});
        View->setProperty("hc.quickFind.highlight", Config.highlight_);
        View->update();
        for (auto* Child : View->findChildren<QWidget*>()) Child->update();
    }
    void apply()
    {
        if (documentMode_) return;
        auto* Panel = panel_(); if (!Panel) return;
        const auto Config = configuration();
        updateHighlight(qobject_cast<CGridView*>(source_.data()), quick_ ? effectiveQuery() : QString{});
        if (quick_ && scope_ == "everything" && !within_) {
            cancel();
            if (!effectiveQuery().isEmpty()) {
                if (auto* Grid = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex())))
                    if (auto* Model = qobject_cast<CFSModel*>(Grid->BaseModel())) Model->StopEverythingSearch();
                debounce_.start();
                updateSearchProgress();
            } else { applying_ = true; Panel->StopEverythingSearch(); applying_ = false; }
            return;
        }
        if (quick_ && cursor_) {
            applying_ = true;
            if (!Panel->Search().isEmpty() || !Panel->SearchMatch().isEmpty()) Panel->SetSearch({});
            applying_ = false; moveCursor(0); return;
        }
        applying_ = true; Panel->SetSearch(effectiveQuery(), quick_ ? matchMode() : QString{}); applying_ = false;
    }
    void cancel()
    {
        debounce_.stop(); ++generation_;
        if (progress_) progress_->SetBusy(false);
        if (auto* View = qobject_cast<CGridView*>(source_.data())) { View->CancelQuickFind(); updateHighlight(View, {}); }
    }
    void searchEverything()
    {
        if (!quick_ || scope_ != "everything" || within_ || effectiveQuery().isEmpty()) return;
        if (auto* Panel = panel_()) {
            applying_ = true;
            const auto Config = configuration();
            Panel->StartEverythingSearch(effectiveQuery(), matchMode(), Config.everythingDisplayIntervalMs_);
            applying_ = false;
            updateHighlight(qobject_cast<CGridView*>(source_.data()), effectiveQuery());
            updateSearchProgress();
        }
    }
    void observeSearchProgress()
    {
        auto* View = qobject_cast<CGridView*>(source_.data());
        auto* Model = View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
        if (progressModel_ == Model) return;
        disconnect(progressConnection_); progressModel_ = Model;
        if (Model) progressConnection_ = connect(Model, &CFSModel::SearchResultsChanged, this, [this] { updateSearchProgress(); });
    }
    void updateSearchProgress()
    {
        auto* Panel = panel_();
        const bool Active = Panel && Panel->GetFocusView(Panel->CurrentTabIndex()) == source_;
        if (progress_) progress_->SetBusy(Active && quick_ && scope_ == "everything" && (!effectiveQuery().isEmpty() || within_)
            && (debounce_.isActive() || (progressModel_ && progressModel_->IsEverythingRunning())));
    }
    QPointer<QWidget> window_;
    QPointer<QLineEdit> find_;
    QPointer<QuickFindProgress> progress_;
    QPointer<QToolButton> mode_;
    QPointer<QAction> leadingAction_;
    QPointer<CFSModel> progressModel_;
    QMetaObject::Connection progressConnection_, documentChanged_;
    bool documentMode_ = false;
    std::function<CmpPanel*()> panel_;
    std::function<void(const QString&)> open_;
    QPointer<CViewT> source_;
    QString sourcePath_, scope_;
    QString preedit_, baseQuery_;
    bool within_ = false;
    QTimer debounce_;
    quint64 generation_ = 0;
    bool quick_ = false, cursor_ = false, composing_ = false, applying_ = false, transferring_ = false;
};
}
