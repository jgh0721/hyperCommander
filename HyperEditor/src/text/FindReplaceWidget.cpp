#include "stdafx.h"
#include "text/FindReplaceWidget.h"
#include <QVariantAnimation>

#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QKeyEvent>
#include <QStyle>
#include <QApplication>
#include <QPainter>
#include <QPixmap>

namespace {

// Draw the checked state explicitly. Some styles paint line-edit actions with the
// same icon in both states, and a colour change alone is easy to miss.
class SearchOption final : public QToolButton
{
public:
    using QToolButton::QToolButton;
    QSize sizeHint() const override
    {
        return QSize(fontMetrics().horizontalAdvance(text()) + 24, fontMetrics().height() + 10);
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter P(this);
        P.setRenderHint(QPainter::Antialiasing);
        const auto Palette = palette();
        const auto Accent = Palette.highlight().color();
        const auto Ink = isChecked() ? Palette.highlightedText().color() : Palette.text().color();
        P.setPen(hasFocus() ? QPen(Accent, 2) : QPen(Qt::NoPen));
        if (isChecked()) P.setBrush(Accent);
        else if (underMouse()) P.setBrush(Palette.alternateBase());
        P.drawRoundedRect(rect().adjusted(1,1,-1,-1), 4, 4);
        P.setPen(Ink);
        P.drawText(rect().adjusted(isChecked() ? 11 : 0,0,0,0), Qt::AlignCenter, text());
        if (isChecked()) {
            P.setPen(QPen(Ink, 1.8));
            P.drawPolyline(QPolygon({QPoint(5,height()/2), QPoint(8,height()/2+3), QPoint(13,height()/2-3)}));
        }
    }
};

} // namespace

// ═══════════════════════════════════════════════════════════
// 생성자
// ═══════════════════════════════════════════════════════════

FindReplaceWidget::FindReplaceWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUi();
    setReplaceMode(false);
    // 이벤트 필터 설치 (ESC, F3, Enter 처리)
    m_searchEdit->installEventFilter(this);
    m_replaceEdit->installEventFilter(this);
}

// ═══════════════════════════════════════════════════════════
// UI 구성
// ═══════════════════════════════════════════════════════════

