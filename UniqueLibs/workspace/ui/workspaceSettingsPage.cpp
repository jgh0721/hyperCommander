#include "stdafx.h"
#include "workspaceSettingsPage.hpp"
#include <QScrollArea>

/// 모듈

/// UIs
#include "multiWindowCard.hpp"
#include "workspaceBooks.hpp"
#include "workspaceMarks.hpp"
#include "workspacePicture.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/ReorderList.h>
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QLoggingCategory>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUuid>
#include <QtMath>

#include <ranges>
#include <utility>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceSettings, "hc.settings.workspace")

namespace hc::ui::workspace {
using fm::style::Token;
using hc::workspace::PanelLayout;
using Preset = PanelLayout::Preset;

namespace {
constexpr int Edge = 16, RowTall = 32, RowGap = 8, LineTall = 40, ListWidth = 336, LabelWidth = 96, ChoiceWidth = 208, ListRows = 6, NameLimit = 60;
constexpr Preset Presets[] = {Preset::One, Preset::SideBySide, Preset::NarrowWide, Preset::Stacked, Preset::OneAndTwo, Preset::Four};
enum Role { IdRole = Qt::UserRole, IconRole, NumberRole, TabsRole, LayoutRole };

QString NewId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
int     LineHeight(const QFont& Font) { return qMax(LineTall, QFontMetrics(fm::style::pixelFont(Font, 15)).height() + 16); }

void PaintLine(QPainter* Painter, const QStyleOptionViewItem& Option)
{
    const auto& Colors = fm::style::themeColorsFor(Option.widget);
    const bool Chosen = Option.state.testFlag(QStyle::State_Selected);
    if (Chosen) Painter->fillRect(Option.rect, Colors[Token::AccentSoft]);
    else if (Option.state.testFlag(QStyle::State_MouseOver)) Painter->fillRect(Option.rect, Colors[Token::Tint]);
    if (!Chosen) return;
    Painter->setBrush(Qt::NoBrush);
    Painter->setPen(QPen(Colors[Token::Focus], 2, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    Painter->drawRect(QRectF(Option.rect).adjusted(1, 1, -1, -1));
}

void PaintName(QPainter* Painter, const QRectF& Area, const QString& Text, const QStyleOptionViewItem& Option)
{
    const auto Font = fm::style::pixelFont(Option.font, 15);
    Painter->setFont(Font);
    Painter->setPen(InkColor(Ink::Text, Option.widget));
    Painter->drawText(Area, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetricsF(Font).elidedText(Text, Qt::ElideRight, Area.width()));
}

// 끌기 손잡이 · 그림 · 이름 · 번호.
class WorkspaceLine final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex&) const override { return {100, LineHeight(Option.font)}; }
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {
        Painter->save();
        PaintLine(Painter, Option);
        const auto& Area = Option.rect;
        const qreal Middle = Area.y() + Area.height() / 2.0;
        PaintMark(Painter, Mark::Grip, QRectF(Area.x() + 8, Middle - 8, 16, 16), InkColor(Ink::Faint, Option.widget), Option.widget);
        PaintMark(Painter, MarkOf(Index.data(IconRole).toString()), QRectF(Area.x() + 32, Middle - 8, 16, 16), InkColor(Ink::Text, Option.widget), Option.widget);
        qreal Right = Area.right() + 1 - 8;
        if (const auto Number = Index.data(NumberRole).toInt(); Number > 0) {
            const auto Keys = QString::number(Number);
            const auto Size = KeySize(Keys, Option.font);
            Right -= Size.width();
            PaintKey(Painter, QRectF(QPointF(Right, Middle - Size.height() / 2), Size), Keys, Option.widget);
            Right -= 8;
        }
        PaintName(Painter, QRectF(Area.x() + 56, Area.y(), Right - Area.x() - 56, Area.height()), Index.data().toString(), Option);
        Painter->restore();
    }
};

// 자리 표시 · 이름 · 탭 수. 이름을 그 자리에서 고친다.
class PanelLine final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex&) const override { return {100, LineHeight(Option.font)}; }
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {
        Painter->save();
        PaintLine(Painter, Option);
        const auto& Area = Option.rect;
        const auto Font = fm::style::pixelFont(Option.font, 15);
        Index.data(LayoutRole).value<QIcon>().paint(Painter, QRect(Area.x() + 8, Area.y() + (Area.height() - 16) / 2, 24, 16));
        const auto Tabs = tr("탭 %1").arg(Index.data(TabsRole).toInt());
        const qreal Width = QFontMetricsF(Font).horizontalAdvance(Tabs);
        Painter->setFont(Font);
        Painter->setPen(InkColor(Ink::Muted, Option.widget));
        Painter->drawText(QRectF(Area.right() + 1 - 8 - Width, Area.y(), Width + 1, Area.height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Tabs);
        PaintName(Painter, QRectF(Area.x() + 40, Area.y(), Area.width() - 40 - Width - 16, Area.height()), Index.data().toString(), Option);
        Painter->restore();
    }
    QWidget* createEditor(QWidget* Parent, const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        auto* Edit = new QLineEdit(Parent);
        Edit->setObjectName("hc.settings.workspace.panelName");
        Edit->setMaxLength(NameLimit);
        Edit->setAccessibleName(tr("패널 이름"));
        return Edit;
    }
    void setEditorData(QWidget* Editor, const QModelIndex& Index) const override
    {
        // 자리 이름은 흐린 글로만 보여, 비워 두면 다시 자리 이름이 된다.
        auto* Edit = static_cast<QLineEdit*>(Editor);
        Edit->setText(Index.data(Qt::EditRole).toString());
        Edit->setPlaceholderText(Index.data(Qt::ToolTipRole).toString());
        Edit->selectAll();
    }
    void updateEditorGeometry(QWidget* Editor, const QStyleOptionViewItem& Option, const QModelIndex&) const override
    {
        const int Tall = qMin(Option.rect.height() - 4, qMax(RowTall, Editor->sizeHint().height()));
        Editor->setGeometry(Option.rect.x() + 36, Option.rect.y() + (Option.rect.height() - Tall) / 2, Option.rect.width() - 40, Tall);
    }
};

// QListWidgetItem 은 보이는 글과 고칠 글이 같다. 자리 이름과 붙인 이름을 나누어 담는다.
class PanelItem final : public QListWidgetItem {
public:
    using QListWidgetItem::QListWidgetItem;
    QVariant data(int Which) const override
    {
        if (Which == Qt::DisplayRole) { const auto Name = QListWidgetItem::data(Qt::UserRole + 20).toString(); return Name.isEmpty() ? QListWidgetItem::data(Qt::ToolTipRole) : Name; }
        if (Which == Qt::EditRole) return QListWidgetItem::data(Qt::UserRole + 20);
        return QListWidgetItem::data(Which);
    }
    void setData(int Which, const QVariant& Value) override { QListWidgetItem::setData(Which == Qt::EditRole || Which == Qt::DisplayRole ? Qt::UserRole + 20 : Which, Value); }
};

void Prepare(QListWidget* List)
{
    List->setFrameShape(QFrame::NoFrame);
    List->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    List->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    List->setMouseTracking(true);
    List->setSpacing(0);
    // 둥근 상자가 바탕을 그린다. 고른 줄이 상자 밖으로 나오지 않는다.
    List->viewport()->setAutoFillBackground(false);
    List->setStyleSheet({});
}

QVBoxLayout* CardRows(fm::ui::Card* Card)
{
    auto* Rows = new QVBoxLayout(Card);
    Rows->setContentsMargins(Edge, Edge, Edge, Edge);
    Rows->setSpacing(RowGap);
    return Rows;
}

QHBoxLayout* FieldRow(TextLabel* Label, QWidget* Buddy)
{
    auto* Line = new QHBoxLayout;
    Line->setSpacing(RowGap);
    Label->setFixedWidth(LabelWidth + Edge - RowGap);
    Label->setMinimumHeight(RowTall);
    Label->setBuddy(Buddy);
    Line->addWidget(Label);
    return Line;
}
}

