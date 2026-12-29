#include "stdafx.h"
#include "workspaceCreateDialog.hpp"

/// 모듈

/// UIs
#include "workspaceMarks.hpp"
#include "workspacePicture.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QPromise>
#include <QScreen>
#include <QThreadPool>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceCreate, "hc.workspace.create")

namespace hc::ui::workspace {
using fm::style::Token;
using Layout = hc::workspace::PanelLayout;

namespace {
constexpr int CardColumns = 3, CardWidth = 274, CardHeight = 182, Gap = 16, LabelWidth = 128, RowHeight = 32, RowGap = 8, NameLimit = 60;

QList<PictureBox> Boxes(Layout::Preset Kind, const QStringList& Names)
{
    QStringList Ids;
    for (int At = 0; At < Layout::PresetCount(Kind); ++At) Ids.append(QString::number(At));
    constexpr int Whole = 10000;
    const auto Placed = Layout::Make(Kind, Ids).Arrange(QRect(0, 0, Whole, Whole), 0, [](const QString&) { return QSize(); });
    QList<PictureBox> Result;
    for (int At = 0; At < Ids.size(); ++At) {
        const auto Area = Placed.panels_.value(Ids[At]);
        Result.append({Ids[At], QRectF(qreal(Area.x()) / Whole, qreal(Area.y()) / Whole, qreal(Area.width()) / Whole, qreal(Area.height()) / Whole), {Names.value(At)}});
    }
    return Result;
}

QString Shown(const QString& Path) { return QDir::toNativeSeparators(Path); }
QString FolderName(const QString& Path)
{
    const auto Clean = QDir::cleanPath(QDir::fromNativeSeparators(Path.trimmed()));
    const auto Name = Clean.section('/', -1);
    return Name.isEmpty() ? Shown(Clean) : Name;
}

// 레이블 열과 칸이 있는 한 줄.
QWidget* Row(TextLabel* Label, std::initializer_list<QWidget*> Fields, QWidget* Buddy)
{
    auto* Line = new QWidget;
    auto* Items = new QHBoxLayout(Line);
    Items->setContentsMargins(0, 0, 0, 0);
    Items->setSpacing(RowGap);
    Label->setFixedWidth(LabelWidth + Gap - RowGap);
    Label->setBuddy(Buddy);
    Items->addWidget(Label);
    for (auto* Field : Fields) Items->addWidget(Field, Field->sizePolicy().horizontalPolicy() == QSizePolicy::Expanding ? 1 : 0);
    Line->setMinimumHeight(RowHeight);
    return Line;
}

QPushButton* SquareButton(const QString& Name, const QString& Tip)
{
    auto* Button = new QPushButton;
    Button->setObjectName(Name);
    Button->setAccessibleName(Tip);
    Button->setToolTip(Tip);
    Button->setAutoDefault(false);
    Button->setFixedSize(RowHeight, RowHeight);
    return Button;
}
}

// 틀 하나. 그림 · 이름 · 배치 · 설명.
class TemplateCard final : public QAbstractButton {
public:
    TemplateCard(Template Kind, Mark Which, const QString& Title, const QString& Detail, const QList<PictureBox>& Picture, QWidget* Parent)
        : QAbstractButton(Parent), kind_(Kind), mark_(Which), detail_(Detail), boxes_(Picture)
    {
        setText(Title);
        setCheckable(true);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setAccessibleName(Title);
        setAccessibleDescription(Detail);
        setFixedHeight(Kind == Template::Duplicate ? 48 : CardHeight + 2);
        setMinimumWidth(CardWidth + 2);
    }
    Template Kind() const { return kind_; }
    // 지금은 만들 수 없는 틀. 흐리게 보이지만 옮겨 가서 까닭을 읽을 수 있다.
    void SetUsable(bool On) { usable_ = On; update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        // 바깥 1 px 는 고른 카드의 굵은 테두리 자리다.
        const auto Card = QRectF(rect()).adjusted(1, 1, -1, -1);
        const bool On = isChecked();
        Painter.setPen(Qt::NoPen);
        Painter.setBrush(Colors[On ? Token::AccentSoft : underMouse() ? Token::Tint : Token::Surface]);
        Painter.drawRoundedRect(Card, 8, 8);
        Painter.setBrush(Qt::NoBrush);
        Painter.setPen(QPen(Colors[On ? Token::Accent : Token::Line], On ? 2 : 1));
        if (On) Painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
        else Painter.drawRoundedRect(Card.adjusted(.5, .5, -.5, -.5), 7.5, 7.5);
        const qreal Left = Card.x() + 17, Width = Card.width() - 34;
        PaintMark(&Painter, mark_, QRectF(Left, Card.y() + 15, 16, 16), InkColor(Ink::Text, this), this);
        const auto Heavy = fm::style::pixelFont(font(), 15, QFont::DemiBold), Small = fm::style::pixelFont(font(), 12);
        Painter.setFont(Heavy);
        Painter.setPen(InkColor(usable_ ? Ink::Text : Ink::Faint, this));
        Painter.drawText(QRectF(Left + 24, Card.y() + 11, Width - 24, 24), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetricsF(Heavy).elidedText(text(), Qt::ElideRight, Width - 24));
        const bool Copy = kind_ == Template::Duplicate;
        if (!Copy) {
            const QRectF Area(Left, Card.y() + 45, Width, height() - 88);
            PaintBoxes(&Painter, Area, boxes_, this);
            if (On) {
                Painter.setPen(QPen(Colors[Token::Accent], 1));
                for (const auto& Box : boxes_)
                    Painter.drawRoundedRect(BoxRect(Area, Box.area_).adjusted(.5, .5, -.5, -.5), 3.5, 3.5);
            }
        }
        Painter.setFont(Small);
        Painter.setPen(InkColor(usable_ ? Ink::Muted : Ink::Faint, this));
        const auto Offset = Copy ? 40 + QFontMetricsF(Heavy).horizontalAdvance(text()) : 0;
        Painter.drawText(QRectF(Left + Offset, Card.y() + (Copy ? 13 : height() - 35), Width - Offset, 20),
                         Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetricsF(Small).elidedText(detail_, Qt::ElideRight, Width - Offset));
        if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
            Painter.setBrush(Qt::NoBrush);
            Painter.setPen(QPen(Colors[Token::Focus], 2));
            Painter.drawRoundedRect(Card.adjusted(4, 4, -4, -4), 5, 5);
        }
    }
    void keyPressEvent(QKeyEvent* Event) override
    {
        // 카드에서 Enter 는 고르고 바로 만들지 않고, 대화 상자의 주 단추로 넘긴다.
        if (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) { Event->ignore(); return; }
        // Qt 는 화면에서 가까운 카드를 찾아가 순서를 짐작하기 어렵다. 좌우는 보이는 차례로, 위아래는 한 줄씩 옮긴다(전환 화면과 같다).
        const auto Cards = group()->buttons();
        const int At = int(Cards.indexOf(this)), Last = int(Cards.size()) - 1;
        const bool HasCopy = group()->id(Cards.last()) == int(Template::Duplicate);
        int To = At;
        switch (Event->key()) {
        case Qt::Key_Left: To = qMax(0, At - 1); break;
        case Qt::Key_Right: To = qMin(Last, At + 1); break;
        case Qt::Key_Up:
            if (HasCopy && At == Last) To = CardColumns;
            else if (At >= CardColumns) To = At - CardColumns;
            break;
        case Qt::Key_Down:
            if (HasCopy && At >= CardColumns) To = Last;
            else if (At / CardColumns < Last / CardColumns) To = qMin(Last - int(HasCopy), At + CardColumns);
            break;
        case Qt::Key_Home: To = 0; break;
        case Qt::Key_End: To = Last; break;
        default: QAbstractButton::keyPressEvent(Event); return;
        }
        Cards[To]->setChecked(true);
        Cards[To]->setFocus(To < At ? Qt::BacktabFocusReason : Qt::TabFocusReason);
    }

private:
    Template          kind_;
    Mark              mark_;
    bool              usable_ = true;
    QString           detail_;
    QList<PictureBox> boxes_;
};

