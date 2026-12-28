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
#include <QScrollArea>
#include <QSet>
#include <QStyle>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceConfirm, "hc.workspace.confirm")

namespace hc::ui::workspace {
namespace {
constexpr int DialogWidth = 658, RowTall = 56, RowsShown = 6, BodyGap = 16;

QString Quoted(const QString& Name) { return QStringLiteral("‘%1’").arg(Name); }

// 그림, 두 줄 글, 오른쪽 단추.
QWidget* ItemRow(const RunningItem& Item, QWidget* Action)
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
    Detail->SetElide(Qt::ElideRight);
    Detail->setMinimumHeight(16);
    Text->addStretch(1);
    Text->addWidget(Title);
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

CQuitDialog::CQuitDialog(const QList<RunningItem>& Items, QWidget* Parent) : QDialog(Parent)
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
    Body->addWidget(Note((Has.document_ ? tr("배치와 탭은 다음에 그대로 열립니다. 보관할 수 없는 내용은 사라지므로 남기려면 ‘보기’로 가서 저장하세요. %1")
        : tr("배치와 탭, 저장하지 않은 내용은 다음에 그대로 열립니다. %1")).arg(Stops).trimmed()));
    auto* Footer = FrameDialog(this, Mark::Warn, Works ? tr("끝나지 않은 일이 있습니다") : tr("저장하지 않은 내용이 있습니다"), tr("워크스페이스 %1곳").arg(Places.size()));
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
    text_ = new TextLabel({}, 12, Ink::Muted);
    text_->SetElide(Qt::ElideRight);
    undo_ = new SmallButton(tr("되돌리기"));
    undo_->setObjectName("hc.workspace.undo.button");
    undo_->setFocusPolicy(Qt::TabFocus);
    undo_->installEventFilter(this);
    // 단추는 글 바로 뒤에 붙는다. 자리가 모자라면 글을 줄인다.
    Line->addWidget(text_);
    Line->addWidget(undo_);
    Line->addStretch(1);
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &CUndoLine::Finish);
    connect(undo_, &QPushButton::clicked, this, [this] {
        timer_.stop();
        const auto Token = std::exchange(token_, {});
        hide();
        if (!Token.isEmpty()) emit undoRequested(Token);
    });
    hide();
}

void CUndoLine::Show(const QString& Token, const QString& Text, int Milliseconds)
{
    Finish();
    token_ = Token;
    left_ = Milliseconds;
    text_->setText(Text);
    undo_->setAccessibleName(tr("되돌리기: %1").arg(Text));
    show();
    timer_.start(Milliseconds);
}

void CUndoLine::Finish()
{
    timer_.stop();
    const auto Token = std::exchange(token_, {});
    hide();
    if (!Token.isEmpty()) emit expired(Token);
}

void CUndoLine::hold(bool On)
{
    if (token_.isEmpty()) return;
    if (On) {
        if (!timer_.isActive()) return;
        left_ = qMax(1000, timer_.remainingTime());
        timer_.stop();
    } else if (!timer_.isActive() && !underMouse() && !undo_->hasFocus()) timer_.start(left_);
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