// 배치 표시와 이름, 꺾쇠.
class LayoutButton final : public QPushButton {
public:
    explicit LayoutButton(QWidget* Parent = nullptr) : QPushButton(Parent)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAutoDefault(false);
    }
    void Show(const PanelLayout& Layout, const QString& Title)
    {
        shown_ = Layout;
        title_ = Title;
        setAccessibleName(tr("배치: %1").arg(Title));
        updateGeometry();
        update();
    }
    void SetOpen(bool On) { open_ = On; update(); }
    // 가장 긴 이름에 맞춘 늘 같은 너비. 고른 워크스페이스에 따라 옆 단추와 페이지 너비가 움직이지 않는다.
    QSize sizeHint() const override
    {
        const QFontMetricsF Metrics(fm::style::pixelFont(font(), 15));
        qreal Widest = Metrics.horizontalAdvance(CWorkspaceSettingsPage::tr("직접 나눔"));
        for (const auto Kind : Presets) Widest = qMax(Widest, Metrics.horizontalAdvance(PresetTitle(Kind)));
        return {qCeil(34 + 24 + 8 + Widest + 8 + 16), qMax(RowTall, qRound(Metrics.height()) + 12)};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        PaintButtonFrame(&Painter, this, open_);
        const auto Font = fm::style::pixelFont(font(), 15);
        if (!isEnabled()) Painter.setOpacity(.5);
        const bool Compact = width() < sizeHint().width();
        if (!Compact) PaintLayoutMark(&Painter, QRectF(17, (height() - 16) / 2.0, 24, 16), shown_, {}, this);
        Painter.setFont(Font);
        Painter.setPen(InkColor(Ink::Text, this));
        const int Left = Compact ? 9 : 49, Right = Compact ? 28 : 40;
        Painter.drawText(QRectF(Left, 0, width() - Left - Right, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, title_);
        PaintMark(&Painter, Mark::Down, QRectF(width() - (Compact ? 24 : 33), (height() - 16) / 2.0, 16, 16), InkColor(Ink::Text, this), this);
    }

private:
    PanelLayout shown_;
    QString     title_;
    bool        open_ = false;
};

QString CWorkspaceSettingsPage::Description() { return tr("하는 일마다 패널 배치와 탭을 따로 두고 Ctrl+Shift+`로 바꿔 씁니다."); }

