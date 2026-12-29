#include "stdafx.h"
#include "workspaceSwitcher.hpp"

/// 모듈

/// UIs
#include "workspaceBar.hpp"
#include "workspaceDrag.hpp"
#include "workspaceMarks.hpp"
#include "workspacePicture.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/koreanSearchPattern.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/InputPopup.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QAccessible>
#include <QApplication>
#include <QGridLayout>
#include <QWindow>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLoggingCategory>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceSwitcher, "hc.workspace.switcher")

namespace hc::ui::workspace {
using fm::style::Token;

namespace {
constexpr int Edge = 16, Gap = 16, HeadHeight = 56, FootHeight = 40, Keep = 16;
constexpr int WideFrame = 1072, SmallFrame = 660, NameFrame = 480, FoundHeight = 544, PaneWidth = 400;
constexpr int DropTop = 168;                 // 창 위에서 판까지. 창이 낮으면 가운데로 올린다
constexpr int FourBody = 472;                // 한 줄에 넷일 때 두 줄과 셋째 줄의 머리가 보이는 높이
constexpr int GroupHeight = 24, FoundRow = 56, NameRow = 32;
constexpr int MostTabs = 200;                // 찾은 탭을 이만큼까지만 늘어놓는다
constexpr qreal PictureRatio = 1000.0 / 1920;

enum class Kind { Group, Workspace, Tab, Folder };
struct Row {
    Kind    kind_ = Kind::Group;
    QString id_, panel_, tab_, place_;        // 워크스페이스 · 패널 · 탭 · 폴더
    QIcon   icon_;
    QString title_, detail_;
    int     searched_ = 0;                    // detail_ 에서 찾은 글자를 칠할 앞자리. 그 앞은 워크스페이스와 패널 이름이다
    int     number_ = 0;
    Badge   badge_ = Badge::None;
    QString badgeText_;
    bool current_ = false, otherWindow_ = false;
};
constexpr int RowRole = Qt::UserRole + 1;

QString Summary(const Entry& Value)
{
    if (!Value.bookSummary_.isEmpty()) return Value.bookSummary_;
    return QCoreApplication::translate("hc::ui::workspace::CWorkspaceSwitcher", "패널 %1 · 탭 %2").arg(Value.panels_.size()).arg(Value.TabCount());
}

QString NowText() { return QCoreApplication::translate("hc::ui::workspace", "지금"); }

// 찾은 글자를 굵은 강조색으로 그린다. 줄이면 끝을 줄임표로 바꾼다.
void DrawFound(QPainter* Painter, const QRectF& Area, const QString& Text, const QFont& Font, const QColor& Color, const QColor& Mark,
    const QRegularExpression& Query, int From)
{
    const bool Search = !Query.pattern().isEmpty();
    auto Heavy = Font;
    Heavy.setWeight(QFont::DemiBold);
    const auto Shown = QFontMetricsF(Font).elidedText(Text, Qt::ElideRight, Area.width());
    QList<QTextLayout::FormatRange> Marks;
    for (auto Found = Search ? Query.globalMatch(Shown, From) : QRegularExpressionMatchIterator(); Found.hasNext();) {
        const auto Match = Found.next();
        if (!Match.capturedLength()) continue;
        QTextCharFormat Format;
        Format.setFont(Heavy);
        Format.setForeground(Mark);
        Marks.append({int(Match.capturedStart()), int(Match.capturedLength()), Format});
    }
    QTextLayout Layout(Shown, Font);
    Layout.setFormats(Marks);
    QTextOption Option;
    Option.setWrapMode(QTextOption::NoWrap);
    Layout.setTextOption(Option);
    Layout.beginLayout();
    auto Line = Layout.createLine();
    Line.setLineWidth(Area.width() + 1000);
    Layout.endLayout();
    Painter->setPen(Color);
    Layout.draw(Painter, QPointF(Area.x(), Area.y() + (Area.height() - Line.height()) / 2));
}

QRectF RowBadge(const Row& Value, const QRect& Area, const QFont& Font)
{
    if (Value.badge_ == Badge::None) return {};
    qreal Right = Area.right() + 1 - Edge;
    if (Value.number_ > 0) Right -= KeySize(QString::number(Value.number_), Font).width() + 8;
    const qreal Width = qMin(BadgeWidth(Value.badgeText_, Font), (Right - Area.x() - Edge - 24) / 2);
    return {Right - Width, Area.center().y() - 10., Width, 20.};
}

class SwitchList final : public QListView {
public:
    using QListView::QListView;
    bool badgeClick_ = false;