CWorkspaceCreateDialog::CWorkspaceCreateDialog(const CreateOptions& Options, QWidget* Parent) : QDialog(Parent), options_(Options)
{
    setObjectName("hc.workspace.create");
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(0);
    auto* Board = new QWidget;
    auto* Cards = new QGridLayout(Board);
    // 카드 위젯은 굵은 테두리 때문에 사방 1 px 가 크다.
    Cards->setContentsMargins(0, 0, 0, 0);
    Cards->setSpacing(Gap - 2);
    cards_ = new QButtonGroup(this);
    const auto Add = [&](Template Kind, Mark Which, const QString& Title, const QString& Detail, const QList<PictureBox>& Picture) {
        auto* Card = new TemplateCard(Kind, Which, Title, Detail, Picture, Board);
        Card->setObjectName(QStringLiteral("hc.workspace.create.card.%1").arg(int(Kind)));
        const int At = int(cards_->buttons().size());
        if (Kind == Template::Duplicate) Cards->addWidget(Card, 2, 0, 1, CardColumns);
        else Cards->addWidget(Card, At / CardColumns, At % CardColumns);
        cards_->addButton(Card, int(Kind));
        return Card;
    };
    const auto Home = tr("홈"), Shell = tr("셸");
    Add(Template::Files, Mark::Folder, tr("파일 관리"), tr("폴더 두 곳을 나란히"), Boxes(Layout::Preset::SideBySide, {Home, Home}));
    if (Options.gitAvailable_) Add(Template::Git, Mark::Branch, tr("Git 클라이언트"), tr("저장소의 이력과 변경을 넓게"), Boxes(Layout::Preset::One, {tr("Git")}));
    // 셸은 저장한 연결에만 열 수 있다. 연결이 없으면 고를 수는 있어도 만들 수 없고 까닭을 적는다.
    const bool Reachable = !Options.connections_.isEmpty();
    Add(Template::Terminal, Mark::Terminal, tr("터미널 · SSH"), Reachable ? tr("셸 둘과 그 서버의 파일") : tr("저장한 연결이 없습니다"), Boxes(Layout::Preset::SideBySide, {Shell, tr("셸 · 파일")}))->SetUsable(Reachable);
    Add(Template::Document, Mark::Document, tr("문서 편집"), tr("폴더 옆에서 바로 편집"), Boxes(Layout::Preset::NarrowWide, {tr("폴더"), tr("편집기")}));
    Add(Template::Books, Mark::Book, tr("서적"), tr("책장에서 고르고 옆에서 읽기"),
        {{"0", {0, 0, .57, 1}, {tr("책장")}}, {"1", {.57, 0, .43, 1}, {tr("내용 뷰어")}}});
    Add(Template::Empty, Mark::Workspace, tr("빈 워크스페이스"), tr("패널 하나, 홈 폴더 하나"), Boxes(Layout::Preset::One, {Home}));
    if (Options.current_) {
        const auto& Now = *Options.current_;
        Add(Template::Duplicate, Mark::Copies, tr("지금 것 복제"), tr("%1의 배치와 폴더 탭").arg(Now.name_), {});
    }
    for (int Column = 0; Column < CardColumns; ++Column) Cards->setColumnStretch(Column, 1);
    Body->addWidget(Board);
    Body->addSpacing(24 - 1);

    name_ = new QLineEdit;
    name_->setObjectName("hc.workspace.create.name");
    name_->setMaxLength(NameLimit);
    name_->setMinimumHeight(RowHeight);
    icon_ = new CIconButton;
    icon_->setObjectName("hc.workspace.create.icon");
    folder_ = new QLineEdit;
    folder_->setObjectName("hc.workspace.create.folder");
    folder_->setMinimumHeight(RowHeight);
    recent_ = SquareButton("hc.workspace.create.recent", tr("최근 저장소"));
    recent_->setIcon(MarkIcon(Mark::History, recent_));
    recent_->setIconSize({16, 16});
    auto* Browse = SquareButton("hc.workspace.create.browse", tr("폴더 고르기"));
    Browse->setText(QStringLiteral("…"));
    connection_ = new QComboBox;
    connection_->setObjectName("hc.workspace.create.connection");
    connection_->setMinimumHeight(RowHeight);
    connection_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    for (const auto& Choice : Options.connections_) connection_->addItem(WorkspaceIcon(Choice.icon_.isEmpty() ? "server" : Choice.icon_, connection_), Choice.title_, Choice.id_);
    if (!Reachable) connection_->setPlaceholderText(tr("저장한 연결이 없습니다"));
    connection_->setEnabled(Reachable);
    with_ = new QCheckBox(tr("저장소 폴더의 파일 목록(&F)"));
    with_->setObjectName("hc.workspace.create.withFiles");
    with_->setChecked(true);
    resume_ = new QCheckBox(tr("읽던 책(&O)"));
    resume_->setObjectName("hc.workspace.create.resume");
    resume_->setChecked(true);
    bookFiles_ = new QCheckBox(tr("책 폴더의 파일 목록(&F)"));
    bookFiles_->setObjectName("hc.workspace.create.bookFiles");
    bookFiles_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    with_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    // 틀에 따라 줄 수가 달라져도 창 높이는 흔들리지 않게 네 줄 자리를 늘 잡아 둔다.
    auto* Form = new QWidget;
    auto* Rows = new QVBoxLayout(Form);
    Rows->setContentsMargins(0, 0, 0, 0);
    Rows->setSpacing(RowGap);
    Rows->addWidget(Row(new TextLabel(tr("이름(&N)"), 15, Ink::Muted), {name_, icon_}, name_));
    folderLabel_ = new TextLabel({}, 15, Ink::Muted);
    folderRow_ = Row(folderLabel_, {folder_, recent_, Browse}, folder_);
    connectionRow_ = Row(new TextLabel(tr("연결(&R)"), 15, Ink::Muted), {connection_}, connection_);
    withRow_ = Row(new TextLabel(tr("함께 열기"), 15, Ink::Muted), {with_, resume_, bookFiles_}, nullptr);
    resume_->setMinimumWidth(resume_->sizeHint().width() + 16);
    Rows->addWidget(folderRow_);
    Rows->addWidget(connectionRow_);
    Rows->addWidget(withRow_);
    auto* Hint = new TextLabel(Options.nextNumber_ ? tr("다음 빈 번호") : tr("앞의 아홉 개만 번호를 씁니다"), 12, Ink::Muted);
    hint_ = Hint;
    hint_->setObjectName("hc.workspace.create.hint");
    defaultHint_ = Hint->text();
    Hint->setTextFormat(Qt::PlainText);
    Hint->SetElide(Qt::ElideMiddle);
    Hint->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* Keys = new KeyLabel(Options.nextNumber_ ? QStringLiteral("Ctrl+Shift+%1").arg(Options.nextNumber_) : QString());
    Keys->setObjectName("hc.workspace.create.keys");
    Keys->setVisible(Options.nextNumber_ > 0);
    Rows->addWidget(Row(new TextLabel(tr("단축키"), 15, Ink::Muted), {Keys, Hint}, nullptr));
    Rows->addStretch(1);
    const int Line = qMax(RowHeight, name_->sizeHint().height());
    Form->setMinimumHeight(4 * Line + 3 * RowGap);
    Body->addWidget(Form, 1);

    auto* Footer = FrameDialog(this, Mark::Workspace, tr("새 워크스페이스"), tr("배치와 처음 열 탭을 고릅니다. 나중에 언제든 바꿀 수 있습니다."));
    auto* Cancel = new QPushButton(tr("취소(&C)"));
    Cancel->setAutoDefault(false);
    accept_ = new QPushButton(tr("만들고 열기(&O)"));
    accept_->setObjectName("hc.workspace.create.accept");
    fm::style::setButtonRole(accept_, fm::style::ButtonRole::Primary);
    accept_->setDefault(true);
    Footer->addWidget(Cancel);
    Footer->addWidget(accept_);
    // 카드 묶음은 Tab 이 한 번만 머문다. 끝에서는 만들기가 먼저, 취소가 나중이다.
    QWidget* Before = nullptr;
    const auto Follow = [&](QWidget* Next) { if (Before) setTabOrder(Before, Next); Before = Next; };
    for (auto* Card : cards_->buttons()) Follow(Card);
    for (QWidget* Next : std::initializer_list<QWidget*>{name_, icon_, folder_, recent_, Browse, connection_, with_, resume_, bookFiles_, accept_, Cancel}) Follow(Next);

    connect(cards_, &QButtonGroup::idToggled, this, [this](int Id, bool On) { if (On) fill(Template(Id)); });
    connect(name_, &QLineEdit::textEdited, this, [this] { named_ = true; check(); });
    connect(name_, &QLineEdit::textChanged, this, &CWorkspaceCreateDialog::check);
    connect(icon_, &CIconButton::iconPicked, this, [this] { pictured_ = true; });
    connect(folder_, &QLineEdit::textChanged, this, [this] { follow(); check(); });
    connect(connection_, &QComboBox::currentIndexChanged, this, &CWorkspaceCreateDialog::follow);
    connect(recent_, &QPushButton::clicked, this, &CWorkspaceCreateDialog::recent);
    connect(Browse, &QPushButton::clicked, this, &CWorkspaceCreateDialog::browse);
    connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(accept_, &QPushButton::clicked, this, &CWorkspaceCreateDialog::accept);
    connect(this, &QDialog::finished, this, [this] { ++validation_; });
    folders_[int(Template::Files)] = folders_[int(Template::Document)] = Shown(Options.homeFolder_);
    folders_[int(Template::Git)] = Shown(Options.recentRepositories_.value(0));
    QStringList Books;
    for (const auto& Path : Options.bookFolders_) Books.append(Shown(Path));
    folders_[int(Template::Books)] = Books.join("; ");
    Choose(Template::Files);
    setFixedWidth(888);
    // 배율이 큰 화면에서도 하단 단추에 닿도록 배치 미리 보기의 높이부터 줄인다.
    const int Height = sizeHint().height();
    const int Over = Height - screen()->availableGeometry().height() + 32;
    const int PictureRows = Cards->rowCount() - (Options.current_ ? 1 : 0);
    const int Shrink = qBound(0, (Over + PictureRows - 1) / PictureRows, CardHeight + 2 - 112);
    if (Shrink > 0) {
        for (auto* Card : cards_->buttons())
            if (cards_->id(Card) != int(Template::Duplicate))
                Card->setFixedHeight(CardHeight + 2 - Shrink);
    }
    // 숨은 카드의 크기 변경은 창을 보인 뒤에야 바깥 배치에 반영된다. 줄인 만큼 창에서도 바로 뺀다.
    setFixedHeight(Height - PictureRows * Shrink);
}