CWorkspaceSettingsPage::CWorkspaceSettingsPage(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.settings.workspace");
    auto* Root = new QVBoxLayout(this);
    Root->setContentsMargins(0, 0, 0, 0);
    Root->setSpacing(Edge);
    auto* Upper = new QHBoxLayout;
    Upper->setSpacing(Edge);
    Root->addLayout(Upper);

    // ---- 목록
    listCard_ = new fm::ui::Card(tr("목록 %1개").arg(0));
    listCard_->setFixedWidth(ListWidth);
    auto* ListRowsBox = CardRows(listCard_);
    listBox_ = new ListBox;
    list_ = new fm::ui::ReorderListWidget;
    list_->setObjectName("hc.settings.workspace.list");
    list_->setAccessibleName(tr("워크스페이스 목록"));
    list_->setItemDelegate(new WorkspaceLine(list_));
    Prepare(list_);
    listBox_->layout()->addWidget(list_);
    ListRowsBox->addWidget(listBox_);
    auto* Buttons = listButtons_ = new QHBoxLayout;
    Buttons->setSpacing(RowGap);
    const auto Push = [this](const QString& Text, const char* Name) {
        auto* Button = new QPushButton(Text);
        Button->setObjectName(Name);
        Button->setAutoDefault(false);
        return Button;
    };
    auto* AddButton = Push(tr("추가(&A)…"), "hc.settings.workspace.add");
    fm::style::setButtonRole(AddButton, fm::style::ButtonRole::Primary);
    auto* Copy = Push(tr("복제(&D)"), "hc.settings.workspace.duplicate");
    remove_ = Push(tr("삭제(&Y)…"), "hc.settings.workspace.remove");
    for (auto* Button : {AddButton, Copy, remove_}) Buttons->addWidget(Button);
    Buttons->addStretch(1);
    ListRowsBox->addLayout(Buttons);
    auto* Hint = new TextLabel(tr("끌어서 순서를 바꾸면 번호도 바뀝니다. 앞의 아홉 개만 Ctrl+Shift+번호를 씁니다."), 12, Ink::Faint);
    Hint->setWordWrap(true);
    ListRowsBox->addWidget(Hint);
    ListRowsBox->addStretch(1);
    Upper->addWidget(listCard_);

    // ---- 고른 워크스페이스
    itemCard_ = new fm::ui::Card(QStringLiteral(" "));
    auto* Rows = CardRows(itemCard_);
    name_ = new QLineEdit;
    name_->setObjectName("hc.settings.workspace.name");
    name_->setMaxLength(NameLimit);
    name_->setMinimumHeight(RowTall);
    icon_ = new CIconButton;
    icon_->setObjectName("hc.settings.workspace.icon");
    auto* NameLine = FieldRow(new TextLabel(tr("이름(&I)"), 15, Ink::Muted), name_);
    NameLine->addWidget(name_, 1);
    NameLine->addWidget(icon_);
    Rows->addLayout(NameLine);
    layout_ = new LayoutButton;
    layout_->setObjectName("hc.settings.workspace.layout");
    right_ = Push(tr("오른쪽에 추가"), "hc.settings.workspace.splitRight");
    right_->setIcon(MarkIcon(Mark::SplitRight, right_));
    down_ = Push(tr("아래에 추가"), "hc.settings.workspace.splitDown");
    down_->setIcon(MarkIcon(Mark::SplitDown, down_));
    for (auto* Button : {right_, down_}) {
        Button->setIconSize({16, 16});
        Button->setAccessibleName(Button->text());
    }
    if (auto* Scroll = qobject_cast<QScrollArea*>(Parent)) Scroll->viewport()->installEventFilter(this);
    auto* LayoutLine = FieldRow(new TextLabel(tr("배치(&L)"), 15, Ink::Muted), layout_);
    for (auto* Button : {static_cast<QPushButton*>(layout_), right_, down_}) LayoutLine->addWidget(Button);
    LayoutLine->addStretch(1);
    Rows->addLayout(LayoutLine);
    Rows->addSpacing(RowGap);
    auto* Middle = middleRow_ = new QHBoxLayout;
    Middle->setSpacing(Edge);
    picture_ = new WorkspacePicture;
    picture_->setObjectName("hc.settings.workspace.picture");
    picture_->setFixedSize(260, 176);
    picture_->SetPickable(true);
    Middle->addWidget(picture_, 0, Qt::AlignTop);
    auto* PanelRows = new QVBoxLayout;
    PanelRows->setSpacing(RowGap);
    panelBox_ = new ListBox;
    panels_ = new QListWidget;
    panels_->setObjectName("hc.settings.workspace.panels");
    panels_->setAccessibleName(tr("패널 목록"));
    panels_->setItemDelegate(new PanelLine(panels_));
    panels_->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::DoubleClicked);
    Prepare(panels_);
    panelBox_->layout()->addWidget(panels_);
    PanelRows->addWidget(panelBox_);
    auto* PanelButtons = new QHBoxLayout;
    PanelButtons->setSpacing(RowGap);
    renamePanel_ = Push(tr("이름 바꾸기(&E)"), "hc.settings.workspace.renamePanel");
    closePanel_ = Push(tr("패널 닫기(&X)…"), "hc.settings.workspace.closePanel");
    PanelButtons->addWidget(renamePanel_);
    PanelButtons->addWidget(closePanel_);
    PanelButtons->addStretch(1);
    PanelRows->addLayout(PanelButtons);
    PanelRows->addStretch(1);
    Middle->addLayout(PanelRows, 1);
    Rows->addLayout(Middle);
    target_ = new QCheckBox(tr("언제나 복사 · 이동의 대상으로(&T)"));
    target_->setObjectName("hc.settings.workspace.target");
    targetLabel_ = new TextLabel({}, 15, Ink::Muted);
    targetLabel_->SetElide(Qt::ElideRight);
    auto* TargetLine = FieldRow(targetLabel_, nullptr);
    TargetLine->addWidget(target_);
    TargetLine->addStretch(1);
    Rows->addLayout(TargetLine);
    open_ = new QComboBox;
    open_->setObjectName("hc.settings.workspace.open");
    open_->setFixedWidth(ChoiceWidth);
    open_->addItem(tr("마지막 탭 그대로"), false);
    open_->addItem(tr("정한 탭만"), true);
    auto* OpenLine = FieldRow(new TextLabel(tr("켤 때 열기(&S)"), 15, Ink::Muted), open_);
    OpenLine->addWidget(open_);
    auto* OpenHint = new TextLabel(tr("‘정한 탭만’은 켤 때마다 처음 모습으로"), 12, Ink::Muted);
    OpenHint->SetElide(Qt::ElideRight);
    OpenLine->addWidget(OpenHint, 1);
    Rows->addLayout(OpenLine);
    Rows->addStretch(1);
    Upper->addWidget(itemCard_, 1);

    windows_ = new MultiWindowCard;
    Root->addWidget(windows_);
    connect(windows_, &MultiWindowCard::edited, this, &CWorkspaceSettingsPage::edited);

    // ---- 공통
    auto* CommonCard = new fm::ui::Card(tr("공통"));
    auto* CommonOuter = CardRows(CommonCard);
    common_ = new QWidget;
    CommonOuter->addWidget(common_);
    auto* Common = new QVBoxLayout(common_);
    Common->setContentsMargins(0, 0, 0, 0);
    Common->setSpacing(RowGap);
    const auto Choice = [this](const char* Name, std::initializer_list<std::pair<QString, QVariant>> Values) {
        auto* Combo = new QComboBox;
        Combo->setObjectName(Name);
        Combo->setFixedWidth(ChoiceWidth);
        for (const auto& [Text, Value] : Values) Combo->addItem(Text, Value);
        connect(Combo, &QComboBox::currentIndexChanged, this, [this] { if (!filling_) emit edited(); });
        return Combo;
    };
    const auto Line = [](const QString& Text, std::initializer_list<QWidget*> Fields) {
        auto* Row = new QHBoxLayout;
        Row->setSpacing(Edge);
        auto* Caption = new TextLabel(Text);
        Caption->setMinimumHeight(RowTall);
        Caption->setWordWrap(true);
        Row->addWidget(Caption, 1);
        for (auto* Field : Fields) Row->addWidget(Field, 0, Qt::AlignVCenter);
        auto* Main = *(Fields.end() - 1);
        Caption->setBuddy(Main);
        Main->setAccessibleName(Text);
        return Row;
    };
    const auto Pair = [Common](QLayout* Left, QLayout* Right) {
        auto* Row = new QHBoxLayout;
        Row->setSpacing(40);
        for (auto* Side : {Left, Right}) {
            // 글 길이와 상관없이 두 열의 너비를 같게 나눈다.
            auto* Half = new QWidget;
            Side->setContentsMargins(0, 0, 0, 0);
            Half->setLayout(Side);
            Half->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            Half->setMinimumWidth(320);
            Row->addWidget(Half, 1);
        }
        Common->addLayout(Row);
    };
    menu_ = Choice("hc.settings.workspace.menu", {{tr("단추 하나"), "button"}, {tr("모두 펼치기"), "expanded"}});
    startup_ = Choice("hc.settings.workspace.startup", {{tr("마지막에 쓰던 것"), "last"}});
    Pair(Line(tr("메뉴 줄 표시"), {menu_}), Line(tr("프로그램을 켤 때"), {startup_}));
    pictures_ = new fm::ui::Switch;
    pictures_->setObjectName("hc.settings.workspace.pictures");
    connect(pictures_, &QCheckBox::toggled, this, [this] { if (!filling_) emit edited(); });
    lastTab_ = Choice("hc.settings.workspace.lastTab", {{tr("셋 이상이면 닫기"), "closeWhenThree"}, {tr("새 탭 열기"), "newTab"}});
    Pair(Line(tr("전환 화면에 그림 표시"), {pictures_}), Line(tr("마지막 탭이 나간 패널"), {lastTab_}));
    sleep_ = Choice("hc.settings.workspace.sleep", {{tr("10분 뒤"), 10}, {tr("30분 뒤"), 30}, {tr("1시간 뒤"), 60}, {tr("2시간 뒤"), 120}, {tr("쉬게 하지 않음"), 0}});
    // 설명은 그 줄에 4 px 로 붙는다.
    const auto Explained = [Common](QLayout* Row, const QString& Text) {
        auto* Label = new TextLabel(Text, 12, Ink::Faint);
        Label->setWordWrap(true);
        Label->setMinimumHeight(16);
        auto* Box = new QVBoxLayout;
        Box->setSpacing(4);
        Box->addLayout(Row);
        Box->addWidget(Label);
        Common->addLayout(Box);
        return Label;
    };
    Explained(Line(tr("쓰지 않는 워크스페이스 쉬게 하기"), {sleep_}), tr("폴더 목록의 메모리와 변경 감시를 풀고, 다시 열 때 새로 읽습니다. 터미널과 파일 작업, 소리는 계속합니다."));
    drafts_ = Choice("hc.settings.workspace.drafts", {{tr("보관하지 않음"), 0}, {tr("7일"), 7}, {tr("30일"), 30}, {tr("90일"), 90}, {tr("계속 보관"), -1}});
    clearDrafts_ = Push(tr("모두 지우기(&V)…"), "hc.settings.workspace.clearDrafts");
    draftsHint_ = Explained(Line(tr("저장하지 않은 값 보관"), {clearDrafts_, drafts_}), {});
    Root->addWidget(CommonCard);
    Root->addStretch(1);

    // 설정 찾기에서 다른 말로도 나오게 한다.
    list_->setProperty("hc.settings.aliases", QStringList{"workspace", tr("작업 공간"), tr("가상 데스크톱")});
    layout_->setProperty("hc.settings.aliases", QStringList{"layout", "split", tr("패널 나누기"), tr("패널 추가")});
    menu_->setProperty("hc.settings.aliases", QStringList{"menu bar", tr("워크스페이스 단추")});
    sleep_->setProperty("hc.settings.aliases", QStringList{"sleep", tr("메모리 절약"), tr("잠자기")});
    drafts_->setProperty("hc.settings.aliases", QStringList{"draft", tr("초안"), tr("편집 중이던 값")});

    // ---- 연결
    connect(list_, &QListWidget::currentRowChanged, this, [this] { if (!filling_) { chosen_.clear(); showItem(); } });
    connect(list_->model(), &QAbstractItemModel::rowsMoved, this, [this] {
        if (filling_) return;
        QList<WorkspaceSetup> Next;
        for (int Row = 0; Row < list_->count(); ++Row) {
            const auto Id = list_->item(Row)->data(IdRole).toString();
            for (const auto& Item : items_) if (Item.id_ == Id) { Next.append(Item); break; }
            list_->item(Row)->setData(NumberRole, Row < 9 ? Row + 1 : 0);
        }
        items_ = Next;
        fillStartup();
        touch();
    });
    connect(AddButton, &QPushButton::clicked, this, &CWorkspaceSettingsPage::addWorkspace);
    connect(Copy, &QPushButton::clicked, this, &CWorkspaceSettingsPage::Duplicate);
    connect(remove_, &QPushButton::clicked, this, &CWorkspaceSettingsPage::Remove);
    connect(name_, &QLineEdit::textEdited, this, [this](const QString& Text) {
        auto* Item = item();
        // 비운 채로는 저장하지 않는다. 칸을 떠나면 앞의 이름으로 돌아온다.
        if (!Item || Text.trimmed().isEmpty()) return;
        Item->name_ = Text.trimmed();
        itemCard_->setTitle(Item->name_);
        list_->currentItem()->setText(Item->name_);
        fillStartup();
        touch();
    });
    connect(name_, &QLineEdit::editingFinished, this, [this] { if (auto* Item = item()) name_->setText(Item->name_); });
    connect(icon_, &CIconButton::iconPicked, this, [this](const QString& Name) {
        auto* Item = item();
        if (!Item) return;
        Item->icon_ = Name;
        list_->currentItem()->setData(IconRole, Name);
        touch();
    });
    connect(layout_, &QPushButton::clicked, this, [this] {
        auto* Menu = new fm::ui::Menu(this);
        Menu->setObjectName("hc.settings.workspace.layoutMenu");
        Menu->setAttribute(Qt::WA_DeleteOnClose);
        const auto Now = item() ? item()->layout_.Matches() : std::nullopt;
        for (const auto Kind : Presets) {
            QStringList Ids;
            for (int At = 0; At < PanelLayout::PresetCount(Kind); ++At) Ids.append(QString::number(At));
            auto* Item = Menu->addAction(LayoutIcon(PanelLayout::Make(Kind, Ids), {}, Menu), PresetTitle(Kind));
            Item->setData(int(Kind));
            connect(Item, &QAction::triggered, this, [this, Kind] { SetPreset(Kind); });
            if (Now == Kind) Menu->setActiveAction(Item);
        }
        connect(Menu, &QMenu::aboutToHide, layout_, [this] { layout_->SetOpen(false); });
        layout_->SetOpen(true);
        Menu->popup(layout_->mapToGlobal(QPoint(0, layout_->height() + 4)));
    });
    connect(right_, &QPushButton::clicked, this, [this] { Split(hc::workspace::Edge::Right); });
    connect(down_, &QPushButton::clicked, this, [this] { Split(hc::workspace::Edge::Bottom); });
    connect(picture_, &WorkspacePicture::panelClicked, this, [this](const QString& Id) {
        for (int Row = 0; Row < panels_->count(); ++Row) if (panels_->item(Row)->data(IdRole).toString() == Id) panels_->setCurrentRow(Row);
    });
    connect(panels_, &QListWidget::currentRowChanged, this, [this](int Row) {
        if (filling_ || Row < 0) return;
        chosen_ = panels_->item(Row)->data(IdRole).toString();
        showPanels();
    });
    connect(panels_, &QListWidget::itemChanged, this, [this](QListWidgetItem* Line) {
        auto* Item = item();
        if (filling_ || !Item) return;
        for (auto& Panel : Item->panels_) {
            if (Panel.id_ != Line->data(IdRole).toString()) continue;
            const auto Name = Line->data(Qt::EditRole).toString().trimmed();
            if (Name == Panel.name_) return;
            Panel.name_ = Name;
            // 편집 칸이 닫히는 중이다. 목록은 다음 차례에 다시 채운다.
            QTimer::singleShot(0, this, [this] { showPanels(); });
            touch();
            return;
        }
    });
    connect(renamePanel_, &QPushButton::clicked, this, [this] { panels_->setFocus(); panels_->editItem(panels_->currentItem()); });
    connect(closePanel_, &QPushButton::clicked, this, &CWorkspaceSettingsPage::ClosePanel);
    connect(target_, &QCheckBox::toggled, this, [this](bool On) {
        auto* Item = item();
        if (filling_ || !Item) return;
        if (On) Item->target_ = chosen_;
        else if (Item->target_ == chosen_) Item->target_.clear();
        touch();
    });
    connect(open_, &QComboBox::currentIndexChanged, this, [this] {
        if (auto* Item = item(); Item && !filling_) { Item->fixed_ = open_->currentData().toBool(); touch(); }
    });
    connect(clearDrafts_, &QPushButton::clicked, this, &CWorkspaceSettingsPage::draftsClearRequested);
    SetDraftCount(0);
    Load({});
    showItem();
}