    void mouseReleaseEvent(QMouseEvent* Event) override
    {
        const auto Index = indexAt(Event->position().toPoint());
        const auto Hit = RowBadge(Index.data(RowRole).value<Row>(), visualRect(Index), font());
        badgeClick_ = Hit.width() >= 12 && Hit.contains(Event->position());
        QListView::mouseReleaseEvent(Event);
    }
};

class RowDelegate final : public QStyledItemDelegate {
public:
    RowDelegate(const QRegularExpression* Query, QObject* Parent) : QStyledItemDelegate(Parent), query_(Query) {}

    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {
        const auto Value = Index.data(RowRole).value<Row>();
        const int  Extra = qMax(0, QFontMetrics(fm::style::pixelFont(Option.font, 15)).height() - 20);
        return {100, Value.kind_ == Kind::Group ? GroupHeight + Extra : Value.detail_.isEmpty() ? NameRow + Extra : FoundRow + Extra * 2};
    }

    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {
        const auto& Colors = fm::style::themeColorsFor(Option.widget);
        const auto  Value = Index.data(RowRole).value<Row>();
        const QRect Area = Option.rect;
        const auto  Small = fm::style::pixelFont(Option.font, 12);
        Painter->save();
        if (Value.kind_ == Kind::Group) {
            Painter->fillRect(Area, Colors[Token::Alt]);
            Painter->fillRect(QRect(Area.left(), Area.bottom(), Area.width(), 1), Colors[Token::Grid]);
            Painter->setFont(Small);
            Painter->setPen(Colors[Token::Fg2]);
            Painter->drawText(Area.adjusted(Edge, 0, -Edge, -1), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Value.title_);
            Painter->restore();
            return;
        }
        const bool Chosen = Option.state.testFlag(QStyle::State_Selected);
        if (Chosen) Painter->fillRect(Area, Colors[Token::AccentSoft]);
        else if (Option.state.testFlag(QStyle::State_MouseOver)) Painter->fillRect(Area, Colors[Token::Tint]);
        qreal Right = Area.right() + 1 - Edge;
        if (Value.number_ > 0) {
            const auto Keys = QString::number(Value.number_);
            const auto Size = KeySize(Keys, Option.font);
            Right -= Size.width();
            PaintKey(Painter, QRectF(QPointF(Right, Area.y() + (Area.height() - Size.height()) / 2), Size), Keys, Option.widget);
            Right -= 8;
        }
        const qreal Left = Area.x() + Edge + 24;
        if (Value.badge_ != Badge::None) {
            const auto Hit = RowBadge(Value, Area, Option.font);
            const qreal Width = Hit.width();
            Right = Hit.left();
            PaintBadge(Painter, QPointF(Right, Area.y()), Area.height(), Value.badge_, Value.badgeText_, Width, Option.widget);
            Right -= 8;
        }
        Value.icon_.paint(Painter, QRect(Area.x() + Edge, Area.y() + (Area.height() - 16) / 2, 16, 16));
        const auto Main = fm::style::pixelFont(Option.font, 15);
        const qreal Tall = QFontMetricsF(Main).height(), Low = QFontMetricsF(Small).height(), Room = Right - Left;
        qreal Available = Room;
        if (Value.current_ || Value.otherWindow_) {
            const auto Size = Value.current_ ? NowSize(NowText(), Option.font) : OtherSize(Option.font);
            Available -= Size.width() + 8;
            const QFontMetricsF Metrics(Main);
            const auto Name = Metrics.elidedText(Value.title_, Qt::ElideRight, Available);
            const auto Center = Area.y() + (Area.height() - (Value.detail_.isEmpty() ? 0 : Low)) / 2;
            const QRectF Badge(QPointF(Left + Metrics.horizontalAdvance(Name) + 8, Center - Size.height() / 2), Size);
            if (Value.current_) PaintNow(Painter, Badge, NowText(), Chosen, Option.widget);
            else PaintOther(Painter, Badge, Chosen, Option.widget);
        }
        if (Value.detail_.isEmpty()) DrawFound(Painter, QRectF(Left, Area.y(), Available, Area.height()), Value.title_, Main, Colors[Token::Fg], Colors[Token::AccentFg], *query_, 0);
        else {
            const qreal Top = Area.y() + (Area.height() - 1 - Tall - Low) / 2;
            DrawFound(Painter, QRectF(Left, Top, Available, Tall), Value.title_, Main, Colors[Token::Fg], Colors[Token::AccentFg], *query_, 0);
            DrawFound(Painter, QRectF(Left, Top + Tall, Room, Low), Value.detail_, Small, Colors[Token::Fg2], Colors[Token::AccentFg], *query_, Value.searched_);
        }
        if (Chosen) {
            Painter->setBrush(Qt::NoBrush);
            Painter->setPen(QPen(Colors[Token::Focus], 2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            Painter->drawRect(QRectF(Area).adjusted(1, 1, -1, -1));
        }
        Painter->restore();
    }

private:
    const QRegularExpression* query_;
};
}

QRegularExpression SearchExpression(const QString& Text, int ComposingIndex)
{
    QString Pattern;
    for (qsizetype At = 0; At < Text.size(); ++At) {
        const auto Character = Text[At];
        if (Character.isSpace()) continue;
        // 이름을 '사진정리'처럼 붙여 쳐도, 띄어 쳐도 찾는다.
        if (!Pattern.isEmpty()) Pattern += QStringLiteral("\\s*");
        if (Character == u'/' || Character == u'\\') Pattern += QStringLiteral("[/\\\\]");
        else if (Character.isHighSurrogate() && At + 1 < Text.size()) Pattern += QRegularExpression::escape(Text.mid(At++, 2));
        else Pattern += hc::quickfind::KoreanSearchPattern(QString(Character), QStringLiteral("contains"), At == ComposingIndex ? 0 : -1);
    }
    return QRegularExpression(Pattern, QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

// ---------------------------------------------------------------- 찾기 칸

// 조합 중인 글자도 바로 찾는다. 키는 판이 먼저 본다.
class FindEdit final : public QLineEdit {
public:
    explicit FindEdit(QWidget* Parent) : QLineEdit(Parent)
    {
        connect(this, &QLineEdit::textChanged, this, [this] { composing_.clear(); tell(); });
    }
    std::function<void(const QString& Text, int ComposingIndex)> changed_;
    std::function<bool(QKeyEvent*)>                              key_;

protected:
    void inputMethodEvent(QInputMethodEvent* Event) override
    {
        QLineEdit::inputMethodEvent(Event);
        if (composing_ == Event->preeditString()) return;
        composing_ = Event->preeditString();
        tell();
    }
    bool event(QEvent* Event) override
    {
        // 판이 떠 있는 동안에는 프로그램의 단축키보다 먼저 받는다.
        if (Event->type() == QEvent::ShortcutOverride && key_ && static_cast<QKeyEvent*>(Event)->modifiers().testFlag(Qt::ControlModifier)) {
            Event->accept();
            return true;
        }
        return QLineEdit::event(Event);
    }
    void keyPressEvent(QKeyEvent* Event) override
    {
        if (!key_ || !key_(Event)) QLineEdit::keyPressEvent(Event);
    }

private:
    void tell()
    {
        auto Text = text();
        Text.insert(cursorPosition(), composing_);
        if (changed_) changed_(Text, composing_.isEmpty() ? -1 : cursorPosition() + int(composing_.size()) - 1);
    }
    QString composing_;
};

// ---------------------------------------------------------------- 카드

// 워크스페이스 카드 하나. 위젯은 카드보다 사방 1 px 크다(고른 카드의 바깥 테두리).
class WorkspaceCard final : public QAbstractButton {
public:
    explicit WorkspaceCard(QWidget* Parent) : QAbstractButton(Parent)
    {
        setCheckable(true);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover);
    }
    void SetEntry(const Entry& Value)
    {
        entry_ = Value;
        add_ = false;
        setObjectName(QStringLiteral("hc.workspace.card.") + Value.id_);
        auto Text = Value.name_;
        if (Value.current_) Text += QStringLiteral(", ") + NowText();
        else if (Value.otherWindow_) Text += QStringLiteral(", ") + OtherText();
        Text += QStringLiteral(", ") + Summary(Value);
        if (Value.number_) Text += QStringLiteral(", ") + CWorkspaceSwitcher::tr("번호 %1").arg(Value.number_);
        if (const auto Badge = BadgeText(Value); !Badge.isEmpty()) Text += QStringLiteral(", ") + Badge;
        setAccessibleName(Text);
        // 줄여 그린 이름은 도구 설명으로 전체를 보인다.
        updateTip();
        update();
    }
    void SetAdd()
    {
        add_ = true;
        entry_ = {};
        setObjectName("hc.workspace.card.new");
        setToolTip({});
        setAccessibleName(CWorkspaceSwitcher::tr("새 워크스페이스") + QStringLiteral(", Ctrl+N"));
        update();
    }
    bool badgeClick_ = false;
    const Entry& Value() const { return entry_; }
    void SetPictureHeight(int Height) { picture_ = Height; }
    // 그림 높이를 뺀 나머지: 여백과 테두리 18, 간격 16, 이름 줄, 상태 줄.
    static int Rest(const QFont& Font)
    {
        return 18 + 16 + qMax(20, QFontMetrics(fm::style::pixelFont(Font, 15, QFont::DemiBold)).height()) + qMax(16, QFontMetrics(fm::style::pixelFont(Font, 12)).height());
    }

protected:
    void mouseReleaseEvent(QMouseEvent* Event) override
    {
        badgeClick_ = !add_ && entry_.badge_ != Badge::None && badgeArea_.contains(Event->position());
        QAbstractButton::mouseReleaseEvent(Event);
    }
    void nextCheckState() override {}          // 고르기는 판이 정한다
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        const auto Card = QRectF(rect()).adjusted(1, 1, -1, -1);
        const bool Chosen = isChecked();
        QPen Pen(Colors[Chosen ? Token::Accent : add_ ? Token::BtnLine : Token::Line], Chosen ? 2 : 1);
        if (add_ && !Chosen) Pen.setDashPattern({3, 3});
        Painter.setPen(Pen);
        if (Chosen) Painter.setBrush(Colors[Token::AccentSoft]);
        else if (underMouse()) Painter.setBrush(Colors[Token::Tint]);
        else if (add_) Painter.setBrush(Qt::NoBrush);
        else Painter.setBrush(Colors[Token::Surface]);
        // 고른 카드는 테두리 1 px 와 그 바깥 1 px 를 한 줄로 그린다.
        Painter.drawRoundedRect(Chosen ? Card : Card.adjusted(.5, .5, -.5, -.5), 8, 8);
        if (add_) { paintAdd(&Painter, Card); return; }

        const qreal Left = Card.x() + 9, Width = Card.width() - 18;
        qreal Top = Card.y() + 9;
        const QRectF Picture(Left, Top, Width, picture_);
        if (entry_.picture_.isNull()) PaintBoxes(&Painter, Picture, BoxesOf(entry_), this);
        else paintPicture(&Painter, Picture, Colors);
        Top += picture_ + 8;

        const auto Name = nameFont();
        const QFontMetricsF Metrics(Name);
        const qreal Line = qMax<qreal>(20, Metrics.height());
        WorkspaceIcon(entry_.icon_, this).paint(&Painter, QRect(qRound(Left), qRound(Top + (Line - 16) / 2), 16, 16));
        const auto Now = entry_.current_ ? NowSize(NowText(), font()) : OtherSize(font());
        const auto Shown = Metrics.elidedText(entry_.name_, Qt::ElideRight, nameRoom());
        Painter.setFont(Name);
        Painter.setPen(Colors[Token::Fg]);
        Painter.drawText(QRectF(Left + 24, Top, nameRoom() + 1, Line), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Shown);
        const QRectF BadgeAt(QPointF(Left + 24 + Metrics.horizontalAdvance(Shown) + 8, Top + (Line - Now.height()) / 2), Now);
        if (entry_.current_) PaintNow(&Painter, BadgeAt, NowText(), Chosen, this);
        else if (entry_.otherWindow_) PaintOther(&Painter, BadgeAt, Chosen, this);
        if (entry_.number_) {
            const auto Keys = QString::number(entry_.number_);
            const auto Size = KeySize(Keys, font());
            PaintKey(&Painter, QRectF(QPointF(Left + Width - Size.width(), Top + (Line - Size.height()) / 2), Size), Keys, this);
        }
        Top += Line + 8;

        const auto Small = fm::style::pixelFont(font(), 12);
        const qreal Low = qMax<qreal>(16, QFontMetricsF(Small).height());
        const auto Text = BadgeText(entry_);
        const qreal Room = entry_.badge_ == Badge::None ? 0 : qMin(BadgeWidth(Text, font()), Width - 40);
        Painter.setFont(Small);
        Painter.setPen(Colors[Token::Fg2]);
        const qreal Free = Width - (Room > 0 ? Room + 8 : 0);
        Painter.drawText(QRectF(Left, Top, Free, Low), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetricsF(Small).elidedText(Summary(entry_), Qt::ElideRight, Free));
        badgeArea_ = Room >= 12 ? QRectF(Left + Width - Room, Top, Room, Low) : QRectF{};
        PaintBadge(&Painter, QPointF(Left + Width - Room, Top), Low, entry_.badge_, Text, Room, this);
    }

private:
    void resizeEvent(QResizeEvent* Event) override
    {
        QAbstractButton::resizeEvent(Event);
        updateTip();
    }
    void changeEvent(QEvent* Event) override
    {
        QAbstractButton::changeEvent(Event);
        if (Event->type() == QEvent::FontChange) updateTip();
    }
    void updateTip()
    {
        setToolTip(!add_ && QFontMetricsF(nameFont()).horizontalAdvance(entry_.name_) > nameRoom() ? entry_.name_ : QString());
    }
    QRectF badgeArea_;
    QFont nameFont() const { return fm::style::pixelFont(font(), 15, QFont::DemiBold); }
    qreal nameRoom() const
    {
        const qreal Width = this->width() - 20;
        return Width - 24 - (entry_.current_ ? NowSize(NowText(), font()).width() + 8 : entry_.otherWindow_ ? OtherSize(font()).width() + 8 : 0) - (entry_.number_ ? KeySize(QStringLiteral("9"), font()).width() + 8 : 0);
    }
    void paintPicture(QPainter* Painter, const QRectF& Area, const fm::style::ThemeColors& Colors)
    {
        const qreal Scale = devicePixelRatioF();
        if (fittedKey_ != entry_.picture_.cacheKey() || fittedFor_ != Area.size() || fittedScale_ != Scale) {
            fitted_ = FitPicture(entry_.picture_, Area.size(), Scale);
            fittedKey_ = entry_.picture_.cacheKey();
            fittedFor_ = Area.size();
            fittedScale_ = Scale;
        }
        const auto Place = fitted_.place_.translated(Area.topLeft());
        QPainterPath Shape;
        Shape.addRoundedRect(Place, 4, 4);
        Painter->save();
        Painter->setClipPath(Shape);
        Painter->drawPixmap(Place, fitted_.picture_, QRectF(fitted_.picture_.rect()));
        Painter->restore();
        Painter->setBrush(Qt::NoBrush);
        Painter->setPen(QPen(Colors[Token::Line], 1));
        Painter->drawRoundedRect(Place.adjusted(.5, .5, -.5, -.5), 3.5, 3.5);
    }
    void paintAdd(QPainter* Painter, const QRectF& Card)
    {
        const auto Font = fm::style::pixelFont(font(), 15);
        const QFontMetricsF Metrics(Font);
        const auto Text = CWorkspaceSwitcher::tr("새 워크스페이스");
        const auto Keys = QStringLiteral("Ctrl+N");
        const auto Size = KeySize(Keys, font());
        const qreal Line = qMax<qreal>(20, Metrics.height());
        qreal Top = Card.center().y() - (16 + 8 + Line + 8 + Size.height()) / 2;
        PaintMark(Painter, Mark::Plus, QRectF(Card.center().x() - 8, Top, 16, 16), InkColor(Ink::Muted, this), this);
        Top += 24;
        Painter->setFont(Font);
        Painter->setPen(InkColor(Ink::Muted, this));
        Painter->drawText(QRectF(Card.x() + 9, Top, Card.width() - 18, Line), Qt::AlignCenter | Qt::TextSingleLine, Metrics.elidedText(Text, Qt::ElideRight, Card.width() - 18));
        Top += Line + 8;
        PaintKey(Painter, QRectF(QPointF(Card.center().x() - Size.width() / 2, Top), Size), Keys, this);
    }

    Entry  entry_;
    bool   add_ = false;
    int    picture_ = 0;
    Fitted fitted_;
    qint64 fittedKey_ = 0;
    QSizeF fittedFor_;
    qreal  fittedScale_ = 0;
};

// 카드를 늘어놓는 판. 마지막은 '새 워크스페이스'다.
class CardBoard final : public QWidget {
public:
    explicit CardBoard(QWidget* Parent) : QWidget(Parent) {}

