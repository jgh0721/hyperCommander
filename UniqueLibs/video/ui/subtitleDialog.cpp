#include "stdafx.h"
#include "subtitleDialog.hpp"

/// 모듈
#include "videoCommands.hpp"
#include "videoControls.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtDialogCaption.hpp"
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/DialogHeader.h>
#include <fmstyle/StylePaint.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{
    class SubtitleBand final : public QWidget
    {
      public:
        explicit SubtitleBand(bool Header) : header_(Header) {}
        void paintEvent(QPaintEvent *) override
        {
            using fm::style::Token;
            const auto &Colors = fm::style::themeColorsFor(this);
            QPainter Painter(this);
            Painter.fillRect(rect(), Colors[header_ ? Token::Surface : Token::Foot]);
            if (header_)
            {
                Painter.setRenderHint(QPainter::Antialiasing);
                Painter.setPen(Qt::NoPen);
                Painter.setBrush(Colors[Token::AccentSoft]);
                Painter.drawRoundedRect(16, 16, 32, 32, 6, 6);
                VideoGlyph(Painter, "subtitle", QRectF(24, 24, 16, 16), Colors[Token::AccentFg]);
            }
            Painter.fillRect(0, header_ ? height() - 1 : 0, width(), 1, Colors[Token::Line]);
        }

      private:
        bool header_;
    };
    class SubtitleSlider final : public QSlider
    {
      public:
        SubtitleSlider() : QSlider(Qt::Horizontal) {}

      protected:
        void paintEvent(QPaintEvent *) override
        {
            using fm::style::Token;
            const auto &T = fm::style::themeColorsFor(this);
            QPainter P(this);
            P.setRenderHint(QPainter::Antialiasing);
            int X = QStyle::sliderPositionFromValue(minimum(), maximum(), value(), width());
            int Y = height() / 2;
            P.setPen(Qt::NoPen);
            P.setBrush(T[Token::Line]);
            P.drawRoundedRect(0, Y - 2, width(), 4, 2, 2);
            P.setBrush(T[Token::Accent]);
            P.drawRoundedRect(0, Y - 2, X, 4, 2, 2);
            X = qBound(8, X, qMax(8, width() - 8));
            P.setBrush(T[Token::Surface]);
            P.drawEllipse(QPoint(X, Y), 8, 8);
            P.setBrush(T[Token::Accent]);
            P.drawEllipse(QPoint(X, Y), 6, 6);
            if (hasFocus() || underMouse())
            {
                P.setBrush(Qt::NoBrush);
                P.setPen(T[Token::Accent]);
                P.drawEllipse(QPoint(X, Y), 10, 10);
            }
        }
        void mousePressEvent(QMouseEvent *E) override
        {
            if (E->button() != Qt::LeftButton)
            {
                E->ignore();
                return;
            }
            setSliderDown(true);
            mouseMoveEvent(E);
        }
        void mouseMoveEvent(QMouseEvent *E) override
        {
            if (isSliderDown())
                setSliderPosition(
                    QStyle::sliderValueFromPosition(minimum(), maximum(), qRound(E->position().x()), width()));
        }
        void mouseReleaseEvent(QMouseEvent *E) override
        {
            if (E->button() == Qt::LeftButton)
                setSliderDown(false);
        }
    };
    class SubtitleChoice final : public fm::ui::Button
    {
      public:
        using fm::ui::Button::Button;

      protected:
        void paintEvent(QPaintEvent *E) override
        {
            if (!isChecked())
            {
                fm::ui::Button::paintEvent(E);
                return;
            }
            using fm::style::Token;
            const auto &T = fm::style::themeColorsFor(this);
            QPainter P(this);
            P.setRenderHint(QPainter::Antialiasing);
            P.setPen(T[hasFocus() ? Token::Accent : Token::BtnLine]);
            P.setBrush(T[Token::AccentSoft]);
            P.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 6, 6);
            if (isDown() || underMouse())
                P.fillRect(rect().adjusted(2, 2, -2, -2), VideoHover(this));
            int X = (width() - fontMetrics().horizontalAdvance(text()) - (icon().isNull() ? 0 : 24)) / 2;
            if (!icon().isNull())
            {
                icon().paint(&P, X, (height() - 16) / 2, 16, 16);
                X += 24;
            }
            P.setPen(T[Token::Fg]);
            P.drawText(rect().adjusted(X, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
        }
    };
    class SubtitleSample final : public QWidget
    {
      public:
        QJsonObject values_;
        QImage frame_;
        void paintEvent(QPaintEvent *) override
        {
            QPainter P(this);
            P.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            QPainterPath Box;
            Box.addRoundedRect(rect(), 6, 6);
            P.setClipPath(Box);
            P.fillRect(rect(), QColor("#0F0F0D"));
            if (!frame_.isNull())
            {
                QRect Target({}, frame_.size().scaled(size(), Qt::KeepAspectRatioByExpanding));
                Target.moveCenter(rect().center());
                P.drawImage(Target, frame_);
            }
            auto S = VideoSubtitleStyle(values_);
            QFont Font(S.font_);
            Font.setBold(S.bold_);
            Font.setPixelSize(qRound(.22 * values_["size"].toInt(100)));
            QString Text = tr("해가 기울면 골짜기부터 어두워집니다.");
            QTextLayout Layout(Text, Font);
            Layout.beginLayout();
            QList<QTextLine> Lines;
            qreal H = 0;
            while (true)
            {
                auto Line = Layout.createLine();
                if (!Line.isValid())
                    break;
                Line.setLineWidth(qMax(20, width() - 48));
                H += Line.height();
                Lines << Line;
            }
            Layout.endLayout();
            auto Y = qMax(0., height() - values_["bottom"].toInt(6) * 2.4 - 8 - H);
            const int Outline = values_["outline"].toInt(2);
            for (auto Line : Lines)
            {
                QPointF Origin((width() - Line.naturalTextWidth()) / 2, Y + Line.ascent());
                QPainterPath Path;
                Path.addText(Origin, Font, Text.mid(Line.textStart(), Line.textLength()));
                P.setPen(Qt::NoPen);
                P.setBrush(QColor(S.background_));
                P.drawRoundedRect(Path.boundingRect().adjusted(-8, -4, 8, 4), 4, 4);
                if (Outline)
                    P.strokePath(Path, QPen(Qt::black, Outline * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                P.fillPath(Path, QColor(S.color_));
                Y += Line.height();
            }
        }
    };
    SubtitleDialog::SubtitleDialog(const QJsonObject &Current, IVideoSession *Session, QWidget *Parent)
        : QDialog(Parent), initial_(Current), values_(Current), session_(Session)
    {
        setObjectName("video.subtitleDialog");
        setWindowTitle(tr("자막 설정"));
        resize(720, 896);
        auto Root = new QVBoxLayout(this);
        Root->setContentsMargins(1, 1, 1, 1);
        Root->setSpacing(0);
        auto Header = new SubtitleBand(true);
        auto Heading = new QHBoxLayout(Header);
        Heading->setContentsMargins(64, 16, hc::ui::DialogCaption::kButtonWidth, 16);
        auto Head = new fm::ui::DialogHeader;
        Head->setGlyph(fm::ui::glyph::None);
        Head->setTitle(windowTitle());
        Head->setSubtitle(tr("바꾸면 재생 중인 영상에 바로 보입니다"));
        Heading->addWidget(Head);
        Root->addWidget(Header);
        hc::ui::DialogCaption::Attach(this, Header, false);
        if (auto Close = findChild<QToolButton *>("hc.dialog.close"))
            Close->setFixedSize(42, 48);
        BindVideoStyle(this, [this] { updateCloseIcon(); });
        auto Scroll = new QScrollArea;
        Scroll->setWidgetResizable(true);
        Scroll->setFrameShape(QFrame::NoFrame);
        Root->addWidget(Scroll, 1);
        auto Body = new QWidget;
        Scroll->setWidget(Body);
        auto Rows = new QVBoxLayout(Body);
        Rows->setContentsMargins(16, 16, 16, 16);
        Rows->setSpacing(16);
        auto Sample = new SubtitleSample;
        preview_ = Sample;
        Sample->setFixedHeight(288);
        Rows->addWidget(Sample);
        if (Session)
        {
            const auto Token = NextImageToken();
            connect(Session, &IVideoSession::SceneReady, this, [Sample, Token](qint64 Id, const QImage &Image) {
                if (Token == Id)
                {
                    Sample->frame_ = Image.scaled(1440, 896, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    Sample->update();
                }
            });
            Session->CaptureScene(false, Token);
            connect(this, &QDialog::rejected, this, [this, Current] {
                if (session_)
                    session_->SetSubtitleStyle(VideoSubtitleStyle(Current));
            });
        }
        auto Form = new QFormLayout;
        Form->setVerticalSpacing(16);
        Form->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
        Form->setHorizontalSpacing(24);
        Form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        Form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        Rows->addLayout(Form);

        auto Label = [&](const QString &Text) {
            auto L = VideoSecondaryLabel(Text);
            L->setMinimumWidth(120);
            L->setFixedHeight(32);
            return L;
        };
        auto Hint = [&](const QString &Text) {
            auto L = new fm::ui::Label(Text, fm::ui::Label::Help);
            L->setWordWrap(true);
            L->setMinimumHeight(16);
            return L;
        };
        auto Font = new VideoChoice;
        // The Windows font database may expose only the English family alias.
        const auto LocalName = [](const QString &Name) {
            return Name == "Malgun Gothic" ? QStringLiteral("맑은 고딕") : Name;
        };
        QStringList Families;
        for (const auto &Family : QFontDatabase::families())
            Families << LocalName(Family);
        Families.removeDuplicates();
        auto AddFamily = [Font](const QString &Family) {
            Font->addItem(tr("%1 · 보통").arg(Family), Family);
            Font->addItem(tr("%1 · 굵게").arg(Family), Family);
        };
        for (const auto &Family : Families)
            AddFamily(Family);
        Font->setAccessibleName(tr("글꼴"));
        Font->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        Form->addRow(Label(tr("글꼴")), Font);
        connect(Font, &QComboBox::currentIndexChanged, this, [this, Font](int Index) {
            values_["font"] = Font->currentData().toString();
            values_["bold"] = bool(Index % 2);
            apply();
        });
        auto Check = [this](QCheckBox *C, QString Key) {
            connect(C, &QCheckBox::toggled, this, [this, Key](bool On) {
                values_[Key] = On;
                apply();
            });
        };

        QList<std::function<void(const QJsonObject &)>> Loaders;
        auto Slider = [&](QString Title, QString Key, int Min, int Max, int Default, QString Unit) {
            auto Row = new QHBoxLayout;
            Row->setSpacing(0);
            auto S = new SubtitleSlider;
            S->setObjectName("video.subtitle." + Key);
            S->setRange(Min, Max);
            S->setMinimumHeight(32);
            S->setAccessibleName(Title);
            auto Value = VideoSecondaryLabel();
            Value->setFixedWidth(72);
            Value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            Row->addWidget(S, 1);
            Row->addWidget(Value);
            Form->addRow(Label(Title), Row);
            connect(S, &QSlider::valueChanged, this, [this, Value, Unit, Key](int N) {
                Value->setText(QString::number(N) + Unit);
                values_[Key] = N;
                apply();
            });
            Loaders << [=](const QJsonObject &J) {
                QSignalBlocker B(S);
                S->setValue(J[Key].toInt(Default));
                Value->setText(QString::number(S->value()) + Unit);
            };
        };
        Slider(tr("크기"), "size", 50, 200, 100, "%");
        Slider(tr("아래쪽 간격"), "bottom", 0, 40, 6, "%");
        Slider(tr("테두리"), "outline", 0, 4, 2, "px");
        auto Choices = [&](QString Title, QString Key, QStringList Texts, QStringList Values) {
            auto Row = new QHBoxLayout;
            Row->setSpacing(8);
            auto Group = new QButtonGroup(this);
            for (int I = 0; I < Values.size(); ++I)
            {
                auto B = new SubtitleChoice(Texts[I]);
                BindVideoStyle(B, [B, Padding = Key == "color" ? 58 : 34] {
                    B->setFixedWidth(Padding + QFontMetrics(QApplication::font()).horizontalAdvance(B->text()));
                });
                B->setCheckable(true);
                Group->addButton(B, I);
                Row->addWidget(B);
                if (Key == "color")
                {
                    BindVideoStyle(B, [B, Fill = QColor(Values[I])] {
                        QPixmap Dot(16, 16);
                        Dot.fill(Qt::transparent);
                        QPainter P(&Dot);
                        P.setRenderHint(QPainter::Antialiasing);
                        P.setBrush(Fill);
                        P.setPen(fm::style::themeColorsFor(B)[fm::style::Token::BtnLine]);
                        P.drawEllipse(QRectF(.5, .5, 15, 15));
                        P.end();
                        B->setIcon(Dot);
                    });
                }
            }
            Row->addStretch();
            Form->addRow(Label(Title), Row);
            connect(Group, &QButtonGroup::idClicked, this, [this, Values, Key](int Id) {
                values_[Key] = Values[Id];
                apply();
            });
            Loaders << [=](const QJsonObject &J) {
                Group->button(qMax(0, int(Values.indexOf(J[Key].toString().toUpper()))))->setChecked(true);
            };
        };
        Choices(tr("글자색"), "color", {tr("흰색"), tr("노란색"), tr("하늘색")}, {"#FFFFFF", "#F8E08E", "#BFE3FF"});
        Choices(tr("배경"), "background", {tr("없음"), tr("반투명 검정")}, {"#00000000", "#99000000"});
        auto Encoding = new VideoChoice;
        Encoding->setAccessibleName(tr("문자 인코딩"));
        Encoding->addItem(tr("자동 감지"), "auto");
        if (Session)
        {
            auto Detected = [this, Encoding] {
                if (!session_)
                    return;
                const auto &Name = session_->Snapshot().subtitleEncoding_;
                Encoding->setItemText(0, Name.isEmpty() ? tr("자동 감지") : tr("자동 감지 · 지금 %1").arg(Name));
            };
            Detected();
            connect(Session, &IVideoSession::SnapshotChanged, Encoding, Detected);
        }
        for (auto Name : {"UTF-8", "CP949", "Shift_JIS", "GB18030", "UTF-16LE", "UTF-16BE"})
            Encoding->addItem(Name, Name);
        connect(Encoding, &QComboBox::currentIndexChanged, this, [this, Encoding] {
            values_["encoding"] = Encoding->currentData().toString();
            apply();
        });
        auto ERow = new QVBoxLayout;
        ERow->setSpacing(4);
        ERow->addWidget(Encoding);
        ERow->addWidget(Hint(tr("SMI · SRT 글자가 깨질 때만 바꿉니다.")));
        Form->addRow(Label(tr("문자 인코딩")), ERow);
        auto Native = new QCheckBox(tr("ASS 자막은 파일에 정한 모양 그대로 표시"));
        Native->setFixedHeight(20);
        Check(Native, "assNative");
        auto ARow = new QVBoxLayout;
        ARow->setSpacing(4);
        ARow->addWidget(Native);
        auto BitmapHint = Hint(tr("그림 자막(PGS · VobSub)은 크기와 위치만 바뀝니다."));
        BitmapHint->setContentsMargins(24, 0, 0, 0);
        ARow->addWidget(BitmapHint);
        ARow->addStretch();
        Form->addRow(QString(), ARow);
        Rows->addStretch();
        auto Load = [=, this](QJsonObject J) {
            values_ = J;
            auto Style = VideoSubtitleStyle(J);
            QSignalBlocker A(Font), C(Encoding), D(Native);
            auto Family = LocalName(Style.font_);
            if (Font->findData(Family) < 0)
                AddFamily(Family);
            Font->setCurrentIndex(Font->findData(Family) + int(Style.bold_));
            Encoding->setCurrentIndex(qMax(0, Encoding->findData(Style.encoding_)));
            Native->setChecked(Style.assNative_);
            for (auto &F : Loaders)
                F(J);
            Sample->values_ = J;
            Sample->update();
        };
        Load(Current);
        auto Footer = new SubtitleBand(false);
        auto Buttons = new QHBoxLayout(Footer);
        Buttons->setSpacing(8);
        Buttons->setContentsMargins(16, 17, 16, 15);
        Root->addWidget(Footer);
        auto Reset = new fm::ui::Button(tr("기본값으로"));
        auto Cancel = new fm::ui::Button(tr("취소(&C)"));
        auto Ok = new fm::ui::Button(tr("확인(&O)"));
        Reset->setFixedWidth(109);
        Cancel->setFixedWidth(82);
        Ok->setFixedWidth(85);
        Ok->setRole(fm::ui::Button::Primary);
        Ok->setDefault(true);
        Buttons->addWidget(Reset);
        Buttons->addStretch();
        Buttons->addWidget(Cancel);
        Buttons->addWidget(Ok);
        connect(Reset, &QPushButton::clicked, this, [this, Load] {
            auto ResetValues = initial_;
            const auto Defaults = hc::defaults::VideoPlayer().value("subtitle").toObject();
            for (auto It = ResetValues.begin(); It != ResetValues.end(); ++It)
                if (Defaults.contains(It.key())) It.value() = Defaults.value(It.key());
            Load(ResetValues);
            apply();
        });
        connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(Ok, &QPushButton::clicked, this, &QDialog::accept);
    }
    void SubtitleDialog::changeEvent(QEvent *Event)
    {
        QDialog::changeEvent(Event);
        // DialogCaption refreshes the standard button during activation.
        if (Event->type() == QEvent::ActivationChange)
            updateCloseIcon();
    }
    void SubtitleDialog::updateCloseIcon()
    {
        if (auto Close = findChild<QToolButton *>("hc.dialog.close"))
        {
            using fm::style::Token;
            const auto &T = fm::style::themeColorsFor(this);
            Close->setIconSize({16, 16});
            Close->setIcon(VideoGlyphIcon("close", T[Token::Fg], T[Token::OnDanger]));
        }
    }
    QJsonObject SubtitleDialog::Changes(const QJsonObject &Initial, const QJsonObject &Current)
    {
        QJsonObject Result;
        for (auto It = Current.constBegin(); It != Current.constEnd(); ++It)
            if (Initial.value(It.key()) != It.value()) Result.insert(It.key(), It.value());
        return Result;
    }

    QJsonObject SubtitleDialog::Merged(QJsonObject Base, const QJsonObject &Changes)
    {
        for (auto It = Changes.constBegin(); It != Changes.constEnd(); ++It)
            Base.insert(It.key(), It.value());
        return Base;
    }

    void SubtitleDialog::apply()
    {
        static_cast<SubtitleSample *>(preview_)->values_ = values_;
        preview_->update();
        if (session_)
            session_->SetSubtitleStyle(VideoSubtitleStyle(values_));
    }
} // namespace hc::video