// ---------------------------------------------------------------- 공통

bool CWorkspaceSettingsPage::eventFilter(QObject* Watched, QEvent* Event)
{
    if (Watched == parentWidget() && (Event->type() == QEvent::Resize || Event->type() == QEvent::Show)) {
        const int Available = parentWidget()->width();
        if (!wideWidth_) {
            ensurePolished();
            wideWidth_ = ListWidth + Edge + itemCard_->minimumSizeHint().width();
            const auto Insets = [](const QWidget* Card) {
                const auto Margins = Card->contentsMargins() + Card->layout()->contentsMargins();
                return Margins.left() + Margins.right();
            };
            listMinimum_ = listButtons_->minimumSize().width() + Insets(listCard_);
            fixedWidth_ = middleRow_->minimumSize().width() - picture_->width() + Edge + Insets(itemCard_);
        }
        const bool Narrow = Available < wideWidth_;
        for (auto* Button : {right_, down_}) {
            Button->setText(Narrow ? QString() : Button->accessibleName());
            Button->setMaximumWidth(Narrow ? RowTall : QWIDGETSIZE_MAX);
            if (Button->isEnabled()) Button->setToolTip(Narrow ? Button->accessibleName() : QString());
        }
        const int List = Narrow ? qMin(ListWidth, listMinimum_) : ListWidth;
        listButtons_->setSpacing(Narrow && listMinimum_ > ListWidth ? 2 : RowGap);
        listCard_->setFixedWidth(List);
        // 긴 번역이 그림과 목록을 줄인 뒤에도 남을 때만 짧은 문구와 배치 이름을 쓴다.
        const int Editor = Available - List - Edge - 2 * Edge - itemCard_->contentsMargins().left() - itemCard_->contentsMargins().right();
        const int Fields = Editor - LabelWidth - Edge;
        layout_->setMaximumWidth(Narrow ? qMax(140, Fields - 2 * (RowTall + RowGap)) : QWIDGETSIZE_MAX);
        const auto Target = tr("언제나 복사 · 이동의 대상으로(&T)");
        target_->setText(Narrow && target_->fontMetrics().horizontalAdvance(Target) + 32 > Fields
                             ? tr("복사 · 이동 대상으로(&T)") : Target);
        picture_->setFixedWidth(Narrow ? qBound(64, Available - List - fixedWidth_, 260) : 260);
    }
    return QWidget::eventFilter(Watched, Event);
}

