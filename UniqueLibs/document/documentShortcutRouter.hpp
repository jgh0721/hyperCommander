#pragma once
#include "documentShortcutRegistry.hpp"
#include <QApplication>
#include <QKeyEvent>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <functional>
namespace hc::document {
// One owner arbitrates Qt shortcuts and direct editor/search-field key handling.
// QAction keeps its displayed key, but WidgetShortcut prevents a second dispatch.
class DocumentShortcutRouter final : public QObject {
public:
    explicit DocumentShortcutRouter(QWidget* Scope) : QObject(Scope), scope_(Scope)
    {
        timeout_.setSingleShot(true); timeout_.setInterval(1200);
        connect(&timeout_, &QTimer::timeout, this, [this] { pending_ = {}; });
        connect(qApp, &QApplication::focusChanged, this, [this] { pending_ = {}; timeout_.stop(); });
        qApp->installEventFilter(this);
    }
    void Register(const QString& Id, QAction* Action)
    { actions_[Id] = Action; Action->setShortcutContext(Qt::WidgetShortcut); }
    void SetEligibility(std::function<bool(const QString&, QWidget*)> Predicate) { eligible_ = std::move(Predicate); }
    // 본체에 넘길 수 있는 키라도 뷰어의 단축키와 연속 키가 먼저다.
    using Fallback = std::function<bool(QWidget*, QKeyEvent*)>;
    void SetFallback(Fallback Handler) { fallback_ = std::move(Handler); }
    bool NativeFallback(QWidget* Widget, QKeyEvent* Key)
    {
        if (!fallback_ || !pending_.isEmpty()) return false;
        const auto Candidates = candidates_.constFind(DocumentShortcutRegistry::NormalizeKey(Key->keyCombination()).toCombined());
        if (Candidates != candidates_.cend()) for (const auto& Item : *Candidates)
            if (!eligible_ || eligible_(Item.id_, Widget)) return false;
        return fallback_(Widget, Key);
    }
    void AddScope(QWidget* Scope) { extraScopes_.append(Scope); }
    QString Apply(const QJsonObject& Stored)
    {
        pending_ = {}; timeout_.stop();
        const auto Error = DocumentShortcutRegistry::Validate(Stored);
        bindings_ = DocumentShortcutRegistry::Bindings(Error.isEmpty() ? Stored : QJsonObject{});
        candidates_.clear();
        const auto Aliases = hc::defaults::edit::ShortcutAliases();
        for (const auto& Item : DocumentShortcutRegistry::Commands()) {
            // 재생기는 전체 화면과 같은 shortcuts.videoView 키를 직접 처리한다.
            if (Item.scope_ == "videoView") continue;
            const auto Binding = DocumentShortcutRegistry::NormalizeNavigationKeys(
                QKeySequence::fromString(bindings_[Item.id_].toString(), QKeySequence::PortableText));
            const auto Add = [&](const QKeySequence& Keys, bool Executes) {
                if (!Keys.isEmpty()) candidates_[Keys[0].toCombined()].append(Candidate{Item.id_, Keys, Executes});
            };
            Add(Binding, true);
            const auto Default = DocumentShortcutRegistry::NormalizeNavigationKeys(QKeySequence(Item.key_));
            if (Binding != Default) Add(Default, false);
            Add(QKeySequence(Aliases.value(Item.id_)), Binding == Default);
        }
        for (auto It = actions_.begin(); It != actions_.end(); ++It) if (It.value())
            It.value()->setShortcut(QKeySequence::fromString(bindings_[It.key()].toString(), QKeySequence::PortableText));
        return Error;
    }
    QAction* Find(const QString& Id) const { return actions_.value(Id); }
    // Effective bindings after validation; defaults until the first Apply.
    QJsonObject Bindings() const { return bindings_.isEmpty() ? DocumentShortcutRegistry::Bindings({}) : bindings_; }
protected:
    bool eventFilter(QObject* Watched, QEvent* Event) override
    {
        if (Event->type() != QEvent::ShortcutOverride && Event->type() != QEvent::KeyPress) return false;
        auto* Widget = qobject_cast<QWidget*>(Watched);
        bool InScope = Widget && (Widget == scope_ || scope_->isAncestorOf(Widget));
        for (const auto& Extra : extraScopes_) if (Extra && Widget && (Extra == Widget || Extra->isAncestorOf(Widget))) InScope = true;
        if (!Widget || !scope_->isVisible() || !InScope
            || QApplication::activeModalWidget() || QApplication::activePopupWidget()
            || Widget->window()->objectName()==QStringLiteral("watermarkReview")) return false;
        auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->key() == Qt::Key_Control || Key->key() == Qt::Key_Shift || Key->key() == Qt::Key_Alt || Key->key() == Qt::Key_Meta) return false;
        auto Combination = DocumentShortcutRegistry::NormalizeKey(Key->keyCombination());
        if (Combination.key() == Qt::Key_Backtab) Combination = QKeyCombination(Combination.keyboardModifiers() | Qt::ShiftModifier, Qt::Key_Tab);
        const auto Sequence = pending_.isEmpty() ? QKeySequence(Combination) : QKeySequence(pending_[0], Combination);
        QAction* Exact = nullptr; bool Partial = false, Owned = false;
        const auto Candidates = candidates_.constFind(Sequence[0].toCombined());
        if (Candidates != candidates_.cend()) for (const auto& Item : *Candidates) {
            const auto Match = Sequence.matches(Item.keys_);
            if (Match == QKeySequence::NoMatch || (eligible_ && !eligible_(Item.id_, Widget))) continue;
            if (Match == QKeySequence::ExactMatch) {
                Owned = true;
                if (Item.executes_ && !(Key->isAutoRepeat() && Item.id_.startsWith("image.watermark")))
                    Exact = actions_.value(Item.id_);
            } else if (Item.executes_) Partial = true;
        }
        if (!Owned && !Partial && pending_.isEmpty()) {
            if (!fallback_ || !fallback_(Widget, Key)) return false;
            Event->accept();
            return true;
        }
        if (Event->type() == QEvent::ShortcutOverride) { Event->accept(); return true; }
        if (Partial && !Exact) { pending_ = Sequence; timeout_.start(); }
        else { pending_ = {}; timeout_.stop(); if (Exact && Exact->isEnabled()) Exact->trigger(); }
        Event->accept(); return true;
    }
private:
    Fallback fallback_;
    QWidget* scope_;
    QList<QPointer<QWidget>> extraScopes_;
    QMap<QString, QPointer<QAction>> actions_;
    QJsonObject bindings_;
    QKeySequence pending_;
    struct Candidate { QString id_; QKeySequence keys_; bool executes_; };
    QHash<int, QList<Candidate>> candidates_;
    QTimer timeout_;
    std::function<bool(const QString&, QWidget*)> eligible_;
};
}
