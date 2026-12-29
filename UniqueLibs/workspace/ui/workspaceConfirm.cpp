#include "stdafx.h"
#include "workspaceConfirm.hpp"

/// 모듈

/// UIs
#include "workspaceMarks.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHBoxLayout>
#include <QLoggingCategory>
#include <QPainter>
#include <QScrollArea>
#include <QSet>
#include <QStyle>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceConfirm, "hc.workspace.confirm")

namespace hc::ui::workspace {
namespace confirm {
constexpr int DialogWidth = 660, RowTall = 56, RowsShown = 6, BodyGap = 16;

QString Quoted(const QString& Name) { return QStringLiteral("‘%1’").arg(Name); }

// 그림, 두 줄 글, 오른쪽 단추.
QWidget* ItemRow(const RunningItem& Item, QWidget* Action, TextLabel** DetailOut)
{
    auto* Row = new QWidget;
    auto* Line = new QHBoxLayout(Row);
    Line->setContentsMargins(16, 0, 16, 0);
    Line->setSpacing(8);
    Line->addWidget(new MarkLabel(MarkOf(Item.icon_), Ink::Text));
    auto* Text = new QVBoxLayout;
    Text->setSpacing(0);
    auto* Title = new TextLabel(Item.title_);
    Title->SetElide(Qt::ElideRight);
    Title->setMinimumHeight(20);
    auto* Detail = new TextLabel(Item.detail_, 12, Ink::Muted);
    if (DetailOut) *DetailOut = Detail;
    Detail->SetElide(Qt::ElideRight);
    Detail->setMinimumHeight(16);
    Text->addStretch(1);
    if (Item.otherWindow_) {
        class OtherLabel final : public QWidget {
        public:
            QSize sizeHint() const override { return OtherSize(font(), false).toSize(); }
            void paintEvent(QPaintEvent*) override
            {
                QPainter Painter(this);
                PaintOther(&Painter, rect(), false, this, false);
            }
        };
        auto* Heading = new QHBoxLayout;
        Heading->setSpacing(12);
        Heading->addWidget(Title);
        auto* Other = new OtherLabel;
        Other->setAccessibleName(OtherText());
        Other->setFixedSize(Other->sizeHint());
        Heading->addWidget(Other);
        Heading->addStretch();
        Text->addLayout(Heading);
    } else Text->addWidget(Title);
    Text->addWidget(Detail);
    Text->addStretch(1);
    Line->addLayout(Text, 1);
    if (Action) Line->addWidget(Action);
    Row->setFixedHeight(qMax(RowTall, Title->sizeHint().height() + Detail->sizeHint().height() + 16));
    return Row;
}

// 여섯 줄까지는 그대로, 더 많으면 그 안에서 스크롤한다.
QWidget* Rows(const QList<QWidget*>& Items)
{
    auto* Box = new ListBox;
    int Tall = 0;
    if (Items.size() <= RowsShown) {
        for (auto* Row : Items) Box->layout()->addWidget(Row);
        return Box;
    }
    auto* Scroll = new QScrollArea;
    auto* Inside = new QWidget;
    auto* Lines = new QVBoxLayout(Inside);
    Lines->setContentsMargins(0, 0, 0, 0);
    Lines->setSpacing(0);
    for (auto* Row : Items) { Lines->addWidget(Row); Tall = Row->height(); }
    Scroll->setWidget(Inside);
    Scroll->setWidgetResizable(true);
    Scroll->setFrameShape(QFrame::NoFrame);
    Scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    Scroll->viewport()->setAutoFillBackground(false);
    Inside->setAutoFillBackground(false);
    Scroll->setFixedHeight(Tall * RowsShown + Tall / 2);
    Box->layout()->addWidget(Scroll);
    return Box;
}

TextLabel* Note(const QString& Text)
{
    auto* Result = new TextLabel(Text, 15, Ink::Muted);
    Result->setWordWrap(true);
    Result->setMinimumHeight(20);
    return Result;
}

void Finish(QDialog* Dialog)
{
    // 줄이 바뀌는 글이 있어 너비를 정한 뒤의 높이를 배치에 묻는다.
    Dialog->ensurePolished();
    auto* Layout = Dialog->layout();
    Layout->activate();
    Dialog->setFixedSize(DialogWidth, Layout->hasHeightForWidth() ? Layout->totalHeightForWidth(DialogWidth) : Layout->totalSizeHint().height());
}

struct Kinds { bool shell_ = false, copy_ = false, other_ = false, document_ = false; };
Kinds KindsOf(const QList<RunningItem>& Items)
{
    Kinds Result;
    for (const auto& Item : Items) {
        if (Item.kind_ == RunningItem::Kind::Shell) Result.shell_ = true;
        else if (Item.kind_ == RunningItem::Kind::Copy) Result.copy_ = true;
        else if (Item.kind_ == RunningItem::Kind::Document) Result.document_ = true;
        else Result.other_ = true;
    }
    return Result;
}
}

using namespace confirm;

CWorkspaceDeleteDialog::CWorkspaceDeleteDialog(const Entry& Value, const QList<RunningItem>& Running, QWidget* Parent) : QDialog(Parent)
{
    setObjectName("hc.workspace.delete");
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(BodyGap);
    QList<QWidget*> Items;
    for (const auto& Item : Running) Items.append(ItemRow(Item, nullptr));
    if (!Items.isEmpty()) Body->addWidget(Rows(Items));
    Body->addWidget(Note(tr("폴더 탭은 ‘닫은 탭 다시 열기’로 되살릴 수 있습니다. 파일은 지우지 않습니다.")));
    auto* Footer = FrameDialog(this, Mark::Warn, tr("%1 삭제할까요?").arg(Quoted(Value.name_) + hc::ui::ObjectParticle(Value.name_)),
        tr("패널 %1 · 탭 %2").arg(Value.panels_.size()).arg(Value.TabCount()));
    const auto Has = KindsOf(Running);
    auto* Cancel = new QPushButton(tr("취소(&C)"));
    auto* Delete = new QPushButton(Running.isEmpty() ? tr("삭제(&D)") : Has.document_ && !Has.shell_ && !Has.copy_ && !Has.other_ ? tr("저장하지 않고 삭제(&D)")
        : Has.document_ || Has.other_ || (Has.shell_ && Has.copy_) ? tr("중단하고 삭제(&D)")
        : Has.copy_ ? tr("복사를 중단하고 삭제(&D)") : tr("셸을 끝내고 삭제(&D)"));
    Delete->setObjectName("hc.workspace.delete.accept");
    fm::style::setButtonRole(Delete, fm::style::ButtonRole::Danger);
    // 되돌릴 수 없는 쪽이 Enter 로 바로 눌리지 않게 한다.
    Delete->setAutoDefault(false);
    Cancel->setDefault(true);
    Footer->addWidget(Cancel);
    Footer->addWidget(Delete);
    connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(Delete, &QPushButton::clicked, this, &QDialog::accept);
    Finish(this);
    Cancel->setFocus();
}

CQuitDialog::CQuitDialog(const QList<RunningItem>& Items, QWidget* Parent, int Windows) : QDialog(Parent)
{
    setObjectName("hc.quit");
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(BodyGap);
    QList<QWidget*> Lines;
    QSet<QString> Places;
    for (const auto& Item : Items) {
        Places.insert(Item.workspace_);
        const auto Number = Lines.size() + 1;
        // 아홉까지만 Alt+숫자를 준다.
        auto* See = new SmallButton(Number <= 9 ? tr("보기(&%1)").arg(Number) : tr("보기"));
        See->setObjectName(QStringLiteral("hc.quit.show.%1").arg(Number));
        See->setAccessibleName(tr("%1 보기").arg(Item.title_));
        connect(See, &QPushButton::clicked, this, [this, Id = Item.workspace_] {
            reject();
            emit showRequested(Id);
        });
        Lines.append(ItemRow(Item, See));
    }
    Body->addWidget(Rows(Lines));
    const auto Has = KindsOf(Items);
    const bool Works = Has.shell_ || Has.copy_ || Has.other_;
    const auto Stops = !Works ? QString() : Has.other_ ? tr("실행 중인 일은 중단됩니다.") : Has.shell_ && Has.copy_ ? tr("셸과 복사는 중단됩니다.")
        : Has.copy_ ? tr("복사는 중단됩니다.") : tr("셸은 중단됩니다.");
    auto* Message = Note((Has.document_ ? tr("배치와 탭은 다음에 그대로 열립니다. 보관할 수 없는 내용은 사라지므로 남기려면 ‘보기’로 가서 저장하세요. %1")
        : tr("창의 자리와 배치, 탭, 저장하지 않은 내용은 다음에 그대로 열립니다. %1")).arg(Stops).trimmed());
    Message->setContentsMargins(0, 0, 4, 0);
    Body->addWidget(Message);
    auto* Footer = FrameDialog(this, Mark::Warn, Works ? tr("끝나지 않은 일이 있습니다") : tr("저장하지 않은 내용이 있습니다"),
        tr("창 %1개 · 워크스페이스 %2곳").arg(Windows).arg(Places.size()));
    auto* Cancel = new QPushButton(tr("취소(&C)"));
    Cancel->setAutoDefault(false);
    auto* Quit = new QPushButton(Works ? tr("중단하고 끝내기(&O)") : tr("저장하지 않고 끝내기(&O)"));
    Quit->setObjectName("hc.quit.accept");
    fm::style::setButtonRole(Quit, Has.document_ ? fm::style::ButtonRole::Danger : fm::style::ButtonRole::Primary);
    // 고친 내용이 사라지는 쪽은 Enter 로 바로 눌리지 않게 한다.
    auto* First = Has.document_ ? Cancel : Quit;
    Quit->setAutoDefault(!Has.document_);
    First->setDefault(true);
    Footer->addWidget(Cancel);
    Footer->addWidget(Quit);
    connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(Quit, &QPushButton::clicked, this, &QDialog::accept);
    Finish(this);
    First->setFocus();
}

// ---------------------------------------------------------------- 되돌리기

CUndoLine::CUndoLine(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.workspace.undo");
    auto* Line = new QHBoxLayout(this);
    Line->setContentsMargins(0, 0, 0, 0);
    Line->setSpacing(8);
    text_ = new TextLabel;
    text_->SetElide(Qt::ElideRight);
    undo_ = new SmallButton(tr("되돌리기(&Z)"));
    undo_->setObjectName("hc.workspace.undo.button");
    undo_->setFocusPolicy(Qt::TabFocus);
    undo_->installEventFilter(this);
    // 단추는 글 바로 뒤에 붙는다. 자리가 모자라면 글을 줄인다.
    Line->addWidget(text_);
    Line->addWidget(undo_);
    Line->addStretch(1);
    seconds_ = new TextLabel({}, 12, Ink::Muted);
    seconds_->setObjectName("hc.workspace.undo.seconds");
    Line->addWidget(seconds_);
    tick_.setInterval(200);
    connect(&tick_, &QTimer::timeout, this, [this] {
        const int Left = deadline_ && !paused_ ? qMax(0, deadline_->remainingTime()) : left_;
        seconds_->setText(tr("%1초").arg((Left + 999) / 1000));
    });
    connect(undo_, &QPushButton::clicked, this, [this] {
        const auto Token = token_;
        if (!Token.isEmpty()) emit undoRequested(Token);
    });
    hide();
}

CUndoLine::~CUndoLine()
{
    // 창이 먼저 사라져도 앱이 가진 남은 시간은 흘러야 한다.
    if (paused_ && deadline_) deadline_->start(left_);
}

void CUndoLine::Present(const QString& Token, const QString& Text, bool Closed, QTimer* Deadline)
{
    if (Shows(Token)) return;
    Withdraw();
    const auto Label = Closed ? tr("‘%1’ 워크스페이스를 닫았습니다").arg(Text) : Text;
    const int Milliseconds = Deadline->remainingTime();
    layout()->setContentsMargins(Closed ? QMargins(17, 5, 17, 5) : QMargins());
    if (Closed) seconds_->setText(tr("%1초").arg((Milliseconds + 999) / 1000));
    seconds_->setVisible(Closed);
    token_ = Token;
    left_ = Milliseconds;
    deadline_ = Deadline;
    text_->setText(Label);
    undo_->setAccessibleName(tr("되돌리기: %1").arg(Label));
    show();
    if (Closed) tick_.start();
}

void CUndoLine::Withdraw()
{
    if (paused_ && deadline_) deadline_->start(left_);
    paused_ = false;
    deadline_.clear();
    token_.clear();
    tick_.stop();
    hide();
}

void CUndoLine::paintEvent(QPaintEvent*)
{
    if (seconds_->isHidden()) return;
    // 상태 줄의 기본 바탕과 다르므로 안쪽 여백까지 한 번에 칠한다.
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setPen(QPen(Colors[fm::style::Token::Line], 1));
    Painter.setBrush(Colors[fm::style::Token::Foot]);
    Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 7.5, 7.5);
}