void CWorkspaceSettingsPage::Load(const QJsonObject& General)
{
    const auto Was = std::exchange(filling_, true);
    const auto Saved = General.value("workspaces").toObject();
    writable_ = Saved.value("version").toInt(1) == 1;
    const auto Values = hc::workspace::ReadSettings(General);
    windows_->Load(Values);
    windows_->setEnabled(writable_);
    startupId_ = Values.startup_;
    menu_->setCurrentIndex(menu_->findData(Values.menu_));
    pictures_->setChecked(Values.pictures_);
    lastTab_->setCurrentIndex(lastTab_->findData(Values.lastTab_));
    sleep_->setCurrentIndex(sleep_->findData(Values.sleepMinutes_));
    drafts_->setCurrentIndex(drafts_->findData(Values.draftDays_));
    startup_->setCurrentIndex(-1);
    fillStartup();
    common_->setEnabled(writable_);
    common_->setToolTip(writable_ ? QString() : tr("다른 버전의 워크스페이스 설정을 보존합니다."));
    filling_ = Was;
}

void CWorkspaceSettingsPage::Store(QJsonObject& General) const
{
    if (!writable_) return;
    hc::workspace::Settings Values;
    windows_->Store(Values);
    Values.menu_ = menu_->currentData().toString();
    Values.pictures_ = pictures_->isChecked();
    Values.startup_ = startup_->currentData().toString();
    Values.lastTab_ = lastTab_->currentData().toString();
    Values.sleepMinutes_ = sleep_->currentData().toInt();
    Values.draftDays_ = drafts_->currentData().toInt();
    hc::workspace::WriteSettings(General, Values);
}