void CWorkspaceCreateDialog::Choose(Template Kind)
{
    auto* Card = cards_->button(int(Kind));
    if (!Card) return;
    Card->setChecked(true);
    // 열자마자 화살표로 틀을 바꿀 수 있게 고른 카드에서 시작한다.
    if (!isVisible()) Card->setFocus(Qt::TabFocusReason);
}

void CWorkspaceCreateDialog::fill(Template Kind)
{
    if (Kind != kind_ && folderRow_->isVisibleTo(this)) folders_[int(kind_)] = folder_->text();
    kind_ = Kind;
    const bool Books = Kind == Template::Books;
    const bool Git = Kind == Template::Git, Folder = Books || Git || Kind == Template::Files || Kind == Template::Document;
    folderLabel_->setText(Books ? tr("책 폴더(&R)") : Git ? tr("저장소(&R)") : tr("폴더(&R)"));
    folder_->setAccessibleName(Books ? tr("책 폴더") : Git ? tr("저장소") : tr("폴더"));
    const auto& Recent = Git ? options_.recentRepositories_ : options_.recentFolders_;
    recent_->setEnabled(!Recent.isEmpty());
    recent_->setToolTip(Git ? tr("최근 저장소") : tr("최근 폴더"));
    recent_->setAccessibleName(recent_->toolTip());
    folderRow_->setVisible(Folder);
    connectionRow_->setVisible(Kind == Template::Terminal);
    recent_->setVisible(!Books);
    withRow_->setVisible(Git || Books);
    with_->setVisible(Git);
    resume_->setVisible(Books);
    bookFiles_->setVisible(Books);
    accept_->setText(Books ? tr("만들고 열기(O)") : tr("만들고 열기(&O)"));
    if (Folder) folder_->setText(folders_.value(int(Kind)));
    if (!pictured_) {
        static const QHash<int, QString> Icons{{int(Template::Files), "folder"}, {int(Template::Git), "git"}, {int(Template::Terminal), "terminal"},
            {int(Template::Books), "book"}, {int(Template::Document), "document"}, {int(Template::Empty), "workspace"}};
        icon_->SetIcon(Kind == Template::Duplicate && options_.current_ ? options_.current_->icon_ : Icons.value(int(Kind)));
    }
    follow();
    check();
}

