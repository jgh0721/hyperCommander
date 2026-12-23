#pragma once
#include "jobProgressText.hpp"
#include <fmstyle/Glyphs.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/ProgressBar.h>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QResizeEvent>

namespace hc::ui
{
    // 단계는 굵게, 수량과 항목은 보조 글자색으로 한 줄에 그린다. 글자가 바뀌어도 배치는 움직이지 않는다.
    class JobProgressLabel final : public QWidget
    {
    public:
        explicit JobProgressLabel(QWidget* Parent) : QWidget(Parent) { setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); }
        // The place kept for the text; a narrow row may still take some of it.
        void SetPlace(int Width) { if (std::exchange(place_, Width) != Width) updateGeometry(); }
        void SetText(const QString& Stage, const QString& Detail, const QString& Separator = QStringLiteral(" · "),
            fm::style::Glyph Icon = fm::style::Glyph::None, fm::style::Token IconColor = fm::style::Token::Fg)
        {
            if (Stage == stage_ && Detail == detail_ && Separator == separator_ && Icon == icon_) return;
            stage_ = Stage; detail_ = Detail; separator_ = Separator; icon_ = Icon; iconColor_ = IconColor;
            const auto Text = detail_.isEmpty() ? stage_ : stage_ + separator_ + detail_;
            setAccessibleName(Text); setToolTip(Text); update();
        }
        QSize sizeHint() const override { return {place_, std::max(16, fontMetrics().height())}; }
        QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }
    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter Painter(this);
            const auto& Colors = fm::style::themeColorsFor(this);
            auto Area = rect();
            const bool HasIcon = icon_ != fm::style::Glyph::None;
            if (HasIcon) {
                fm::style::paintGlyph(&Painter, icon_, QRectF(Area.left(), Area.center().y() - 7.5, 16, 16), Colors[iconColor_]);
                Area.setLeft(Area.left() + 24);
            }
            const auto Draw = [&](const QString& Text, const QColor& Color, bool Bold) {
                auto Font = font(); if (Bold) Font.setWeight(QFont::DemiBold);
                Painter.setFont(Font); Painter.setPen(Color);
                const QFontMetrics Metrics(Font);
                const auto Shown = Metrics.elidedText(Text, Qt::ElideRight, std::max(0, Area.width()));
                Painter.drawText(Area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, Shown);
                Area.setLeft(Area.left() + Metrics.horizontalAdvance(Shown));
                return Shown == Text;
            };
            if (Draw(stage_, Colors[fm::style::Token::Fg], !HasIcon) && !detail_.isEmpty())
                Draw(separator_ + detail_, Colors[fm::style::Token::Fg2], false);
        }
    private:
        int place_ = 0;
        QString stage_, detail_, separator_;
        fm::style::Glyph icon_ = fm::style::Glyph::None;
        fm::style::Token iconColor_ = fm::style::Token::Fg;
    };

    // 다중 이름 변경 창 아래와 패널 상태 줄에 쓰는 진행 줄: 문구 · 막대 · 비율 (· 중지).
    class JobProgressRow final : public QWidget
    {
    public:
        // The text takes TextShare of the width, at most TextLimit, so the bar stays in place while the text changes.
        JobProgressRow(QWidget* Parent, double TextShare, int TextLimit, std::function<void()> Stop = {})
            : QWidget(Parent), textShare_(TextShare), textLimit_(TextLimit)
        {
            auto* Layout = new QHBoxLayout(this); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(Stop ? 8 : 16);
            text_ = new JobProgressLabel(this); text_->setObjectName("hc.jobProgress.text");
            bar_ = new fm::ui::ProgressBar(this); bar_->setObjectName("hc.jobProgress.bar");
            bar_->setThickness(fm::ui::ProgressBar::NormalBar); bar_->setTextVisible(false); bar_->setRange(0, 0);
            percent_ = new QLabel(this); percent_->setObjectName("hc.jobProgress.percent");
            percent_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            Layout->addWidget(text_); Layout->addWidget(bar_, 1, Qt::AlignVCenter); Layout->addWidget(percent_);
            if (Stop) {
                stop_ = new fm::ui::Button(QObject::tr("중지"), this); stop_->setObjectName("hc.jobProgress.stop");
                stop_->setCompact(true); stop_->setAutoDefault(false); stop_->setFocusPolicy(Qt::NoFocus);
                Layout->addWidget(stop_);
                QObject::connect(stop_, &QPushButton::clicked, this, [Stop = std::move(Stop)] { Stop(); });
            }
            fitText();
        }
        QPushButton* StopButton() const { return stop_; }
        void SetLine(const jobs::JobProgressLine& Line)
        {
            using State = jobs::JobProgressLine::State;
            text_->SetText(Line.stage_, Line.detail_);
            bar_->show(); percent_->show(); if (stop_) { stop_->show(); stop_->setEnabled(Line.cancellable_); }
            bar_->setState(Line.state_ == State::Paused ? fm::ui::ProgressBar::Paused
                : Line.state_ == State::Error ? fm::ui::ProgressBar::Error : fm::ui::ProgressBar::Normal);
            // A paused job of unknown length stands still.
            const bool Unknown = !Line.fraction_ && Line.state_ == State::Running;
            if (bar_->maximum() != (Unknown ? 0 : 1000)) bar_->setRange(0, Unknown ? 0 : 1000);
            if (!Unknown) bar_->setValue(int(1000 * Line.fraction_.value_or(0)));
            percent_->setText(Line.PercentText());
            bar_->setAccessibleName(Line.Text() + QStringLiteral(" · ") + percent_->text());
            fitText();
        }
        // The result replaces the bar: the whole width belongs to the sentence.
        void SetResult(bool Success, const QString& Text, const QString& Detail)
        {
            using fm::style::Glyph; using fm::style::Token;
            text_->SetText(Text, Detail, QStringLiteral(" "), Success ? Glyph::Check : Glyph::Warning, Success ? Token::Ok : Token::Danger);
            bar_->hide(); percent_->hide(); if (stop_) stop_->hide();
            fitText();
        }
        QString Text() const { return text_->accessibleName(); }
    protected:
        void resizeEvent(QResizeEvent* Event) override { QWidget::resizeEvent(Event); fitText(); }
        void changeEvent(QEvent* Event) override
        { QWidget::changeEvent(Event); if (Event->type() == QEvent::FontChange || Event->type() == QEvent::StyleChange) fitText(); }
    private:
        void fitText()
        {
            if (!percent_) return;
            auto Font = font(); Font.setWeight(QFont::DemiBold); if (percent_->font() != Font) percent_->setFont(Font);
            percent_->setFixedWidth(QFontMetrics(Font).horizontalAdvance(QStringLiteral("100%")) + 4);
            text_->SetPlace(bar_->isHidden() ? 0 : std::min(textLimit_, int(width() * textShare_)));
        }
        double textShare_;
        int textLimit_;
        JobProgressLabel* text_ = nullptr;
        fm::ui::ProgressBar* bar_ = nullptr;
        QLabel* percent_ = nullptr;
        fm::ui::Button* stop_ = nullptr;
    };
}