void CWorkspaceSettingsPage::SetDraftCount(int Count)
{
    draftCount_ = Count;
    auto Text = tr("HC를 끌 때 고치던 레지스트리 · 환경 변수 · 태그 값을 이 Windows 계정으로 암호화해 두었다가 다시 엽니다. 마지막으로 고치거나 연 때부터 셉니다.");
    if (Count > 0) Text += ' ' + tr("지금 %1개.").arg(Count);
    draftsHint_->setText(Text);
    clearDrafts_->setEnabled(Count > 0);
}

void CWorkspaceSettingsPage::fillStartup()
{
    const auto Was = std::exchange(filling_, true);
    if (startup_->currentIndex() >= 0) startupId_ = startup_->currentData().toString();
    startup_->clear();
    startup_->addItem(tr("마지막에 쓰던 것"), QStringLiteral("last"));
    for (const auto& Item : items_) startup_->addItem(WorkspaceIcon(Item.icon_, startup_), Item.name_, Item.id_);
    const int At = startup_->findData(startupId_);
    // 목록을 아직 받지 못했거나 지운 워크스페이스면 처음 값으로 보인다.
    startup_->setCurrentIndex(qMax(0, At));
    if (At < 0 && items_.isEmpty()) startup_->setCurrentIndex(-1);
    filling_ = Was;
}

// ---------------------------------------------------------------- 목록

WorkspaceSetup* CWorkspaceSettingsPage::item()
{
    const int Row = list_->currentRow();
    return Row >= 0 && Row < items_.size() ? &items_[Row] : nullptr;
}

PanelSetup* CWorkspaceSettingsPage::panel()
{
    if (auto* Item = item())
        for (auto& Panel : Item->panels_) if (Panel.id_ == chosen_) return &Panel;
    return nullptr;
}

QString CWorkspaceSettingsPage::panelTitle(const WorkspaceSetup& Item, const PanelSetup& Panel) const
{
    return Panel.name_.isEmpty() ? Item.layout_.PlaceName(Panel.id_) : Panel.name_;
}

void CWorkspaceSettingsPage::touch()
{
    changed_ = true;
    emit edited();
}

void CWorkspaceSettingsPage::SetWorkspaces(const QList<WorkspaceSetup>& Items, const QString& Select)
{
    items_ = Items;
    approved_.clear();
    changed_ = false;
    int At = 0;
    for (int Row = 0; Row < items_.size(); ++Row) if (items_[Row].id_ == Select) At = Row;
    fillList(At);
    fillStartup();
}

void CWorkspaceSettingsPage::fillList(int Select)
{
    const auto Was = std::exchange(filling_, true);
    list_->clear();
    for (int Row = 0; Row < items_.size(); ++Row) {
        auto* Line = new QListWidgetItem(items_[Row].name_, list_);
        Line->setData(IdRole, items_[Row].id_);
        Line->setData(IconRole, items_[Row].icon_);
        Line->setData(NumberRole, Row < 9 ? Row + 1 : 0);
    }
    list_->setCurrentRow(qBound(0, Select, int(items_.size()) - 1));
    listCard_->setTitle(tr("목록 %1개").arg(items_.size()));
    listBox_->setFixedHeight(LineHeight(list_->font()) * qBound(1, int(items_.size()), ListRows) + 2);
    remove_->setEnabled(items_.size() > 1);
    remove_->setToolTip(items_.size() > 1 ? QString() : tr("마지막 하나는 삭제할 수 없습니다."));
    filling_ = Was;
    chosen_.clear();
    showItem();
}

void CWorkspaceSettingsPage::showItem()
{
    const auto* Item = item();
    itemCard_->setEnabled(Item);
    if (!Item) return;
    const auto Was = std::exchange(filling_, true);
    itemCard_->setTitle(Item->name_);
    name_->setText(Item->name_);
    icon_->SetIcon(Item->icon_);
    open_->setCurrentIndex(open_->findData(Item->fixed_));
    filling_ = Was;
    showPanels();
}