    std::function<void(WorkspaceCard*)>      created_;
    std::function<void(int, bool)>           clicked_;
    std::function<void(int, const QPoint&)>  menu_;

    void SetEntries(const QList<Entry>& Entries)
    {
        while (cards_.size() > Entries.size() + 1) delete cards_.takeLast();
        while (cards_.size() < Entries.size() + 1) {
            auto* Card = new WorkspaceCard(this);
            connect(Card, &QAbstractButton::clicked, this, [this, Card] { if (clicked_) clicked_(int(cards_.indexOf(Card)), Card->badgeClick_); });
            Card->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(Card, &QWidget::customContextMenuRequested, this, [this, Card](const QPoint& At) { if (menu_) menu_(int(cards_.indexOf(Card)), Card->mapToGlobal(At)); });
            Card->show();
            cards_.append(Card);
            if (created_) created_(Card);
        }
        for (int At = 0; At < Entries.size(); ++At) cards_[At]->SetEntry(Entries[At]);
        cards_.last()->SetAdd();
    }
    // 너비에 맞춰 놓고 전체 높이를 돌려준다. Picture 가 0이면 카드 너비에 맞춘 창 비율로 정한다.
    int Arrange(int Width, int Columns, int Picture, bool Dragging)
    {
        columns_ = Columns;
        const qreal Card = (Width - 2.0 * Edge - (Columns - 1) * Gap) / Columns;
        const int Shot = Picture ? Picture : qRound((Card - 17) * PictureRatio);
        const int Tall = Shot + WorkspaceCard::Rest(font());
        for (int At = 0; At < cards_.size(); ++At) {
            const int Left = qRound(Edge + (At % Columns) * (Card + Gap)), Right = qRound(Edge + (At % Columns) * (Card + Gap) + Card);
            cards_[At]->SetPictureHeight(Shot);
            cards_[At]->setGeometry(QRect(Left, Edge + (At / Columns) * (Tall + Gap), Right - Left, Tall).adjusted(-1, -1, 1, 1));
        }
        // 끄는 동안 새 카드에 놓는 일은 없다. 마지막 한 장 때문에 스크롤 막대가 남지 않게 한다.
        cards_.last()->setVisible(!Dragging);
        const int Lines = (int(cards_.size()) - int(Dragging) + Columns - 1) / Columns;
        return 2 * Edge + Lines * Tall + (Lines - 1) * Gap;
    }
    void Choose(int Index)
    {
        for (int At = 0; At < cards_.size(); ++At) cards_[At]->setChecked(At == Index);
        // 글자 칸이 포커스를 갖고 있으므로 고른 카드를 화면 읽기 프로그램에 따로 알린다.
        if (QAccessible::isActive() && Index >= 0 && Index < cards_.size()) {
            QAccessibleEvent Event(cards_[Index], QAccessible::Focus);
            QAccessible::updateAccessibility(&Event);
        }
    }
    int            Columns() const { return columns_; }
    int            Count() const { return int(cards_.size()); }
    WorkspaceCard* Card(int Index) const { return cards_.value(Index); }

private:
    QList<WorkspaceCard*> cards_;
    int                   columns_ = 3;
};

// ---------------------------------------------------------------- 찾은 것의 설명

class ResultPane final : public QWidget {
public:
    explicit ResultPane(QWidget* Parent) : QWidget(Parent)
    {
        setFixedWidth(PaneWidth);
        auto* Rows = new QVBoxLayout(this);
        Rows->setContentsMargins(Edge, Edge, Edge, Edge);
        Rows->setSpacing(Gap);
        picture_ = new WorkspacePicture;
        picture_->setFixedSize(PaneWidth - 2 * Edge, qRound((PaneWidth - 2 * Edge) * PictureRatio));
        title_ = new TextLabel({}, 15, Ink::Text, nullptr, QFont::DemiBold);
        title_->SetElide(Qt::ElideRight);
        detail_ = new TextLabel({}, 15, Ink::Muted);
        detail_->setTextFormat(Qt::PlainText);
        detail_->setWordWrap(true);
        auto* Text = new QVBoxLayout;
        Text->setSpacing(4);
        Text->addWidget(title_);
        Text->addWidget(detail_);
        table_ = new QWidget;
        auto* Grid = new QGridLayout(table_);
        Grid->setContentsMargins(0, 0, 0, 0);
        Grid->setHorizontalSpacing(Gap);
        Grid->setVerticalSpacing(4);
        Grid->setColumnMinimumWidth(0, 64);
        Grid->setColumnStretch(1, 1);
        for (int Line = 0; Line < 2; ++Line) {
            names_[Line] = new TextLabel({}, 15, Ink::Muted);
            values_[Line] = new TextLabel;
            values_[Line]->SetElide(Qt::ElideMiddle);
            Grid->addWidget(names_[Line], Line, 0);
            Grid->addWidget(values_[Line], Line, 1);
        }
        Rows->addWidget(picture_);
        Rows->addLayout(Text);
        Rows->addWidget(table_);
        Rows->addStretch(1);
    }
    void Show(const Entry* Of, const QString& Panel, const QString& Title, const QString& Detail, const QList<std::pair<QString, QString>>& Values)
    {
        picture_->setVisible(Of);
        if (Of) picture_->SetEntry(*Of);
        picture_->Highlight(Panel);
        title_->setText(Title);
        detail_->setText(Detail);
        detail_->setVisible(!Detail.isEmpty());
        table_->setVisible(!Values.isEmpty());
        for (int Line = 0; Line < 2; ++Line) {
            const bool Has = Line < Values.size();
            names_[Line]->setVisible(Has);
            values_[Line]->setVisible(Has);
            if (Has) { names_[Line]->setText(Values[Line].first); values_[Line]->setText(Values[Line].second); }
        }
    }

private:
    WorkspacePicture* picture_;
    TextLabel*        title_;
    TextLabel*        detail_;
    QWidget*          table_;
    TextLabel*        names_[2];
    TextLabel*        values_[2];
};

// ---------------------------------------------------------------- 판

CWorkspaceSwitcher::CWorkspaceSwitcher(QWidget* Owner)
    : QWidget(Owner, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), owner_(Owner), overview_(QKeySequence("Ctrl+Shift+`"))
{
    setObjectName("hc.workspace.switcher");
    setAccessibleName(tr("워크스페이스 전환"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    // 이것이 없으면 떠 있는 판의 칸에 한글을 넣을 수 없다.
    fm::ui::InputPopup::install(this);

    head_ = new QWidget(this);
    auto* Line = new QHBoxLayout(head_);
    Line->setContentsMargins(Edge, 0, Edge, 0);
    Line->setSpacing(16);
    edit_ = new FindEdit(head_);
    edit_->setObjectName("hc.workspace.switcher.find");
    edit_->setFrame(false);
    edit_->setPlaceholderText(tr("워크스페이스 · 탭 · 폴더 찾기"));
    edit_->setAccessibleName(edit_->placeholderText());
    edit_->setFont(fm::style::pixelFont(font(), 18));
    edit_->setStyleSheet(QStringLiteral("QLineEdit { background: transparent; border: none; padding: 0; }"));
    edit_->changed_ = [this](const QString& Text, int Composing) {
        if (find_ == Text) return;
        find_ = Text;
        query_ = SearchExpression(Text, Composing);
        rebuild();
    };
    edit_->key_ = [this](QKeyEvent* Event) { return key(Event); };
    merge_ = new SmallButton(tr("모든 창 합치기(&M)"), head_);
    merge_->setObjectName("hc.workspace.switcher.mergeAll");
    merge_->setFocusPolicy(Qt::TabFocus);
    connect(merge_, &QPushButton::clicked, this, [this] { finish(&CWorkspaceSwitcher::mergeAllRequested); });
    manage_ = new SmallButton(tr("워크스페이스 관리(&S)…"), head_);
    manage_->setObjectName("hc.workspace.switcher.manage");
    manage_->setFocusPolicy(Qt::TabFocus);
    connect(manage_, &QPushButton::clicked, this, [this] { finish(&CWorkspaceSwitcher::manageRequested); });
    Line->addWidget(new MarkLabel(Mark::Search, Ink::Text, head_));
    Line->addWidget(edit_, 1);
    Line->addWidget(merge_);
    Line->addWidget(manage_);

    scroll_ = new QScrollArea(this);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setFocusPolicy(Qt::NoFocus);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->viewport()->setAutoFillBackground(false);
    board_ = new CardBoard(scroll_);
    board_->setAutoFillBackground(false);
    board_->created_ = [this](WorkspaceCard* Card) {
        auto* Drag = new WorkspaceDrag(Card, owner_, [Card] { return Card->Value(); });
        connect(Drag, &WorkspaceDrag::dragging, this, [this](bool On) {
            dragging_ = On;
            for (auto* Button : {merge_, manage_}) {
                auto Policy = Button->sizePolicy();
                Policy.setRetainSizeWhenHidden(On && Button->isVisible());
                Button->setSizePolicy(Policy);
            }
            arrange();
            choose(chosen_);
        });
        connect(Drag, &WorkspaceDrag::detach, this, [this](const QString& Id, const QPoint& At) {
            finish(&CWorkspaceSwitcher::detachAtRequested, Id, At);
        });
        connect(Drag, &WorkspaceDrag::merge, this, [this](const QString& Id, CWorkspaceButton* Target) {
            finish(&CWorkspaceSwitcher::mergeAtRequested, Id, Target);
        });
        connect(Drag, &WorkspaceDrag::inside, this, [this](const QString& Id, const QPoint& At) {
            if (!scroll_->viewport()->rect().contains(scroll_->viewport()->mapFromGlobal(At))) return;
            for (int Index = 0; Index < board_->Count(); ++Index) {
                auto* Target = board_->Card(Index);
                if (!Target->rect().contains(Target->mapFromGlobal(At))) continue;
                const int To = qMin(Index, int(entries_.size()) - 1);
                if (To >= 0 && To != indexOf(Id)) emit reorderRequested(Id, To);
                return;
            }
        });
    };
    board_->clicked_ = [this](int Index, bool Hit) { choose(Index); accept(false, Hit); };
    board_->menu_ = [this](int Index, const QPoint& At) {
        if (Index >= entries_.size()) return;
        choose(Index);
        showMenu(entries_[Index].id_, At);
    };
    scroll_->setWidget(board_);

    rows_ = new QStandardItemModel(this);
    auto* List = new SwitchList(this);
    list_ = List;
    list_->setObjectName("hc.workspace.switcher.list");
    list_->setAccessibleName(tr("찾은 것"));
    list_->setModel(rows_);
    list_->setItemDelegate(new RowDelegate(&query_, list_));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setMouseTracking(true);
    list_->viewport()->setAutoFillBackground(false);
    list_->setStyleSheet(QStringLiteral("QListView { background: transparent; border: none; }"));
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QListView::clicked, this, [this, List](const QModelIndex& Index) { acceptRow(Index.row(), List->badgeClick_); });
    connect(list_->selectionModel(), &QItemSelectionModel::currentChanged, this, &CWorkspaceSwitcher::showRow);
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& At) {
        const auto Index = list_->indexAt(At);
        const auto Value = Index.data(RowRole).value<Row>();
        if (!Index.isValid() || Value.kind_ != Kind::Workspace) return;
        list_->setCurrentIndex(Index);
        showMenu(Value.id_, list_->viewport()->mapToGlobal(At));
    });
    pane_ = new ResultPane(this);
    nothing_ = new TextLabel(tr("찾은 것이 없습니다."), 15, Ink::Muted, this);
    nothing_->setAlignment(Qt::AlignCenter);
    hints_ = new HintLine(this);
    hints_->setObjectName("hc.workspace.switcher.hints");

    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    // 같은 프로그램의 다른 창(작업 창, 알림)으로 옮겨 가면 닫는다. 팝업이 떠 있는 동안 activeWindow() 는 바뀌지 않아 포커스를 가진 창으로 본다.
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this](const QWindow* Now) {
        if (Now) QTimer::singleShot(0, this, [this] {
            QPointer<QWindow> Focus = QGuiApplication::focusWindow();
            while (Focus && Focus->parent()) Focus = Focus->parent();
            // 이 판의 메뉴가 떠 있으면 그 메뉴가 포커스를 가진 창일 수 있다.
            if (!isVisible() || !Focus || !owner_ || Focus == windowHandle() || Focus == owner_->window()->windowHandle() || QApplication::activePopupWidget() != this) return;
            close();
            // 팝업이 닫히면 아래 창이 활성을 돌려받는다. 사용자가 옮겨 간 창을 다시 앞에 둔다.
            if (Focus) Focus->requestActivate();
        });
    });
    // 다른 프로그램으로 옮겨 가면 닫는다. 이 판이 활성을 넘겨받는 동안의 짧은 틈은 다음 차례에 다시 본다.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState) {
        QTimer::singleShot(0, this, [this] { if (isVisible() && QGuiApplication::applicationState() != Qt::ApplicationActive) close(); });
    });
}