void FindReplaceWidget::setupUi()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 7, 8, 7);
    mainLayout->setSpacing(5);
    mainLayout->setSizeConstraint(QLayout::SetNoConstraint);
    searchRow_ = new QBoxLayout(QBoxLayout::LeftToRight);
    auto* topRow = new QHBoxLayout;
    auto* Tools = new QHBoxLayout;
    searchRow_->addLayout(topRow, 1);
    searchRow_->addLayout(Tools);
    topRow->setSpacing(2);
    Tools->setSpacing(2);

    // > 토글 버튼 (치환 행 접기/펼치기)
    m_toggleBtn = new QToolButton(this);
    m_toggleBtn->setArrowType(Qt::RightArrow);
    m_toggleBtn->setFixedSize(20, 20);
    m_toggleBtn->setToolTip(tr("바꾸기 표시/숨기기"));
    m_toggleBtn->setCheckable(true);
    connect(m_toggleBtn, &QToolButton::toggled, this, [this](bool checked) {
        setReplaceMode(checked);
    });
    topRow->addWidget(m_toggleBtn);

    // 검색 입력 필드
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName("find.query");
    m_searchEdit->setAccessibleName(tr("찾을 내용"));
    m_searchEdit->setPlaceholderText(tr("검색"));
    m_searchEdit->setClearButtonEnabled(true);
    topRow->addWidget(m_searchEdit, 1);
    const auto Option = [this, topRow](const QString& Text, const QString& Label) {
        auto* Action = new QAction(Text, this);
        Action->setCheckable(true);
        Action->setToolTip(Label);
        auto* Button = new SearchOption(this);
        Button->setDefaultAction(Action);
        Button->setAccessibleName(Label);
        Button->setObjectName("find." + Text);
        Button->setFocusPolicy(Qt::StrongFocus);
        topRow->addWidget(Button);
        connect(Action, &QAction::toggled, this, [this] {
            updatePlaceholderText();
            emit optionsChanged();
        });
        return Action;
    };
    m_wordAction = Option("W", tr("단어 일치"));
    m_caseAction = Option("Aa", tr("대소문자 구분"));
    regexAction_ = Option(".*", tr("정규식"));

    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        emit findTextChanged(text);
    });

    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName("find.count");
    m_countLabel->setAlignment(Qt::AlignCenter);
    m_countLabel->setMinimumWidth(48);
    Tools->addWidget(m_countLabel, 1);
    cancel_ = new QToolButton(this);
    cancel_->setObjectName("find.cancel");
    cancel_->setText(tr("취소"));
    cancel_->setAutoRaise(true);
    cancel_->hide();
    connect(cancel_, &QToolButton::clicked, this, &FindReplaceWidget::CancelRequested);
    Tools->addWidget(cancel_);
    m_excludedCountLabel = new QLabel(this);
    m_excludedCountLabel->hide();
    Tools->addWidget(m_excludedCountLabel);

    // Btn1: 이전 항목
    m_prevBtn = new QToolButton(this);
    m_prevBtn->setIcon(style()->standardIcon(QStyle::SP_ArrowUp));
    m_prevBtn->setToolTip(tr("이전 찾기"));
    m_prevBtn->setAutoRaise(true);
    connect(m_prevBtn, &QToolButton::clicked, this, &FindReplaceWidget::findPrev);
    Tools->addWidget(m_prevBtn);

    // Btn2: 다음 항목
    m_nextBtn = new QToolButton(this);
    m_nextBtn->setIcon(style()->standardIcon(QStyle::SP_ArrowDown));
    m_nextBtn->setToolTip(tr("다음 찾기"));
    m_nextBtn->setAutoRaise(true);
    connect(m_nextBtn, &QToolButton::clicked, this, &FindReplaceWidget::findNext);
    Tools->addWidget(m_nextBtn);

    m_searchInSelectionAction = new QAction(tr("선택 영역"), this);
    m_searchInSelectionAction->setCheckable(true);
    m_searchInSelectionAction->setEnabled(false);
    m_searchInSelectionAction->setToolTip(tr("선택 영역에서 검색"));
    m_filterBtn = new SearchOption(this);
    m_filterBtn->setObjectName("find.scope");
    m_filterBtn->setDefaultAction(m_searchInSelectionAction);
    m_filterBtn->setAccessibleName(tr("선택 영역에서 검색"));
    connect(m_searchInSelectionAction, &QAction::toggled, this, [this] { emit optionsChanged(); });
    Tools->addWidget(m_filterBtn);

    // Btn4: 메뉴 버튼
    m_menuBtn = new QToolButton(this);
    m_menuBtn->setText(tr("☰"));
    m_menuBtn->setToolTip(tr("옵션"));
    m_menuBtn->setAutoRaise(true);
    m_menuBtn->setPopupMode(QToolButton::InstantPopup);
    m_optionsMenu = new QMenu(this);
    auto* Scope = m_optionsMenu->addAction(tr("선택 영역에서 검색"));
    Scope->setCheckable(true);
    Scope->setEnabled(false);
    connect(Scope, &QAction::triggered, m_searchInSelectionAction, &QAction::setChecked);
    connect(m_searchInSelectionAction, &QAction::changed, Scope, [this, Scope] {
        Scope->setEnabled(m_searchInSelectionAction->isEnabled());
        Scope->setChecked(isSearchInSelection());
    });
    restoreAction_ = m_optionsMenu->addAction(tr("제외한 결과 복원"), this, &FindReplaceWidget::restoreRequested);
    restoreAction_->setEnabled(false);
    m_autoScrollAction = m_optionsMenu->addAction(tr("입력 결과로 스크롤"));
    m_autoScrollAction->setCheckable(true);
    m_autoScrollAction->setChecked(true);
    m_menuBtn->setMenu(m_optionsMenu);
    Tools->addWidget(m_menuBtn);

    // X 닫기 버튼
    m_closeBtn = new QToolButton(this);
    m_closeBtn->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
    m_closeBtn->setToolTip(tr("닫기 (ESC)"));
    m_closeBtn->setAutoRaise(true);
    connect(m_closeBtn, &QToolButton::clicked, this, [this] {
        hide();
        emit closed();
    });
    Tools->addWidget(m_closeBtn);

    mainLayout->addLayout(searchRow_);

    // ── 하단 행: 치환 ──────────────────────────────────────
    m_replaceRow = new QWidget(this);
    replaceLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, m_replaceRow);
    replaceLayout_->setContentsMargins(22,0,0,0);
    m_replaceEdit = new QLineEdit(m_replaceRow);
    m_replaceEdit->setObjectName("find.replacement");
    m_replaceEdit->setPlaceholderText(tr("바꿀 내용"));
    m_replaceEdit->setAccessibleName(tr("바꿀 내용"));
    replaceLayout_->addWidget(m_replaceEdit, 1);
    auto* bottomRow = new QHBoxLayout;
    replaceLayout_->addLayout(bottomRow);

    // Btn5: 바꾸기
    m_replaceBtn = new QPushButton(tr("바꾸기(&R)"), m_replaceRow);
    m_replaceBtn->setToolTip(tr("현재 강조된 항목 바꾸기"));
    connect(m_replaceBtn, &QPushButton::clicked, this, &FindReplaceWidget::replaceRequested);
    bottomRow->addWidget(m_replaceBtn);

    // Btn6: 모두 바꾸기
    m_replaceAllBtn = new QPushButton(tr("모두 바꾸기(&A)"), m_replaceRow);
    m_replaceAllBtn->setToolTip(tr("검색된 모든 항목 바꾸기"));
    connect(m_replaceAllBtn, &QPushButton::clicked, this, &FindReplaceWidget::replaceAllRequested);
    bottomRow->addWidget(m_replaceAllBtn);

    // Btn7: 제외
    m_excludeBtn = new QPushButton(tr("제외(&E)"), m_replaceRow);
    m_excludeBtn->setToolTip(tr("현재 항목을 바꾸기 대상에서 제외"));
    connect(m_excludeBtn, &QPushButton::clicked, this, &FindReplaceWidget::excludeRequested);
    bottomRow->addWidget(m_excludeBtn);

    mainLayout->addWidget(m_replaceRow);

    setTabOrder(m_searchEdit, m_replaceEdit);
    for (auto* Button : {m_replaceBtn, m_replaceAllBtn, m_excludeBtn}) {
        Button->setAutoDefault(false);
        Button->setToolTip(Button->toolTip() + " (" + Button->shortcut().toString(QKeySequence::NativeText) + ")");
    }
    animation_ = new QVariantAnimation(this);
    animation_->setDuration(155);
    animation_->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& Value) {
        setMask(QRegion(0, 0, width(), qMax(1, Value.toInt())));
    });
    connect(animation_, &QVariantAnimation::finished, this, [this] { clearMask(); });
}