void CWorkspaceSettingsPage::showPanels()
{
    auto* Item = item();
    if (!Item) return;
    const auto Was = std::exchange(filling_, true);
    const auto Order = Item->layout_.Ids();
    if (!Order.contains(chosen_)) chosen_ = Order.value(0);
    // 목록과 그림을 배치의 순서(왼쪽 · 위부터)로 둔다.
    std::stable_sort(Item->panels_.begin(), Item->panels_.end(), [&](const PanelSetup& A, const PanelSetup& B) { return Order.indexOf(A.id_) < Order.indexOf(B.id_); });
    const auto Kind = Item->layout_.Matches();
    layout_->Show(Item->layout_, Kind ? PresetTitle(*Kind) : tr("직접 나눔"));
    const bool Room = Order.size() < PanelLayout::MaxPanels;
    for (auto* Button : {right_, down_}) {
        Button->setEnabled(Room);
        Button->setToolTip(Room ? (Button->text().isEmpty() ? Button->accessibleName() : QString()) : tr("패널은 여섯 개까지 둘 수 있습니다."));
    }
    const auto Areas = PanelAreas(Item->layout_);
    QList<PictureBox> Boxes;
    panels_->clear();
    for (const auto& Panel : Item->panels_) {
        const auto Title = panelTitle(*Item, Panel);
        Boxes.append({Panel.id_, Areas.value(Panel.id_), {Title}, Panel.id_ == chosen_ ? PictureBox::Look::Chosen : PictureBox::Look::Plain});
        auto* Line = new PanelItem(panels_);
        Line->setData(IdRole, Panel.id_);
        Line->setData(TabsRole, Panel.tabs_);
        Line->setData(LayoutRole, QVariant::fromValue(LayoutIcon(Item->layout_, Panel.id_, panels_)));
        Line->setData(Qt::ToolTipRole, Item->layout_.PlaceName(Panel.id_));
        Line->setData(Qt::EditRole, Panel.name_);
        Line->setData(Qt::AccessibleTextRole, tr("%1, 탭 %2").arg(Title).arg(Panel.tabs_));
        Line->setFlags(Line->flags() | Qt::ItemIsEditable);
        if (Panel.id_ == chosen_) panels_->setCurrentItem(Line);
    }
    picture_->SetBoxes(Boxes);
    panelBox_->setFixedHeight(LineHeight(panels_->font()) * int(Order.size()) + 2);
    closePanel_->setEnabled(Order.size() > 1);
    closePanel_->setToolTip(Order.size() > 1 ? QString() : tr("마지막 하나는 닫을 수 없습니다."));
    const auto* Chosen = panel();
    targetLabel_->setText(Chosen ? panelTitle(*Item, *Chosen) : QString());
    target_->setEnabled(Order.size() > 1);
    target_->setChecked(Chosen && Order.size() > 1 && Item->target_ == Chosen->id_);
    target_->setAccessibleName(Chosen ? tr("%1: 언제나 복사 · 이동의 대상으로").arg(panelTitle(*Item, *Chosen)) : QString());
    filling_ = Was;
}

void CWorkspaceSettingsPage::Apply()
{
    if (!std::exchange(changed_, false)) return;
    emit workspacesApplied(items_, std::exchange(approved_, {}));
}

bool CWorkspaceSettingsPage::confirmLoss(const WorkspaceSetup& Item, const QStringList& Panels, const QString& Title)
{
    if (!loss_ || Item.isNew_) return true;
    const auto Lost = loss_(Item.id_, Panels, Title);
    if (Lost) approved_ += *Lost;
    return Lost.has_value();
}

QString CWorkspaceSettingsPage::freeName(const QString& Wanted) const
{
    const auto Taken = [this](const QString& Name) { return std::any_of(items_.cbegin(), items_.cend(), [&](const WorkspaceSetup& Item) { return Item.name_.compare(Name, Qt::CaseInsensitive) == 0; }); };
    const auto Base = Wanted.left(NameLimit - 4);
    auto Result = Base;
    for (int Number = 2; Taken(Result); ++Number) Result = QStringLiteral("%1 %2").arg(Base).arg(Number);
    return Result;
}

void CWorkspaceSettingsPage::addWorkspace()
{
    auto Options = create_;
    Options.usedNames_.clear();
    for (const auto& Item : items_) Options.usedNames_.append(Item.name_);
    Options.nextNumber_ = items_.size() < 9 ? int(items_.size()) + 1 : 0;
    Options.current_.reset();
    // '지금 것 복제'는 이 화면에서 고른 것을 가리킨다.
    if (const auto* Item = item()) {
        Entry Now;
        Now.id_ = Item->id_;
        Now.name_ = Item->name_;
        Now.icon_ = Item->icon_;
        for (const auto& Panel : Item->panels_) {
            PanelEntry Copy;
            Copy.id_ = Panel.id_;
            Copy.tabs_.resize(Panel.tabs_);
            Now.panels_.append(Copy);
        }
        Options.current_ = Now;
    }
    CWorkspaceCreateDialog Dialog(Options, window());
    if (Dialog.exec() == QDialog::Accepted) Add(Dialog.Result());
}

void CWorkspaceSettingsPage::Add(const CreateRequest& Request)
{
    if (Request.kind_ == Template::Duplicate) {
        for (int Row = 0; Row < items_.size(); ++Row) if (items_[Row].id_ == Request.source_) list_->setCurrentRow(Row);
        Duplicate();
        if (auto* Item = item()) {
            Item->name_ = Request.name_;
            Item->icon_ = Request.icon_;
            fillList(list_->currentRow());
            fillStartup();
        }
        return;
    }
    // 틀의 배치와 탭 수. 패널과 탭은 적용할 때 받는 쪽이 만든다.
    const auto Kind = Request.kind_ == Template::Files || Request.kind_ == Template::Books ? Preset::SideBySide : Request.kind_ == Template::Terminal ? Preset::OneAndTwo
        : Request.kind_ == Template::Document ? Preset::NarrowWide : Preset::One;
    WorkspaceSetup Item;
    Item.id_ = NewId();
    Item.name_ = Request.name_;
    Item.icon_ = Request.icon_;
    Item.isNew_ = true;
    Item.create_ = Request;
    QStringList Ids;
    for (int At = 0; At < PanelLayout::PresetCount(Kind); ++At) {
        Ids.append(NewId());
        Item.panels_.append({Ids.last(), {}, Request.withFiles_ && (Request.kind_ != Template::Books || At == 0) ? 2 : 1, true});
    }
    Item.layout_ = PanelLayout::Make(Kind, Ids);
    if (Request.kind_ == Template::Books) SizeBookPanels(Item.layout_);
    Item.made_ = Ids;
    items_.append(Item);
    fillList(int(items_.size()) - 1);
    fillStartup();
    touch();
}

