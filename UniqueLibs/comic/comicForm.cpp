#include "stdafx.h"
#include "comicForm.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlowLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/TokenField.h>
#include <fmwidgets/ValueInputs.h>
#include <QGridLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QResizeEvent>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicForm, "hc.comic.form")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr int Height = 32;
        QString Mixed(Key Id)
        {
            if (Id == Key::Date) return QObject::tr("권마다 다름");
            return QObject::tr("여러 값 유지");
        }
        // "1–5 (파일별)" when the numbers follow each other.
        QString MixedNumbers(const ComicSession& Session)
        {
            QList<int> Numbers;
            for (const auto* Item : Session.Items()) {
                bool Valid = false;
                const auto Value = Compose(Key::Volume, [&](Field Element) { return Item->Value(Element); }, Item->Target(Session.Settings())).toInt(&Valid);
                if (!Valid) return QObject::tr("파일별");
                Numbers << Value;
            }
            if (Numbers.isEmpty()) return {};
            std::ranges::sort(Numbers);
            for (int I = 1; I < Numbers.size(); ++I) if (Numbers[I] != Numbers[I - 1] + 1) return QObject::tr("파일별");
            return QObject::tr("%1–%2 (파일별)").arg(Numbers.front()).arg(Numbers.back());
        }
    }

    ComicInput::ComicInput(ComicSession* Session, Key Id, QWidget* Parent) : QObject(Parent), session_(Session), id_(Id)
    {
        const bool Chapter = Id == Key::Volume && Session->Single() && Session->Single()->name_.unit_ == BookName::Unit::Chapter;
        const auto Text = Caption(Id, Chapter);
        name_ = new Label(Text, Label::Meta, Parent);
        source_ = new Label({}, Label::Minor, Parent);
        source_->setElideMode(Qt::ElideRight);
        placeholder_ = QObject::tr("없음");
        const auto Name = QStringLiteral("comic.") + KeyName(Id);
        switch (InputOf(Id)) {
        case Input::Text: case Input::Number: {
            auto* Edit = new TextField(Parent);
            Edit->setMinimumHeight(Height);
            connect(Edit, &QLineEdit::textEdited, this, [this](const QString& Value) { apply(Value); });
            connect(Edit, &QLineEdit::editingFinished, this, [this] { Refresh(); });
            addMenu(Edit); editor_ = Edit; break;
        }
        case Input::List: {
            auto* Edit = new TokenField(Parent);
            connect(Edit, &TokenField::tokensEdited, this, [this](const QStringList& Values) { apply(Values.join(QStringLiteral(", "))); });
            Edit->editor()->setAccessibleName(Text);
            Edit->setToolTip(QObject::tr("쉼표나 Enter로 나눕니다."));
            editor_ = Edit; break;
        }
        case Input::Choice: {
            auto* Box = new ChoiceBox(Parent);
            Box->setMinimumHeight(Height);
            for (const auto& Item : ChoicesOf(Id)) Box->addItem(Item.label_, Item.value_);
            connect(Box, &QComboBox::activated, this, [this, Box](int At) { if (!filling_) apply(Box->itemData(At).toString()); });
            // The wheel scrolls the form, not a value the user is not looking at.
            Box->setFocusPolicy(Qt::StrongFocus); Box->installEventFilter(this);
            editor_ = Box; break;
        }
        case Input::Paragraph: {
            auto* Edit = new QPlainTextEdit(Parent);
            Edit->setTabChangesFocus(true); Edit->setFixedHeight(64);
            connect(Edit, &QPlainTextEdit::textChanged, this, [this, Edit] { if (!filling_) apply(Edit->toPlainText()); });
            editor_ = Edit; break;
        }
        }
        editor_->setObjectName(Name); FocusTarget()->setAccessibleName(Text); name_->setBuddy(FocusTarget());
        source_->setObjectName(Name + ".source");
        Refresh(true);
    }
    QWidget* ComicInput::FocusTarget() const
    {
        if (auto* Tokens = qobject_cast<TokenField*>(editor_)) return Tokens->editor();
        return editor_;
    }
    void ComicInput::addMenu(QWidget* Target)
    {
        auto* Edit = qobject_cast<QLineEdit*>(Target);
        Edit->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(Edit, &QLineEdit::customContextMenuRequested, this, [this, Edit](QPoint At) {
            std::unique_ptr<QMenu> Menu(Edit->createStandardContextMenu());
            Menu->addSeparator();
            auto* Back = Menu->addAction(QObject::tr("기존 값으로 되돌리기"), this, [this] { session_->Keep(id_); Refresh(true); });
            Back->setEnabled(session_->View(id_).changed_);
            Menu->exec(Edit->mapToGlobal(At));
        });
    }
    void ComicInput::apply(const QString& Text)
    {
        session_->Edit(id_, Text);
        Refresh();
    }
    void ComicInput::Commit() { if (auto* Tokens = qobject_cast<TokenField*>(editor_)) Tokens->commitText(); }

    void ComicInput::Refresh(bool Force)
    {
        const auto Now = session_->View(id_);
        const QScopedValueRollback<bool> Guard(filling_, true);
        if (id_ == Key::Volume) {
            const auto* Book = session_->Single();
            const auto Before = name_->property("comic.caption").toString(), Next = Caption(id_, Book && Book->name_.unit_ == BookName::Unit::Chapter);
            // A row can have added the count to the name.
            if (Before != Next) { name_->setText(Before.isEmpty() ? Next : name_->text().replace(Before, Next)); name_->setProperty("comic.caption", Next); }
        }
        const auto Hint = !Now.mixed_ ? placeholder_ : id_ == Key::Volume ? MixedNumbers(*session_) : Mixed(id_);
        editor_->setEnabled(Now.enabled_);
        if (auto* Edit = qobject_cast<QLineEdit*>(editor_)) {
            Edit->setPlaceholderText(Hint);
            // "2024-3" stays as typed until the user leaves the input.
            if ((Force || !Edit->hasFocus()) && Edit->text() != Now.text_) { Edit->setText(Now.text_); Edit->setCursorPosition(0); }
        } else if (auto* Tokens = qobject_cast<TokenField*>(editor_)) {
            Tokens->setPlaceholderText(Hint);
            Tokens->setTokens(SplitNames(Now.text_));
        } else if (auto* Box = qobject_cast<QComboBox*>(editor_)) {
            int At = Now.mixed_ ? -1 : Box->findData(Now.text_);
            // A value of another program which is not in the list.
            if (At < 0 && !Now.mixed_) { Box->addItem(Now.text_, Now.text_); At = Box->count() - 1; }
            Box->setPlaceholderText(Hint); Box->setCurrentIndex(At);
        } else if (auto* Text = qobject_cast<QPlainTextEdit*>(editor_)) {
            Text->setPlaceholderText(Hint);
            if ((Force || !Text->hasFocus()) && Text->toPlainText() != Now.text_) Text->setPlainText(Now.text_);
        }
        source_->setText(Now.source_);
        source_->setTone(Now.own_ ? Label::Accent : Label::Muted);
        source_->setToolTip(Now.changed_ && !Now.before_.isEmpty() ? QObject::tr("기존 값: %1").arg(Now.before_) : QString{});
        const bool Bad = !Now.valid_;
        if (editor_->property(fm::style::props::kInvalid).toBool() != Bad) {
            fm::style::setInvalid(editor_, Bad);
            editor_->setToolTip(Bad ? Expected(id_) : QString{});
            emit validity(Bad ? Caption(id_) + QStringLiteral(": ") + Expected(id_) : QString{});
        }
        FocusTarget()->setAccessibleDescription(Bad ? Expected(id_) : Now.source_.isEmpty() ? QString{} : QObject::tr("출처: %1").arg(Now.source_));
    }

    ComicForm::ComicForm(ComicSession* Session, QWidget* Parent) : QWidget(Parent), session_(Session), grid_(new QGridLayout(this))
    {
        setObjectName("comicForm");
        grid_->setContentsMargins(0, 0, 0, 0);
        connect(Session, &ComicSession::changed, this, [this] { Refresh(); });
    }
    ComicInput* ComicForm::add(Key Id)
    {
        auto* Input = new ComicInput(session_, Id, this);
        connect(Input, &ComicInput::validity, this, &ComicForm::validity);
        inputs_ << Input;
        return Input;
    }
    void ComicForm::clear()
    {
        while (auto* Item = grid_->takeAt(0)) delete Item;
        for (auto* Input : std::as_const(inputs_)) {
            for (QWidget* Part : {static_cast<QWidget*>(Input->Name()), static_cast<QWidget*>(Input->Source()), Input->Editor()}) { Part->hide(); Part->deleteLater(); }
            Input->deleteLater();
        }
        for (auto* Holder : std::as_const(holders_)) { Holder->hide(); Holder->deleteLater(); }
        inputs_.clear(); holders_.clear(); cells_.clear(); before_ = nullptr; columns_ = 0;
    }
    void ComicForm::SetRows(const QList<Key>& Keys)
    {
        clear();
        grid_->setHorizontalSpacing(16); grid_->setVerticalSpacing(4);
        grid_->setColumnMinimumWidth(0, 96); grid_->setColumnMinimumWidth(2, 104); grid_->setColumnStretch(1, 1);
        int Row = 0;
        for (const auto Id : Keys) {
            if (Id == Key::Count && Keys.contains(Key::Volume)) continue;
            auto* Input = add(Id);
            Input->Source()->setFixedWidth(104);
            grid_->addWidget(Input->Name(), Row, 0, Qt::AlignVCenter);
            grid_->addWidget(Input->Source(), Row, 2, Qt::AlignVCenter);
            if (Id != Key::Volume || !Keys.contains(Key::Count)) { grid_->addWidget(Input->Editor(), Row++, 1); continue; }
            // "1 / 12": the number and the count share a row.
            auto* Count = add(Key::Count);
            auto* Holder = new QWidget(this); holders_ << Holder;
            auto* Line = new QHBoxLayout(Holder); Line->setContentsMargins(0, 0, 0, 0); Line->setSpacing(8);
            Input->Editor()->setFixedWidth(64); Count->Editor()->setFixedWidth(80);
            Input->Name()->setText(tr("%1 / 총 권수").arg(Input->Name()->text()));
            Count->Name()->hide(); Count->Source()->hide();
            before_ = new QLabel(Holder); before_->setObjectName("comic.before");
            auto Struck = before_->font(); Struck.setStrikeOut(true); before_->setFont(fm::style::pixelFont(Struck, 13)); before_->hide();
            Line->addWidget(Input->Editor()); Line->addWidget(new Label("/", Label::Meta, Holder)); Line->addWidget(Count->Editor()); Line->addWidget(before_); Line->addStretch();
            grid_->addWidget(Holder, Row++, 1);
        }
        Refresh(true);
        QWidget* Last = nullptr;
        for (auto* Input : std::as_const(inputs_)) { if (Last) setTabOrder(Last, Input->FocusTarget()); Last = Input->FocusTarget(); }
    }
    void ComicForm::SetCells(const QList<Cell>& Cells, int Narrow)
    {
        clear();
        cells_ = Cells; narrow_ = Narrow;
        grid_->setHorizontalSpacing(16); grid_->setVerticalSpacing(8);
        for (const auto& Cell : Cells) {
            auto* Input = add(Cell.id_);
            auto* Holder = new QWidget(this); holders_ << Holder;
            auto* Box = new QGridLayout(Holder); Box->setContentsMargins(0, 0, 0, 0); Box->setHorizontalSpacing(8); Box->setVerticalSpacing(4);
            Box->addWidget(Input->Name(), 0, 0); Box->addWidget(Input->Source(), 0, 1); Box->addWidget(Input->Editor(), 1, 0, 1, 2);
            Box->setColumnStretch(1, 1); Input->Source()->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            // The columns keep their widths whatever the texts are.
            Holder->setMinimumWidth(1);
            auto Policy = Holder->sizePolicy(); Policy.setHorizontalPolicy(QSizePolicy::Ignored); Holder->setSizePolicy(Policy);
        }
        placeCells(width() < narrow_ ? 2 : 4);
        Refresh(true);
    }
    void ComicForm::placeCells(int Columns)
    {
        if (Columns == columns_) return;
        columns_ = Columns;
        while (auto* Item = grid_->takeAt(0)) delete Item;
        for (int I = 0; I < 4; ++I) grid_->setColumnStretch(I, I < Columns ? 1 : 0);
        int Row = 0, Column = 0;
        for (qsizetype I = 0; I < cells_.size(); ++I) {
            const auto& Cell = cells_[I];
            if (Columns == 4) { grid_->addWidget(holders_[I], Cell.row_, Cell.column_, 1, Cell.span_, Qt::AlignTop); continue; }
            const int Span = Cell.span_ >= 2 ? 2 : 1;
            if (Column + Span > 2) { ++Row; Column = 0; }
            grid_->addWidget(holders_[I], Row, Column, 1, Span, Qt::AlignTop);
            Column += Span;
        }
    }
    void ComicForm::resizeEvent(QResizeEvent* Event)
    {
        QWidget::resizeEvent(Event);
        if (!cells_.isEmpty()) placeCells(width() < narrow_ ? 2 : 4);
    }
    void ComicForm::Refresh(bool Force)
    {
        // The text the user typed belongs to the books which were shown before.
        if (std::exchange(shown_, session_->Selected()) != session_->Selected()) Force = true;
        for (auto* Input : std::as_const(inputs_)) Input->Refresh(Force);
        if (!before_) return;
        const auto Count = session_->View(Key::Count);
        const bool Show = Count.changed_ && !Count.before_.isEmpty() && Count.before_ != Count.text_;
        before_->setText(Count.before_); before_->setVisible(Show);
        if (Show) {
            auto Look = palette(); Look.setColor(QPalette::WindowText, fm::style::themeColorsFor(this)[Token::Fg3]); before_->setPalette(Look);
            before_->setToolTip(tr("기존 값: %1").arg(Count.before_));
        }
    }
    void ComicForm::Commit() { for (auto* Input : std::as_const(inputs_)) Input->Commit(); }
    ComicInput* ComicForm::InputFor(Key Id) const
    {
        for (auto* Input : inputs_) if (Input->Id() == Id) return Input;
        return nullptr;
    }
    bool ComicForm::FocusKey(Key Id)
    {
        auto* Input = InputFor(Id);
        if (!Input || !Input->Editor()->isEnabled()) return false;
        Input->FocusTarget()->setFocus(Qt::OtherFocusReason);
        if (auto* Edit = qobject_cast<QLineEdit*>(Input->FocusTarget())) Edit->selectAll();
        return true;
    }
    void ComicForm::FocusFirst() { for (auto* Input : std::as_const(inputs_)) if (FocusKey(Input->Id())) return; }

    ComicNotice::ComicNotice(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("comicNotice");
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(17, 17, 13, 17); Root->setSpacing(8);
        auto* Head = new QHBoxLayout; Head->setSpacing(8);
        icon_ = new QLabel(this); icon_->setFixedSize(16, 16);
        title_ = new Label({}, Label::SectionTitle, this); title_->setObjectName("comicNoticeTitle"); title_->setWordWrap(true);
        Head->addWidget(icon_, 0, Qt::AlignVCenter); Head->addWidget(title_, 1);
        text_ = new Label({}, Label::Description, this); text_->setObjectName("comicNoticeText"); text_->setWordWrap(true);
        progress_ = new ProgressBar(this); progress_->setThickness(ProgressBar::ThinBar); progress_->setTextVisible(false); progress_->hide();
        buttons_ = new QWidget(this); auto* Row = new fm::ui::FlowLayout(8, 8, buttons_); Row->setContentsMargins(0, 0, 0, 0);
        Root->addLayout(Head); Root->addWidget(text_); Root->addWidget(progress_); Root->addWidget(buttons_);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { refreshIcon(); update(); });
    }
    void ComicNotice::refreshIcon()
    {
        using fm::style::Glyph;
        const auto& Colors = fm::style::themeColorsFor(this);
        const auto Color = Colors[look_ == Kind::Warning ? Token::Warn : Token::Fg];
        if (look_ == Kind::Link || look_ == Kind::Browser) {
            QPixmap Picture(QSize(16, 16) * devicePixelRatioF()); Picture.setDevicePixelRatio(devicePixelRatioF()); Picture.fill(Qt::transparent);
            QPainter Painter(&Picture); Painter.setRenderHint(QPainter::Antialiasing);
            fm::style::paintMenuIcon(&Painter, look_ == Kind::Link ? u"chain" : u"globe", QRectF(0, 0, 16, 16), Color);
            Painter.end(); icon_->setPixmap(Picture); return;
        }
        const auto Picture = look_ == Kind::Search ? Glyph::Search : look_ == Kind::Warning ? Glyph::Warning : Glyph::Info;
        icon_->setPixmap(fm::style::glyphIcon(Picture, Color, 16).pixmap(16, 16));
    }
    void ComicNotice::Present(Kind Look, const QString& Title, const QString& Text)
    {
        look_ = Look; title_->setText(Title); text_->setText(Text); text_->setVisible(!Text.isEmpty());
        Clear(); SetProgress(-1); refreshIcon(); setAccessibleName(Title); setAccessibleDescription(Text);
    }
    Button* ComicNotice::AddButton(const QString& Text, bool Primary, std::function<void()> Invoke)
    {
        auto* Item = new Button(Text, buttons_);
        if (Primary) Item->setRole(Button::Primary);
        connect(Item, &Button::clicked, this, std::move(Invoke));
        buttons_->layout()->addWidget(Item); buttons_->show();
        return Item;
    }
    void ComicNotice::Clear()
    {
        for (auto* Item : buttons_->findChildren<Button*>(Qt::FindDirectChildrenOnly)) { buttons_->layout()->removeWidget(Item); Item->hide(); Item->deleteLater(); }
        buttons_->hide();
    }
    void ComicNotice::SetProgress(int Value)
    {
        progress_->setVisible(Value >= 0);
        if (Value > 1000) progress_->setRange(0, 0); else { progress_->setRange(0, 1000); progress_->setValue(qMax(0, Value)); }
    }
    QString ComicNotice::Title() const { return title_->text(); }
    void ComicNotice::paintEvent(QPaintEvent*)
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Paint(this); Paint.setRenderHint(QPainter::Antialiasing);
        const qreal Radius = fm::style::squareCorners(Colors) ? 0 : 6;
        Paint.setPen(Colors[Token::Line]); Paint.setBrush(Colors[Token::Surface]);
        Paint.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), Radius, Radius);
    }

    namespace
    {
        class Chip final : public QWidget
        {
        public:
            Chip(const QString& Text, QWidget* Parent) : QWidget(Parent), text_(Text) { setAccessibleName(Text); setToolTip(Text); }
            QSize sizeHint() const override { const QFontMetrics Metrics(look()); return {Metrics.horizontalAdvance(text_) + 18, qMax(24, Metrics.height() + 6)}; }
            QSize minimumSizeHint() const override { return {48, sizeHint().height()}; }
        protected:
            void paintEvent(QPaintEvent*) override
            {
                const auto& Colors = fm::style::themeColorsFor(this);
                QPainter Paint(this); Paint.setRenderHint(QPainter::Antialiasing);
                const qreal Radius = fm::style::squareCorners(Colors) ? 0 : 6;
                Paint.setPen(Colors[Token::Line]); Paint.setBrush(Colors[Token::Surface]);
                Paint.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), Radius, Radius);
                Paint.setFont(look()); Paint.setPen(Colors[Token::Fg2]);
                Paint.drawText(rect().adjusted(9, 0, -9, 0), Qt::AlignCenter, QFontMetrics(look()).elidedText(text_, Qt::ElideRight, width() - 18));
            }
        private:
            QFont look() const { return fm::style::pixelFont(font(), 12); }
            QString text_;
        };
    }
    QWidget* MakeChip(const QString& Text, QWidget* Parent) { return new Chip(Text, Parent); }
}