void CUndoLine::Finish()
{
    const auto Token = token_;
    Withdraw();
    if (!Token.isEmpty()) emit expired(Token);
}

void CUndoLine::hold(bool On)
{
    if (token_.isEmpty() || !deadline_ || paused_ == On) return;
    if (On) {
        if (!deadline_->isActive()) return;
        left_ = qMax(0, deadline_->remainingTime());
        deadline_->stop();
        paused_ = true;
    } else if (!isVisible() || (!underMouse() && !undo_->hasFocus())) {
        paused_ = false;
        deadline_->start(left_);
    }
}

void CUndoLine::hideEvent(QHideEvent* Event)
{
    QWidget::hideEvent(Event);
    hold(false);
}

void CUndoLine::enterEvent(QEnterEvent* Event)
{
    hold(true);
    QWidget::enterEvent(Event);
}

void CUndoLine::leaveEvent(QEvent* Event)
{
    QWidget::leaveEvent(Event);
    hold(false);
}

bool CUndoLine::eventFilter(QObject* Object, QEvent* Event)
{
    if (Event->type() == QEvent::FocusIn) hold(true);
    if (Event->type() == QEvent::FocusOut) QTimer::singleShot(0, this, [this] { hold(false); });
    return QWidget::eventFilter(Object, Event);
}
}