QString CWorkspaceCreateDialog::freeName(const QString& Wanted) const
{
    const auto Base = Wanted.left(NameLimit - 4);
    auto Result = Base;
    for (int Number = 2; options_.usedNames_.contains(Result, Qt::CaseInsensitive); ++Number) Result = QStringLiteral("%1 %2").arg(Base).arg(Number);
    return Result;
}

void CWorkspaceCreateDialog::follow()
{
    if (named_ && !name_->text().trimmed().isEmpty()) return;
    named_ = false;
    QString Wanted;
    switch (kind_) {
    case Template::Files: Wanted = tr("파일 관리"); break;
    case Template::Git: Wanted = folder_->text().trimmed().isEmpty() ? tr("Git") : FolderName(folder_->text()); break;
    case Template::Terminal: Wanted = connection_->currentIndex() >= 0 ? connection_->currentText() : tr("터미널"); break;
    case Template::Document: Wanted = tr("문서"); break;
    case Template::Books: Wanted = tr("서적"); break;
    case Template::Empty: Wanted = tr("새 워크스페이스"); break;
    case Template::Duplicate: Wanted = options_.current_ ? options_.current_->name_ : QString(); break;
    }
    name_->setText(freeName(Wanted));
}

void CWorkspaceCreateDialog::check()
{
    ++validation_;
    checking_ = false;
    hint_->SetInk(Ink::Muted);
    hint_->setText(defaultHint_);
    const bool Folder = kind_ != Template::Books && folderRow_->isVisibleTo(this) && folder_->text().trimmed().isEmpty();
    const bool Unreachable = kind_ == Template::Terminal && options_.connections_.isEmpty();
    accept_->setEnabled(!name_->text().trimmed().isEmpty() && !Folder && !Unreachable);
}