// ═══════════════════════════════════════════════════════════
// 공개 API
// ═══════════════════════════════════════════════════════════

void FindReplaceWidget::setReplaceMode(bool replace)
{
    m_replaceMode = replace;
    m_replaceRow->setVisible(replace);
    m_toggleBtn->blockSignals(true);
    m_toggleBtn->setChecked(replace);
    m_toggleBtn->setArrowType(replace ? Qt::DownArrow : Qt::RightArrow);
    m_toggleBtn->blockSignals(false);

    layout()->invalidate();
    emit geometryChanged();
}

void FindReplaceWidget::Place(const QRect& Viewport, const QRect& Match)
{
    if (Viewport.isEmpty()) return;
    const int Width = qBound(1, Viewport.width() - 12, qMax(660, fontMetrics().horizontalAdvance("M") * 56));
    const bool Compact = Width < 560 || Width < fontMetrics().horizontalAdvance("M") * 43;
    if (Compact != compact_) {
        compact_ = Compact;
        searchRow_->setDirection(Compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        replaceLayout_->setDirection(Compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        replaceLayout_->setContentsMargins(Compact ? 0 : 22,0,0,0);
    }
    layout()->activate();
    const int Height = qMax(1, layout()->sizeHint().height());
    const int Before = isHidden() ? 0 : height();
    QRect Target(Viewport.right()-Width-5, Viewport.top()+6, Width, Height);
    if (Target.intersects(Match) && Viewport.height() > 2*Height + 12)
        Target.moveBottom(Viewport.bottom()-6);
    setGeometry(Target);
    raise();
    if (Before < Height && QApplication::isEffectEnabled(Qt::UI_AnimateCombo)) {
        animation_->stop();
        animation_->setStartValue(qMax(1, Before));
        animation_->setEndValue(Height);
        animation_->start();
    }
}

void FindReplaceWidget::SetResultActions(bool Current, bool Any, bool Writable)
{
    m_replaceBtn->setEnabled(Current && Writable);
    m_replaceAllBtn->setEnabled(Any && Writable);
    m_excludeBtn->setEnabled(Current);
}

bool FindReplaceWidget::isReplaceMode() const
{
    return m_replaceMode;
}

QString FindReplaceWidget::searchText() const
{
    return m_searchEdit ? m_searchEdit->text() : QString();
}

QString FindReplaceWidget::replaceText() const
{
    return m_replaceEdit ? m_replaceEdit->text() : QString();
}

bool FindReplaceWidget::isCaseSensitive() const
{
    return m_caseAction && m_caseAction->isChecked();
}

bool FindReplaceWidget::isWholeWord() const
{
    return m_wordAction && m_wordAction->isChecked();
}

bool FindReplaceWidget::isSearchInSelection() const
{
    return m_searchInSelectionAction && m_searchInSelectionAction->isChecked();
}

bool FindReplaceWidget::isAutoScrollToFirst() const
{
    return m_autoScrollAction && m_autoScrollAction->isChecked();
}

void FindReplaceWidget::setSearchInSelectionEnabled(bool enabled)
{
    if (m_searchInSelectionAction) {
        m_searchInSelectionAction->setEnabled(enabled);
        if (!enabled && m_searchInSelectionAction->isChecked())
            m_searchInSelectionAction->setChecked(false);
    }
}

void FindReplaceWidget::setSearchInSelectionChecked(bool checked)
{
    if (m_searchInSelectionAction && m_searchInSelectionAction->isEnabled()) {
        m_searchInSelectionAction->setChecked(checked);
    }
}

void FindReplaceWidget::setMatchCount(int count, int ordinal)
{
    if (count < 0 || m_searchEdit->text().isEmpty())
        count_.clear();
    else
        count_ = ordinal > 0 ? tr("%1 / %2").arg(ordinal).arg(count) : tr("%1개").arg(count);
    showCount();
}

void FindReplaceWidget::SetProgress(const QString& Status)
{
    progress_ = Status;
    // The button that is about to disappear must not take the keyboard focus with it.
    if (Status.isEmpty() && cancel_->hasFocus()) m_searchEdit->setFocus();
    cancel_->setVisible(!Status.isEmpty());
    showCount();
}

void FindReplaceWidget::SetPartial(bool Partial)
{
    partial_ = Partial;
    m_countLabel->setToolTip(Partial ? tr("파일의 앞부분에서만 찾은 결과입니다.") : QString());
    showCount();
}

void FindReplaceWidget::showCount()
{
    m_countLabel->setText(!progress_.isEmpty() ? progress_ : partial_ && !count_.isEmpty() ? tr("앞부분 %1").arg(count_) : count_);
}

void FindReplaceWidget::setExcludedCount(int count)
{
    if (!m_excludedCountLabel)
        return;

    restoreAction_->setEnabled(count > 0);
    m_excludedCountLabel->setVisible(count > 0);
    if (count <= 0 || (m_searchEdit && m_searchEdit->text().isEmpty()))
        m_excludedCountLabel->setText(QString());
    else
        m_excludedCountLabel->setText(tr("제외 %1 개").arg(count));
}

void FindReplaceWidget::focusSearchField()
{
    if (m_searchEdit) {
        m_searchEdit->setFocus();
        m_searchEdit->selectAll();
    }
}

void FindReplaceWidget::setSelectionRange(qint64 startPos, qint64 endPos)
{
    m_selectionStart = startPos;
    m_selectionEnd = endPos;
}

// ═══════════════════════════════════════════════════════════
// PlaceholderText 업데이트
// ═══════════════════════════════════════════════════════════

void FindReplaceWidget::updatePlaceholderText()
{
    if (!m_searchEdit)
        return;

    QStringList modes;
    if (m_caseAction && m_caseAction->isChecked())
        modes << tr("대/소문자 구분");
    if (m_wordAction && m_wordAction->isChecked())
        modes << tr("단어 일치");

    if (modes.isEmpty())
        m_searchEdit->setPlaceholderText(tr("검색"));
    else
        m_searchEdit->setPlaceholderText(modes.join(tr(", ")));
}

// ═══════════════════════════════════════════════════════════
// paintEvent (불투명 배경 보장)
// ═══════════════════════════════════════════════════════════

void FindReplaceWidget::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Window));
    painter.setPen(palette().color(QPalette::Mid));
    painter.drawRect(rect().adjusted(0,0,-1,-1));
}

bool FindReplaceWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (m_replaceMode && obj == m_searchEdit && keyEvent->key() == Qt::Key_Tab && !keyEvent->modifiers()) {
            m_replaceEdit->setFocus(Qt::TabFocusReason);
            m_replaceEdit->selectAll();
            return true;
        }
        if (m_replaceMode && obj == m_replaceEdit && (keyEvent->key() == Qt::Key_Backtab ||
            (keyEvent->key() == Qt::Key_Tab && keyEvent->modifiers() == Qt::ShiftModifier))) {
            focusSearchField();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Escape) {
            hide();
            emit closed();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (obj == m_replaceEdit) {
                m_replaceBtn->click();
                return true;
            }
            if (obj == m_searchEdit) {
                if (keyEvent->modifiers() & Qt::ShiftModifier)
                    emit findPrev();
                else
                    emit findNext();
                return true;
            }
        }
    }
    return QWidget::eventFilter(obj, event);
}


void FindReplaceWidget::SetSearchText(const QString& Text) { m_searchEdit->setText(Text); }