CWorkspaceSwitcher::~CWorkspaceSwitcher() = default;

void CWorkspaceSwitcher::SetWindowOptions(WindowOptions Options)
{
    options_ = Options;
    if (opened_) updateHints();
}

void CWorkspaceSwitcher::SetEntries(const QList<Entry>& Entries)
{
    const auto Before = opened_ ? Selected() : QString();
    const bool Adding = opened_ && chosen_ == entries_.size();
    entries_ = Entries;
    board_->SetEntries(entries_);
    if (!opened_) return;
    const int Found = indexOf(Before);
    chosen_ = Adding ? int(entries_.size()) : Found >= 0 ? Found : qMin(chosen_, qMax(0, int(entries_.size()) - 1));
    rebuild();
}

void CWorkspaceSwitcher::SetFolders(const QList<FolderEntry>& Folders)
{
    folders_ = Folders;
    if (opened_ && view() == View::Found) rebuild();
}

void CWorkspaceSwitcher::SetPrevious(const QString& Id) { previous_ = Id; }

void CWorkspaceSwitcher::SetPictures(bool On)
{
    pictures_ = On;
    if (opened_) rebuild();
}

void CWorkspaceSwitcher::SetOverviewKey(const QKeySequence& Key) { overview_ = Key; }

int CWorkspaceSwitcher::indexOf(const QString& Id) const
{
    for (int At = 0; At < entries_.size(); ++At)
        if (entries_[At].id_ == Id) return At;
    return -1;
}