void CWorkspaceCreateDialog::accept()
{
    if (!accept_->isEnabled() || checking_) return;
    if (kind_ != Template::Books) return QDialog::accept();
    const auto Paths = Result().bookFolders_;
    if (Paths.isEmpty()) return QDialog::accept();

    // 끊긴 공유 폴더도 있으므로 창을 막지 않는다. 검사 중에 틀이나 경로를 바꿨으면 이전 답은 버린다.
    const auto Generation = ++validation_;
    checking_ = true;
    accept_->setEnabled(false);
    hint_->setText(tr("책 폴더를 확인하고 있습니다…"));
    auto* Watch = new QFutureWatcher<QString>(this);
    connect(Watch, &QFutureWatcher<QString>::finished, this, [this, Watch, Generation] {
        Watch->deleteLater();
        if (validation_ != Generation) return;
        check();
        const auto Error = Watch->result();
        if (Error.isEmpty()) return QDialog::accept();
        hint_->SetInk(Ink::Danger);
        hint_->setText(Error);
        folder_->setFocus();
    });
    QPromise<QString> Promise;
    Watch->setFuture(Promise.future());
    QThreadPool::globalInstance()->start([Paths, Result = std::move(Promise)]() mutable {
        Result.start();
        QString Error;
        for (const auto& Path : Paths) {
            if (!QDir::isAbsolutePath(Path) || Path.startsWith(':') || (Path.startsWith('/') && !Path.startsWith("//")))
                Error = tr("책 폴더의 전체 경로를 입력하세요. %1").arg(Shown(Path));
            else if (!QFileInfo(Path).isDir())
                Error = tr("책 폴더를 찾을 수 없습니다. %1").arg(Shown(Path));
            if (!Error.isEmpty()) break;
        }
        Result.addResult(Error);
        Result.finish();
    });
}