void CWorkspaceSettingsPage::Duplicate()
{
    const auto* From = item();
    if (!From) return;
    auto Copy = *From;
    Copy.id_ = NewId();
    Copy.name_ = freeName(From->name_);
    Copy.isNew_ = true;
    // 아직 적용하지 않은 것을 복제하면 그것의 바탕을 물려받는다.
    if (!From->isNew_) { Copy.source_ = From->id_; Copy.create_.reset(); }
    Copy.closed_.clear();
    items_.insert(list_->currentRow() + 1, Copy);
    fillList(list_->currentRow() + 1);
    fillStartup();
    touch();
}

bool CWorkspaceSettingsPage::Remove()
{
    auto* Item = item();
    if (!Item || items_.size() < 2) return false;
    if (!confirmLoss(*Item, {}, Item->name_)) return false;
    const int Row = list_->currentRow();
    items_.removeAt(Row);
    fillList(qMin(Row, int(items_.size()) - 1));
    fillStartup();
    touch();
    return true;
}

// ---------------------------------------------------------------- 배치

// 패널을 목록에서 빼고 탭이 갈 곳을 적는다. 배치는 부르는 쪽이 바꾼다.
void CWorkspaceSettingsPage::drop(WorkspaceSetup& Item, const QString& Id, const QString& Into)
{
    int Tabs = 0;
    bool IsNew = false;
    Item.panels_.removeIf([&](const PanelSetup& Panel) {
        if (Panel.id_ != Id) return false;
        Tabs = Panel.tabs_;
        IsNew = Panel.isNew_;
        return true;
    });
    if (Item.target_ == Id) Item.target_.clear();
    // 새 패널의 홈 탭은 버린다. 다른 패널에서 옮겨 온 탭만 따라간다.
    if (IsNew) --Tabs;
    for (auto& Before : Item.closed_) if (IsNew && Before.into_ == Id) Before.into_ = Into;
    if (!IsNew) Item.closed_.append({Id, Into});
    for (auto& Panel : Item.panels_) if (Panel.id_ == Into) Panel.tabs_ += Tabs;
}

// 한 패널에 모인 탭이 한도를 넘으면 바꾸지 않는다.
bool CWorkspaceSettingsPage::fits(int Tabs)
{
    if (Tabs <= MaxTabs) return true;
    if (notice_) notice_(tr("한 패널에 탭이 %1개가 되어 바꾸지 않았습니다. %2개까지 열 수 있으니 탭을 먼저 닫아 주세요.").arg(Tabs).arg(MaxTabs));
    return false;
}

void CWorkspaceSettingsPage::SetPreset(Preset Kind)
{
    auto* Item = item();
    if (!Item || Item->layout_.Matches() == Kind) return;
    auto Ids = Item->layout_.Ids();
    const int Count = PanelLayout::PresetCount(Kind);
    while (Ids.size() < Count) {
        Ids.append(NewId());
        Item->panels_.append({Ids.last(), {}, 1, true});
    }
    // 줄어들면 뒤의 패널을 닫고 탭은 마지막으로 남는 패널에 모은다. 새 패널의 홈 탭은 따라가지 않는다.
    int Tabs = 0;
    for (const auto& Panel : Item->panels_)
        if (const int At = int(Ids.indexOf(Panel.id_)); At >= Count - 1) Tabs += Panel.tabs_ - (Panel.isNew_ && At >= Count);
    if (Ids.size() > Count && !fits(Tabs)) { showPanels(); return; }
    while (Ids.size() > Count) drop(*Item, Ids.takeLast(), Ids.value(Count - 1));
    Item->layout_ = PanelLayout::Make(Kind, Ids);
    showPanels();
    touch();
}

bool CWorkspaceSettingsPage::Split(hc::workspace::Edge Where)
{
    auto* Item = item();
    const auto Id = NewId();
    if (!Item || !Item->layout_.Split(chosen_, Where, Id)) return false;
    Item->panels_.append({Id, {}, 1, true});
    chosen_ = Id;
    showPanels();
    touch();
    return true;
}

bool CWorkspaceSettingsPage::ClosePanel()
{
    auto* Item = item();
    const auto* Panel = panel();
    if (!Item || !Panel || Item->layout_.Count() < 2) return false;
    const auto Going = *Panel;
    auto Into = Item->layout_.LongestBorder(Going.id_, QRect(0, 0, 1920, 1000));
    if (ask_ && Going.tabs_ > 1) {
        QString Title;
        for (const auto& Other : Item->panels_) if (Other.id_ == Into) Title = panelTitle(*Item, Other);
        const auto Answer = ask_(Item->name_, panelTitle(*Item, Going), Going.tabs_, Title);
        if (Answer == CloseAnswer::Cancel) return false;
        if (Answer == CloseAnswer::Close) {
            Into.clear();
            // 이 패널로 옮기기로 한 탭도 함께 닫힌다.
            QStringList Lost;
            if (!Going.isNew_) Lost.append(Going.id_);
            for (const auto& Before : Item->closed_ | std::views::reverse) if (Before.into_ == Going.id_ || Lost.contains(Before.into_)) Lost.append(Before.id_);
            if (!Lost.isEmpty() && !confirmLoss(*Item, Lost, panelTitle(*Item, Going))) return false;
        }
    }
    for (const auto& Other : Item->panels_) if (Other.id_ == Into && !fits(Other.tabs_ + Going.tabs_ - Going.isNew_)) return false;
    if (!Item->layout_.Remove(Going.id_)) return false;
    drop(*Item, Going.id_, Into);
    chosen_ = Into;
    showPanels();
    touch();
    return true;
}
}