CWorkspaceSwitcher::View CWorkspaceSwitcher::view() const
{
    return !query_.pattern().isEmpty() ? View::Found : pictures_ ? View::Cards : View::Names;
}

void CWorkspaceSwitcher::Open()
{
    chosen_ = indexOf(previous_);
    // 바로 전 것이 없으면 지금 것이 아닌 첫 카드, 하나뿐이면 그 카드.
    for (int At = 0; chosen_ < 0 && At < entries_.size(); ++At)
        if (!entries_[At].current_) chosen_ = At;
    chosen_ = qMax(0, chosen_);
    opened_ = true;
    rebuild();
    show();
    edit_->setFocus(Qt::PopupFocusReason);
}

void CWorkspaceSwitcher::rebuild()
{
    const auto Now = view();
    if (Now != View::Cards) fillList();
    arrange();
    choose(chosen_);
    showRow();
}

void CWorkspaceSwitcher::fillList()
{
    const auto Before = list_->currentIndex().data(RowRole).value<Row>();
    const auto Append = [this](Row Value) {
        auto* Item = new QStandardItem(Value.title_);
        const bool Group = Value.kind_ == Kind::Group;
        auto Spoken = Value.title_;
        if (Value.current_) Spoken += QStringLiteral(", ") + NowText();
        if (Value.otherWindow_) Spoken += QStringLiteral(", ") + OtherText();
        for (const auto& Part : {Value.detail_, Value.badgeText_, Value.number_ ? tr("번호 %1").arg(Value.number_) : QString()})
            if (!Part.isEmpty()) Spoken += QStringLiteral(", ") + Part;
        Item->setData(Spoken, Qt::AccessibleTextRole);
        Item->setData(QVariant::fromValue(std::move(Value)), RowRole);
        Item->setFlags(Group ? Qt::NoItemFlags : Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        rows_->appendRow(Item);
    };
    const auto AppendGroup = [&](const QString& Title, QList<Row>& Found) {
        if (Found.isEmpty()) return;
        Row Head;
        Head.title_ = Title;
        Append(Head);
        for (auto& Item : Found) Append(std::move(Item));
    };
    const auto OfWorkspace = [this](const Entry& Value) {
        Row Item{Kind::Workspace, Value.id_};
        Item.icon_ = WorkspaceIcon(Value.icon_, list_);
        Item.title_ = Value.name_;
        Item.number_ = Value.number_;
        Item.current_ = Value.current_;
        Item.otherWindow_ = Value.otherWindow_;
        return Item;
    };
    const QSignalBlocker Blocker(list_->selectionModel());
    rows_->clear();
    if (view() == View::Names) {
        for (const auto& Value : entries_) {
            auto Item = OfWorkspace(Value);
            Item.badge_ = Value.badge_;
            Item.badgeText_ = BadgeText(Value);
            Append(std::move(Item));
        }
        return;
    }
    const auto Matches = [this](const QString& Text) { return !Text.isEmpty() && query_.match(Text).hasMatch(); };
    QList<Row> Workspaces, Tabs, Folders;
    for (const auto& Value : entries_) {
        if (Matches(Value.name_)) {
            auto Item = OfWorkspace(Value);
            Item.detail_ = Summary(Value);
            Item.searched_ = int(Item.detail_.size());
            Workspaces.append(std::move(Item));
        }
        for (const auto& Panel : Value.panels_)
            for (const auto& Tab : Panel.tabs_) {
                if (Tabs.size() >= MostTabs || (!Matches(Tab.title_) && !Matches(Tab.place_))) continue;
                Row Item{Kind::Tab, Value.id_, Panel.id_, Tab.id_, Tab.place_};
                Item.icon_ = Tab.icon_;
                Item.title_ = Tab.title_;
                Item.detail_ = Value.panels_.size() > 1 && !Panel.name_.isEmpty() ? tr("%1 › %2").arg(Value.name_, Panel.name_) : Value.name_;
                Item.searched_ = int(Item.detail_.size());
                if (!Tab.place_.isEmpty() && !Tab.tool_) Item.detail_ += QStringLiteral(" · ") + Tab.place_;
                Tabs.append(std::move(Item));
            }
    }
    for (const auto& Folder : folders_)
        if (Matches(Folder.title_) || Matches(Folder.place_)) {
            Row Item{Kind::Folder, {}, {}, {}, Folder.place_};
            Item.icon_ = WorkspaceIcon(QStringLiteral("folder"), list_);
            Item.title_ = Folder.title_;
            Item.detail_ = Folder.place_;
            Folders.append(std::move(Item));
        }
    AppendGroup(tr("워크스페이스 %1").arg(Workspaces.size()), Workspaces);
    AppendGroup(tr("열린 탭 %1").arg(Tabs.size()), Tabs);
    AppendGroup(tr("최근 폴더 %1").arg(Folders.size()), Folders);
    // 표시만 바뀌었을 때 고른 줄을 지킨다. 새로 찾았으면 첫 줄이다.
    int Current = -1;
    for (int At = 0; At < rows_->rowCount(); ++At) {
        const auto Value = rows_->item(At)->data(RowRole).value<Row>();
        if (Value.kind_ == Kind::Group) continue;
        if (Current < 0) Current = At;
        if (Value.kind_ == Before.kind_ && Value.id_ == Before.id_ && Value.panel_ == Before.panel_ && Value.tab_ == Before.tab_ && Value.place_ == Before.place_) { Current = At; break; }
    }
    if (Current >= 0) list_->setCurrentIndex(rows_->index(Current, 0));
}

void CWorkspaceSwitcher::arrange()
{
    if (!owner_) return;
    const auto* Window = owner_->window();
    QRect Frame(Window->mapToGlobal(QPoint()), Window->size());
    if (const auto Seen = Frame & owner_->screen()->availableGeometry(); Seen.width() >= 320 && Seen.height() >= 240) Frame = Seen;
    const auto Now = view();
    const bool Alone = entries_.size() < 2, Wide = Now == View::Found && pictures_;
    const int  Head = qMax(HeadHeight, edit_->fontMetrics().height() + 24);
    const int  Foot = (Now == View::Cards && !Alone) || Wide ? FootHeight : 0;
    const int  Width = qMin(Now == View::Cards ? (Alone ? SmallFrame : WideFrame) : Wide ? WideFrame : NameFrame, Frame.width() - 2 * Keep), Inner = Width - 2;
    const int  Most = qMax(80, Frame.height() - 2 * Keep - 2 - Head - Foot);
    merge_->setVisible(!dragging_ && std::any_of(entries_.cbegin(), entries_.cend(), [](const Entry& Item) { return Item.detached_; })
        && std::any_of(entries_.cbegin(), entries_.cend(), [](const Entry& Item) { return Item.otherWindow_; }));
    manage_->setVisible(!dragging_ && !Alone && Now != View::Names && (Wide || pictures_) && Inner >= 480);

    int Body = 0;
    if (Now == View::Cards) {
        int Columns = Alone ? 2 : entries_.size() <= 6 ? 3 : 4;
        while (Columns > 1 && (Inner - 2 * Edge - (Columns - 1) * Gap) / Columns < 200) --Columns;
        const int Picture = Alone && Columns == 2 ? 154 : 0;       // 시안의 카드 하나짜리 판
        const int Limit = Columns == 4 ? qMin(Most, FourBody) : Most;
        // 한 줄이 몇 픽셀 때문에 넘치면 그림만 조금 줄인다.
        int Shot = Picture;
        if (dragging_ && entries_.size() <= Columns) {
            const int Fit = Limit - 2 * Edge - WorkspaceCard::Rest(font());
            const int Normal = qRound(((Inner - 2.0 * Edge - (Columns - 1) * Gap) / Columns - 17) * PictureRatio);
            if (Fit > 0 && Fit < Normal && Fit >= Normal - 8) Shot = Fit;
        }
        int Tall = board_->Arrange(Inner, Columns, Shot, dragging_), Room = Inner;
        if (Tall > Limit) {
            Room -= scroll_->verticalScrollBar()->sizeHint().width();
            Tall = board_->Arrange(Room, Columns, Shot, dragging_);
        }
        board_->resize(Room, Tall);
        Body = qMin(Tall, Limit);
    } else {
        int Tall = 0;
        for (int At = 0; At < rows_->rowCount(); ++At) Tall += list_->sizeHintForRow(At);
        Body = qMin(Most, Wide ? FoundHeight : qMin(FoundHeight, qMax(Tall, NameRow * 2)));
    }
    frame_ = QSize(Width, 2 + Head + Body + Foot);
    const QPoint At(Frame.x() + (Frame.width() - frame_.width()) / 2, Frame.y() + qBound(0, (Frame.height() - frame_.height()) / 2, DropTop));
    const auto Place = QRect(At, frame_).marginsAdded(SoftShadow);
    if (dragging_) resize(Place.size());
    else setGeometry(Place);

    const QPoint Zero(SoftShadow.left() + 1, SoftShadow.top() + 1);
    head_->setGeometry(QRect(Zero, QSize(Inner, Head)));
    const QRect Middle(Zero.x(), Zero.y() + Head, Inner, Body);
    const bool Empty = Now == View::Found && !rows_->rowCount(), Side = Wide && !Empty && Inner >= PaneWidth + 320;
    scroll_->setVisible(Now == View::Cards);
    scroll_->setGeometry(Middle);
    list_->setVisible(Now != View::Cards && !Empty);
    list_->setGeometry(Side ? Middle.adjusted(0, 0, -PaneWidth, 0) : Middle);
    pane_->setVisible(Side);
    pane_->setGeometry(QRect(Middle.right() + 1 - PaneWidth, Middle.y(), PaneWidth, Body));
    nothing_->setVisible(Empty);
    nothing_->setGeometry(Middle);
    hints_->setVisible(Foot > 0);
    hints_->setGeometry(QRect(Zero.x(), Middle.bottom() + 1, Inner, FootHeight));
    update();
}

namespace {
// QMenu의 탭 뒤 글은 표시용이다. 판의 단축키는 메뉴가 키를 받을 때에도 같은 항목을 고른다.
class CardMenu final : public fm::ui::Menu {
public:
    using fm::ui::Menu::Menu;
    QAction* alternate_ = nullptr;
    QAction* rename_ = nullptr;
    QAction* remove_ = nullptr;

protected:
    void keyPressEvent(QKeyEvent* Event) override
    {
        const auto Modifiers = Event->modifiers() & ~Qt::KeypadModifier;
        QAction* Action = nullptr;
        if (Modifiers == Qt::ControlModifier && (Event->key() == Qt::Key_Enter || Event->key() == Qt::Key_Return)) Action = alternate_;
        if (Modifiers == Qt::NoModifier && Event->key() == Qt::Key_F2) Action = rename_;
        if (Modifiers == Qt::NoModifier && Event->key() == Qt::Key_Delete) Action = remove_;
        if (!Action) { fm::ui::Menu::keyPressEvent(Event); return; }
        Event->accept();
        if (!Action->isEnabled()) return;
        hide();
        Action->trigger();
    }
};

struct Choice {
    QString text_, menu_;
    Mark mark_;
    bool allowed_;
};
Choice ActionOf(const Entry& Value, WindowOptions Options, bool Alternate)
{
    if (Value.otherWindow_) {
        if (Options.bringHere_ != Alternate)
            return {CWorkspaceSwitcher::tr("이 창으로 가져오기"), CWorkspaceSwitcher::tr("이 창으로 가져오기(&W)"), Mark::Merge, Value.canBring_};
        return {CWorkspaceSwitcher::tr("그 창으로 가기"), CWorkspaceSwitcher::tr("그 창으로 가기(&O)"), Mark::Right, true};
    }
    if ((Options.newWindow_ && !Value.current_) != Alternate)
        return {CWorkspaceSwitcher::tr("새 창으로 열기"), CWorkspaceSwitcher::tr("새 창으로 열기(&W)"), Mark::Detach, Value.canDetach_};
    return {CWorkspaceSwitcher::tr("이 창에서 바꾸기"), CWorkspaceSwitcher::tr("이 창에서 열기(&O)"), Mark::Right, true};
}
}

void CWorkspaceSwitcher::updateHints()
{
    if (dragging_) {
        hints_->SetHints({{QStringLiteral("Esc"), tr("끌기 취소")}}, {});
        return;
    }
    QList<KeyHint> Left;
    const int Index = indexOf(Selected());
    if (Index >= 0) {
        for (bool Alternate : {false, true}) {
            const auto Action = ActionOf(entries_[Index], options_, Alternate);
            if (Action.allowed_) Left.append({Alternate ? QStringLiteral("Ctrl+Enter") : QStringLiteral("Enter"), Action.text_});
        }
    } else if (view() == View::Cards) Left.append({QStringLiteral("Enter"), tr("새 워크스페이스")});
    else return;
    Left.append({QStringLiteral("Esc"), tr("닫기")});
    hints_->SetHints(Left, {QStringLiteral("Ctrl+Shift+1~9"), tr("이 화면 없이 바로")});
}

void CWorkspaceSwitcher::choose(int Index)
{
    chosen_ = qBound(0, Index, int(entries_.size()));
    if (view() == View::Names) {
        chosen_ = qMin(chosen_, qMax(0, int(entries_.size()) - 1));
        list_->setCurrentIndex(rows_->index(chosen_, 0));
        return;
    }
    board_->Choose(dragging_ ? -1 : chosen_);
    updateHints();
    if (auto* Card = board_->Card(chosen_); Card && !dragging_ && view() == View::Cards) scroll_->ensureWidgetVisible(Card, 0, Edge);
}

void CWorkspaceSwitcher::Next()
{
    if (entries_.isEmpty()) return;
    if (view() == View::Found) { moveRow(1); return; }
    choose(chosen_ + 1 >= entries_.size() ? 0 : chosen_ + 1);
}

QString CWorkspaceSwitcher::Selected() const
{
    if (view() == View::Found) {
        const auto Value = list_->currentIndex().data(RowRole).value<Row>();
        return Value.kind_ == Kind::Workspace ? Value.id_ : QString();
    }
    return chosen_ < entries_.size() ? entries_[chosen_].id_ : QString();
}

QRect CWorkspaceSwitcher::PanelRect() const { return rect().marginsRemoved(SoftShadow); }

void CWorkspaceSwitcher::moveRow(int Step)
{
    const int Count = rows_->rowCount();
    int At = list_->currentIndex().row();
    for (int Tried = 0; Tried < Count; ++Tried) {
        At = (At + Step + Count) % Count;
        if (!(rows_->item(At)->flags() & Qt::ItemIsSelectable)) continue;
        list_->setCurrentIndex(rows_->index(At, 0));
        // 첫 줄로 갈 때는 그 위의 묶음 이름도 보인다.
        if (At > 0 && !(rows_->item(At - 1)->flags() & Qt::ItemIsSelectable)) list_->scrollTo(rows_->index(At - 1, 0));
        list_->scrollTo(rows_->index(At, 0));
        if (view() == View::Names) chosen_ = At;
        return;
    }
}

void CWorkspaceSwitcher::showRow()
{
    if (view() != View::Found) return;
    const auto Value = list_->currentIndex().data(RowRole).value<Row>();
    if (Value.kind_ == Kind::Group) return;
    const Entry* Of = nullptr;
    for (const auto& Item : entries_)
        if (Value.kind_ == Kind::Folder ? Item.current_ : Item.id_ == Value.id_) Of = &Item;
    QString Text, Panel;
    QList<std::pair<QString, QString>> Values;
    if (Value.kind_ == Kind::Workspace && Of) {
        Text = Of->current_ ? tr("%1 · 지금 쓰는 워크스페이스입니다.").arg(Summary(*Of)) : Summary(*Of);
        if (const auto Badge = BadgeText(*Of); !Badge.isEmpty()) Values.append({tr("표시"), Badge});
    } else if (Value.kind_ == Kind::Tab && Of) {
        for (const auto& Item : Of->panels_) {
            if (Item.id_ != Value.panel_) continue;
            Panel = Item.id_;
            const auto Place = Item.name_.isEmpty() || Item.name_.endsWith(tr("패널")) ? Item.name_ : tr("‘%1’ 패널").arg(Item.name_);
            Text = Place.isEmpty() || Of->panels_.size() < 2 ? tr("%1에 열린 탭입니다.").arg(Of->name_) : tr("%1의 %2에 열린 탭입니다.").arg(Of->name_, Place);
            for (const auto& Tab : Item.tabs_) {
                if (Tab.id_ != Value.tab_) continue;
                if (!Tab.place_.isEmpty()) Values.append({Tab.tool_ ? tr("위치") : tr("폴더"), Tab.place_});
                if (!Tab.selection_.isEmpty()) Values.append({tr("선택"), Tab.selection_});
            }
        }
    } else {
        Text = tr("지금 패널에 엽니다.");
        Values.append({tr("폴더"), Value.place_});
        if (Of) for (const auto& Item : Of->panels_) if (Item.current_) Panel = Item.id_;
    }
    pane_->Show(Of, Panel, Value.title_, Text, Values);
    if (Value.kind_ == Kind::Workspace) { updateHints(); return; }
    hints_->SetHints({{QStringLiteral("↑↓"), tr("고르기")},
                         {QStringLiteral("Enter"), Value.kind_ == Kind::Workspace ? tr("그 워크스페이스로 전환") : Value.kind_ == Kind::Tab ? tr("그 워크스페이스로 가서 탭 열기") : tr("지금 패널에 열기")}},
        {{}, tr("최근 폴더는 지금 패널에 엽니다")});
}

template<typename Signal, typename... Values> void CWorkspaceSwitcher::finish(Signal What, Values... Data)
{
    // 받는 쪽이 창을 바꾸거나 다른 창을 띄워도 이 판이 남아 있지 않게 먼저 닫는다. 지우기는 이벤트 루프로 미뤄진다.
    if (std::exchange(done_, true)) return;
    close();
    emit (this->*What)(Data...);
}

void CWorkspaceSwitcher::accept(bool Alternate, bool BadgeClick)
{
    const int Index = indexOf(Selected());
    if (Index >= 0) {
        if (ActionOf(entries_[Index], options_, Alternate).allowed_)
            finish(BadgeClick ? &CWorkspaceSwitcher::badgeRequested : Alternate ? &CWorkspaceSwitcher::alternateRequested : &CWorkspaceSwitcher::switchRequested, entries_[Index].id_);
        return;
    }
    if (Alternate) return;
    if (view() == View::Found) { acceptRow(list_->currentIndex().row()); return; }
    if (chosen_ >= entries_.size()) finish(&CWorkspaceSwitcher::createRequested);
}

void CWorkspaceSwitcher::acceptRow(int Line, bool BadgeClick)
{
    const auto Value = rows_->index(Line, 0).data(RowRole).value<Row>();
    switch (Value.kind_) {
    case Kind::Workspace:
        if (const int Index = indexOf(Value.id_); Index >= 0 && ActionOf(entries_[Index], options_, false).allowed_)
            finish(BadgeClick ? &CWorkspaceSwitcher::badgeRequested : &CWorkspaceSwitcher::switchRequested, Value.id_);
        break;
    case Kind::Tab: finish(&CWorkspaceSwitcher::tabRequested, Value.id_, Value.panel_, Value.tab_); break;
    case Kind::Folder: finish(&CWorkspaceSwitcher::folderRequested, Value.place_); break;
    case Kind::Group: break;
    }
}

void CWorkspaceSwitcher::showMenu(const QString& Id, const QPoint& Global)
{
    const int Index = indexOf(Id);
    if (Index < 0) return;
    auto* Menu = new CardMenu(this);
    Menu->setObjectName("hc.workspace.card.menu");
    Menu->setItemHeight(32);
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    Menu->setMinimumWidth(304 + Menu->shadowMargins().left() + Menu->shadowMargins().right());
    const auto Add = [&](Mark Which, const QString& Text, auto What) {
        auto* Item = Menu->addAction(MarkIcon(Which, Menu), Text);
        connect(Item, &QAction::triggered, this, [this, What, Id] { finish(What, Id); });
        return Item;
    };
    Menu->setDefaultAction(nullptr);
    const auto& Value = entries_.at(Index);
    for (bool Alternate : {false, true}) {
        const auto Action = ActionOf(Value, options_, Alternate);
        if (Value.current_ && Alternate && !Action.allowed_) continue;
        auto* Item = Add(Action.mark_, Action.menu_ + (Alternate ? QStringLiteral("\tCtrl+Enter") : QStringLiteral("\tEnter")),
            Alternate ? &CWorkspaceSwitcher::alternateRequested : &CWorkspaceSwitcher::switchRequested);
        Item->setEnabled(Action.allowed_);
        if (Alternate) Menu->alternate_ = Item;
    }
    Menu->addSeparator();
    Menu->rename_ = Add(Mark::Pen, tr("이름과 아이콘 바꾸기(&R)…") + QStringLiteral("\tF2"), &CWorkspaceSwitcher::renameRequested);
    Add(Mark::Copies, tr("복제(&C)"), &CWorkspaceSwitcher::duplicateRequested);
    Menu->remove_ = Add(Mark::Close, tr("삭제(&D)…") + QStringLiteral("\tDel"), &CWorkspaceSwitcher::deleteRequested);
    if (entries_.size() < 2) {
        Menu->remove_->setEnabled(false);
        Menu->remove_->setToolTip(tr("마지막 하나는 삭제할 수 없습니다."));
        Menu->setToolTipsVisible(true);
    }
    Menu->popup(Global);
    for (auto* Item : Menu->actions()) if (Item->isEnabled()) { Menu->setActiveAction(Item); break; }
}

bool CWorkspaceSwitcher::key(QKeyEvent* Event)
{
    const auto Plain = Event->modifiers() & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
    const int  Key = Event->key();
    const auto Digit = [&] {
        // Shift 를 누르면 key() 는 '!' 같은 글자가 된다. 자판의 숫자 자리는 가상 키로 본다.
        const auto Virtual = Event->nativeVirtualKey();
        if (Virtual >= '1' && Virtual <= '9') return int(Virtual - '0');
        return Key >= Qt::Key_1 && Key <= Qt::Key_9 ? Key - Qt::Key_0 : 0;
    };
    if (Plain == (Qt::ControlModifier | Qt::ShiftModifier)) {
        const bool Tick = Key == Qt::Key_QuoteLeft || Key == Qt::Key_AsciiTilde || Event->nativeVirtualKey() == VK_OEM_3;
        if (Tick) { Next(); return true; }
        if (const int Number = Digit()) {
            for (const auto& Value : entries_)
                if (Value.number_ == Number) { finish(&CWorkspaceSwitcher::switchRequested, Value.id_); break; }
            return true;
        }
    }
    if (!overview_.isEmpty() && overview_ == QKeySequence(Event->keyCombination())) { Next(); return true; }
    if (Plain == Qt::ControlModifier && (Key == Qt::Key_Return || Key == Qt::Key_Enter)) { accept(true); return true; }
    if (Plain == Qt::AltModifier && Key == Qt::Key_M && merge_->isVisible()) { merge_->click(); return true; }
    if (Plain == Qt::ControlModifier && Key == Qt::Key_N) { finish(&CWorkspaceSwitcher::createRequested); return true; }
    if (Plain == Qt::AltModifier && Key == Qt::Key_S && manage_->isVisible()) { finish(&CWorkspaceSwitcher::manageRequested); return true; }
    if (Key == Qt::Key_Menu || (Plain == Qt::ShiftModifier && Key == Qt::Key_F10)) {
        if (const auto Id = Selected(); !Id.isEmpty()) {
            const auto* Card = board_->Card(chosen_);
            const auto  Line = list_->visualRect(list_->currentIndex());
            showMenu(Id, view() == View::Cards ? Card->mapToGlobal(QPoint(24, Card->height() / 2)) : list_->viewport()->mapToGlobal(QPoint(Edge, Line.bottom())));
        }
        return true;
    }
    if (Plain != Qt::NoModifier) return false;
    const auto Now = view();
    switch (Key) {
    case Qt::Key_F2:
    case Qt::Key_Delete:
        if (Now == View::Found || Selected().isEmpty()) return false;
        if (Key == Qt::Key_F2) finish(&CWorkspaceSwitcher::renameRequested, Selected());
        else if (entries_.size() > 1) finish(&CWorkspaceSwitcher::deleteRequested, Selected());
        return true;
    case Qt::Key_Escape: close(); return true;
    case Qt::Key_Return:
    case Qt::Key_Enter: accept(); return true;
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (Now != View::Cards) moveRow(Key == Qt::Key_Up ? -1 : 1);
        else {
            const int Columns = board_->Columns(), Count = board_->Count();
            const int To = chosen_ + (Key == Qt::Key_Up ? -Columns : Columns);
            // 마지막 줄이 짧으면 바로 위 카드에서 끝 카드로 내려간다.
            if (To >= 0 && To < Count) choose(To);
            else if (Key == Qt::Key_Down && chosen_ / Columns < (Count - 1) / Columns) choose(Count - 1);
        }
        return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
        if (Now != View::Cards) return false;          // 찾는 글 안에서 움직인다
        choose(qBound(0, chosen_ + (Key == Qt::Key_Left ? -1 : 1), board_->Count() - 1));
        return true;
    case Qt::Key_Home:
    case Qt::Key_End:
        if (Now != View::Cards) return false;
        choose(Key == Qt::Key_Home ? 0 : board_->Count() - 1);
        return true;
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
        if (Now == View::Cards) {
            const int Lines = qMax(1, scroll_->viewport()->height() / qMax(1, board_->Card(0)->height()));
            choose(qBound(0, chosen_ + (Key == Qt::Key_PageUp ? -1 : 1) * Lines * board_->Columns(), board_->Count() - 1));
        } else
            for (int Left = 8; Left > 0; --Left) {
                const int Row = list_->currentIndex().row();
                if ((Key == Qt::Key_PageUp && Row <= 1) || (Key == Qt::Key_PageDown && Row >= rows_->rowCount() - 1)) break;
                moveRow(Key == Qt::Key_PageUp ? -1 : 1);
            }
        return true;
    default: return false;
    }
}

void CWorkspaceSwitcher::keyPressEvent(QKeyEvent* Event)
{
    // 관리 단추에 포커스가 있을 때. 닫기와 전환 키는 그대로 듣고 Enter 는 그 단추를 누른다.
    if (merge_->hasFocus() && (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter)) { merge_->click(); return; }
    if (manage_->hasFocus() && (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter)) { manage_->click(); return; }
    if (!key(Event)) QWidget::keyPressEvent(Event);
}

void CWorkspaceSwitcher::mousePressEvent(QMouseEvent* Event)
{
    // 그림자 자리를 누른 것은 판 밖을 누른 것이다.
    if (!PanelRect().contains(Event->position().toPoint())) { close(); return; }
    QWidget::mousePressEvent(Event);
}

void CWorkspaceSwitcher::paintEvent(QPaintEvent* Event)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    const auto Panel = QRectF(PanelRect());
    // 캐럿이 깜박이거나 카드 하나를 다시 그릴 때는 그림자를 건너뛴다.
    if (!Panel.adjusted(8, 8, -8, -8).contains(QRectF(Event->rect()))) PaintSoftShadow(&Painter, Panel, Colors[Token::Shadow]);
    Painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath Shape;
    Shape.addRoundedRect(Panel, 8, 8);
    Painter.setClipPath(Shape);
    Painter.fillRect(Panel, Colors[Token::Win]);
    const auto Band = [&](const QRect& Area, Token Color, bool LineAbove) {
        Painter.fillRect(Area, Colors[Color]);
        Painter.fillRect(QRect(Area.x(), LineAbove ? Area.top() : Area.bottom(), Area.width(), 1), Colors[Token::Line]);
    };
    if (view() != View::Cards && list_->isVisible()) {
        Painter.fillRect(list_->geometry(), Colors[Token::Surface]);
        if (pane_->isVisible()) Painter.fillRect(QRect(pane_->x() - 1, pane_->y(), 1, pane_->height()), Colors[Token::Line]);
    }
    Band(head_->geometry(), Token::Surface, false);
    if (hints_->isVisible()) Band(hints_->geometry(), Token::Foot, true);
    Painter.setClipping(false);
    Painter.setBrush(Qt::NoBrush);
    Painter.setPen(QPen(Colors[Token::Line], 1));
    Painter.drawRoundedRect(Panel.adjusted(.5, .5, -.5, -.5), 7.5, 7.5);
}
}