void CWorkspaceCreateDialog::recent()
{
    auto* Menu = new fm::ui::Menu(this);
    Menu->setObjectName("hc.workspace.create.recentMenu");
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const auto& Path : kind_ == Template::Git ? options_.recentRepositories_ : options_.recentFolders_) {
        auto Text = fontMetrics().elidedText(Shown(Path), Qt::ElideMiddle, 480);
        connect(Menu->addAction(WorkspaceIcon(kind_ == Template::Git ? "git" : "folder", Menu), Text.replace('&', "&&")), &QAction::triggered, this, [this, Path] { folder_->setText(Shown(Path)); });
    }
    Menu->popup(recent_->mapToGlobal(QPoint(0, recent_->height() + 4)));
}

void CWorkspaceCreateDialog::browse()
{
    if (kind_ == Template::Books) {
        auto Paths = Result().bookFolders_;
        const auto Chosen = QFileDialog::getExistingDirectory(this, tr("책 폴더 추가"));
        if (!Chosen.isEmpty() && !Paths.contains(Chosen, Qt::CaseInsensitive)) {
            Paths.append(Chosen);
            folder_->setText(Shown(Paths.join("; ")));
        }
        return;
    }
    const auto Path = QFileDialog::getExistingDirectory(this, kind_ == Template::Git ? tr("저장소 폴더 고르기") : tr("폴더 고르기"), folder_->text());
    if (!Path.isEmpty()) folder_->setText(Shown(Path));
}

CreateRequest CWorkspaceCreateDialog::Result() const
{
    CreateRequest Value;
    Value.kind_ = kind_;
    Value.name_ = name_->text().trimmed();
    Value.icon_ = icon_->Icon();
    switch (kind_) {
    case Template::Books:
        for (const auto& Item : folder_->text().split(';')) {
            if (Item.trimmed().isEmpty()) continue;
            const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(Item.trimmed()));
            if (!Value.bookFolders_.contains(Path, Qt::CaseInsensitive)) Value.bookFolders_.append(Path);
        }
        Value.folder_ = Value.bookFolders_.value(0);
        Value.withFiles_ = bookFiles_->isChecked() && !Value.folder_.isEmpty();
        Value.resumeLast_ = resume_->isChecked();
        break;
    case Template::Git: Value.withFiles_ = with_->isChecked(); [[fallthrough]];
    case Template::Files:
    case Template::Document: Value.folder_ = QDir::fromNativeSeparators(folder_->text().trimmed()); break;
    case Template::Terminal: Value.connection_ = connection_->currentData().toString(); break;
    case Template::Empty: Value.folder_ = options_.homeFolder_; break;
    case Template::Duplicate: Value.source_ = options_.current_ ? options_.current_->id_ : QString(); break;
    }
    return Value;
}

// ---------------------------------------------------------------- 이름과 그림 바꾸기

CWorkspaceRenameDialog::CWorkspaceRenameDialog(const Entry& Value, QWidget* Parent) : QDialog(Parent)
{
    setObjectName("hc.workspace.rename");
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(0);
    name_ = new QLineEdit(Value.name_);
    name_->setObjectName("hc.workspace.rename.name");
    name_->setMaxLength(NameLimit);
    name_->setMinimumHeight(RowHeight);
    icon_ = new CIconButton;
    icon_->setObjectName("hc.workspace.rename.icon");
    icon_->SetIcon(Value.icon_);
    Body->addWidget(Row(new TextLabel(tr("이름(&N)"), 15, Ink::Muted), {name_, icon_}, name_));
    auto* Footer = FrameDialog(this, Mark::Pen, tr("이름과 아이콘 바꾸기"), tr("패널 %1 · 탭 %2").arg(Value.panels_.size()).arg(Value.TabCount()));
    auto* Cancel = new QPushButton(tr("취소(&C)"));
    Cancel->setAutoDefault(false);
    auto* Accept = new QPushButton(tr("바꾸기(&O)"));
    Accept->setObjectName("hc.workspace.rename.accept");
    fm::style::setButtonRole(Accept, fm::style::ButtonRole::Primary);
    Accept->setDefault(true);
    Footer->addWidget(Cancel);
    Footer->addWidget(Accept);
    connect(name_, &QLineEdit::textChanged, this, [this, Accept] { Accept->setEnabled(!Name().isEmpty()); });
    connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(Accept, &QPushButton::clicked, this, &QDialog::accept);
    setFixedWidth(560);
    adjustSize();
    setFixedSize(size());
    name_->setFocus();
    name_->selectAll();
}

QString CWorkspaceRenameDialog::Name() const { return name_->text().trimmed(); }
QString CWorkspaceRenameDialog::Icon() const { return icon_->Icon(); }
}
