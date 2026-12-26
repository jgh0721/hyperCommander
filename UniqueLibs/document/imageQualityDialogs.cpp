#include "stdafx.h"
#include "imageQualityDialogs.hpp"
/// 모듈
#include "UniqueLibs/qtDialogFrame.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "imageQualityMenus.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        constexpr QSize SampleSize{380, 220}; // 견본 하나의 크기( DIP ). 화면 화소를 2배로 키워 그린다.
        constexpr int SampleZoom = 2;
    }
    class ImageQualityCompareDialog::Sample final : public QWidget
    {
    public:
        Sample(const QString& Id, const QString& Title, const QImage& Image, QWidget* Parent) : QWidget(Parent), id_(Id), image_(Image)
        {
            setObjectName(QStringLiteral("imageCompare.") + Id);
            setAccessibleName(Title + QStringLiteral(". ") + ImageFilterDescription(Id));
            setFocusPolicy(Qt::StrongFocus);
            setCursor(Qt::PointingHandCursor);
            title_ = Title;
            const QFontMetrics Metrics(font());
            setFixedSize(SampleSize.width() + 8, SampleSize.height() + 2 * Metrics.height() + 20);
        }
        void SetCurrent(bool Current) { current_ = Current; update(); }
        const QString id_;
        std::function<void(bool)> chosen_;
    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter Painter(this);
            const QRect Picture(QPoint(4, 4), SampleSize);
            Painter.fillRect(Picture, palette().color(QPalette::AlternateBase));
            // 필터의 차이는 화소에 있다. 키울 때 다시 섞지 않는다.
            const auto Pixels = SampleSize * devicePixelRatioF() / SampleZoom;
            QRect Part(QPoint(), Pixels.boundedTo(image_.size()));
            Part.moveCenter(image_.rect().center());
            const QSizeF Shown = QSizeF(Part.size()) * SampleZoom / devicePixelRatioF();
            Painter.drawImage(QRectF(QPointF(Picture.center()) - QPointF(Shown.width() / 2, Shown.height() / 2) + QPointF(.5, .5), Shown), image_, Part);
            if (current_) {
                Painter.setPen(QPen(palette().color(QPalette::Highlight), 3));
                Painter.drawRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5));
            } else {
                Painter.setPen(palette().color(QPalette::Mid));
                Painter.drawRect(Picture.adjusted(-1, -1, 0, 0));
            }
            auto Bold = font();
            Bold.setWeight(QFont::DemiBold);
            const int Line = fontMetrics().height();
            QRect Text(12, Picture.bottom() + 6, width() - 24, Line);
            Painter.setPen(palette().color(QPalette::WindowText));
            Painter.setFont(Bold);
            Painter.drawText(Text, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(Bold).elidedText(title_, Qt::ElideRight, Text.width()));
            Painter.setFont(font());
            Painter.setPen(palette().color(QPalette::PlaceholderText));
            Text.translate(0, Line + 2);
            Painter.drawText(Text, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(ImageFilterDescription(id_), Qt::ElideRight, Text.width()));
            if (hasFocus()) {
                QStyleOptionFocusRect Option;
                Option.initFrom(this);
                Option.rect = rect().adjusted(3, 3, -3, -3);
                style()->drawPrimitive(QStyle::PE_FrameFocusRect, &Option, &Painter, this);
            }
        }
        void mousePressEvent(QMouseEvent* Event) override { if (Event->button() == Qt::LeftButton && chosen_) chosen_(false); }
        void mouseDoubleClickEvent(QMouseEvent* Event) override { if (Event->button() == Qt::LeftButton && chosen_) chosen_(true); }
        void keyPressEvent(QKeyEvent* Event) override
        {
            if (Event->key() == Qt::Key_Space && chosen_) chosen_(false);
            else if ((Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) && chosen_) chosen_(true);
            else QWidget::keyPressEvent(Event);
        }
    private:
        QImage image_;
        QString title_;
        bool current_ = false;
    };
    QImage ImageQualityCompareDialog::Render(const QImage& Source, QSizeF Scale, const QString& Id)
    {
        ImageRenderRequest Request;
        Request.source_ = Source;
        Request.sourceRect_ = Source.rect();
        Request.filter_ = Id;
        Request.outputSize_ = QSize(qMax(1, qRound(Source.width() * Scale.width())), qMax(1, qRound(Source.height() * Scale.height())));
        Request.tile_ = QRect(QPoint(), Request.outputSize_);
        Request.sourceToOutput_.scale(double(Request.outputSize_.width()) / Source.width(), double(Request.outputSize_.height()) / Source.height());
        return ResampleImage(Request).image_;
    }
    ImageQualityCompareDialog::ImageQualityCompareDialog(const QImage& Source, QSizeF Scale, const QString& Current, QWidget* Parent)
        : QDialog(Parent), filter_(Current.isEmpty() ? QStringLiteral("auto") : Current)
    {
        setObjectName("imageQualityCompare");
        setWindowTitle(tr("보기 품질 비교"));
        auto* Layout = new QVBoxLayout(this);
        auto* Grid = new QGridLayout;
        Grid->setSpacing(12);
        Layout->addLayout(Grid);
        auto Ids = CommonImageFilters();
        // 고급 필터를 쓰고 있으면 그것도 함께 견준다.
        if (!Ids.contains(filter_)) Ids.append(filter_);
        for (int Index = 0; Index < Ids.size(); ++Index) {
            const auto Id = Ids[Index];
            auto Title = ImageFilterName(Id);
            if (Id == QLatin1String("auto"))
                Title += QStringLiteral(" · ") + ImageFilterRegistry::Resolve(Id, QTransform::fromScale(Scale.width(), Scale.height()), Source.size()).label_;
            auto* Item = new Sample(Id, Title, Render(Source, Scale, Id), this);
            Item->SetCurrent(Id == filter_);
            Item->chosen_ = [this, Id](bool Accept) { choose(Id); if (Accept) accept(); };
            samples_.append(Item);
            Grid->addWidget(Item, Index / 2, Index % 2);
        }
        auto* Note = new QLabel(tr("화면 가운데에 보이는 부분을 2배로 키워 보여 줍니다. 저장 결과에는 영향이 없습니다."), this);
        Note->setWordWrap(true);
        Layout->addWidget(Note);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("이 품질로 보기(&O)"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소(&C)"));
        connect(Buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(Buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        Layout->addWidget(Buttons);
        hc::ui::ApplyDialogFrame(this, Buttons, {{}, tr("보고 있는 그림의 같은 부분을 보기 품질마다 나란히 견줍니다."), fm::ui::glyph::Image});
        for (auto* Item : samples_) if (Item->id_ == filter_) Item->setFocus();
    }
    void ImageQualityCompareDialog::choose(const QString& Id)
    {
        filter_ = Id;
        for (auto* Item : samples_) Item->SetCurrent(Item->id_ == Id);
    }

    bool SaveImageAdjustmentAs(QWidget* Parent, const ImageAdjustment& Value)
    {
        const auto Title = QObject::tr("보정 모음에 저장");
        QString Name;
        for (;;) {
            bool Ok = false;
            Name = hc::ui::InputDialog::getText(Parent, Title, QObject::tr("이름"), QLineEdit::Normal, Name, &Ok).trimmed();
            if (!Ok) return false;
            if (Name.isEmpty()) continue;
            const auto Presets = ImageAdjustmentPresets();
            const auto Same = std::find_if(Presets.cbegin(), Presets.cend(), [&](const auto& Preset) { return Preset.name_ == Name; });
            if (Same == Presets.cend()) break;
            if (Same->builtIn_) {
                hc::ui::MessageDialog::information(Parent, Title, QObject::tr("‘%1’은(는) 처음부터 들어 있는 모음입니다. 다른 이름을 쓰십시오.").arg(Name));
                continue;
            }
            if (hc::ui::MessageDialog::question(Parent, Title, QObject::tr("‘%1’이(가) 이미 있습니다. 지금 값으로 바꿀까요?").arg(Name)) == QMessageBox::Yes) break;
        }
        SaveImageAdjustmentPreset(Name, Value);
        return true;
    }
    ImageAdjustmentPresetDialog::ImageAdjustmentPresetDialog(QWidget* Parent) : QDialog(Parent)
    {
        setObjectName("imageAdjustmentPresets");
        setWindowTitle(tr("보정 모음 관리"));
        auto* Layout = new QVBoxLayout(this);
        auto* Row = new QHBoxLayout;
        list_ = new QListWidget(this);
        list_->setObjectName("imageAdjustmentPresets.list");
        list_->setAccessibleName(tr("저장한 보정 모음"));
        list_->setMinimumSize(300, 180);
        Row->addWidget(list_, 1);
        auto* Side = new QVBoxLayout;
        rename_ = new QPushButton(tr("이름 바꾸기…"), this);
        rename_->setObjectName("imageAdjustmentPresets.rename");
        erase_ = new QPushButton(tr("지우기"), this);
        erase_->setObjectName("imageAdjustmentPresets.erase");
        for (auto* Button : {rename_, erase_}) { Button->setAutoDefault(false); Side->addWidget(Button); }
        Side->addStretch();
        Row->addLayout(Side);
        Layout->addLayout(Row);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        Buttons->button(QDialogButtonBox::Close)->setText(tr("닫기(&C)"));
        connect(Buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        Layout->addWidget(Buttons);
        connect(rename_, &QPushButton::clicked, this, &ImageAdjustmentPresetDialog::rename);
        connect(erase_, &QPushButton::clicked, this, &ImageAdjustmentPresetDialog::erase);
        connect(list_, &QListWidget::itemActivated, this, &ImageAdjustmentPresetDialog::rename);
        hc::ui::ApplyDialogFrame(this, Buttons, {{}, tr("직접 저장한 보정 모음의 이름을 바꾸거나 지웁니다."), fm::ui::glyph::Image});
        fill(0);
    }
    void ImageAdjustmentPresetDialog::fill(int Row)
    {
        list_->clear();
        for (const auto& Preset : ImageAdjustmentPresets()) if (!Preset.builtIn_) list_->addItem(Preset.name_);
        const bool Any = list_->count() > 0;
        rename_->setEnabled(Any);
        erase_->setEnabled(Any);
        if (Any) { list_->setCurrentRow(qBound(0, Row, list_->count() - 1)); return; }
        auto* Empty = new QListWidgetItem(tr("저장한 보정 모음이 없습니다."), list_);
        Empty->setFlags(Qt::NoItemFlags);
    }
    void ImageAdjustmentPresetDialog::rename()
    {
        const auto* Item = list_->currentItem();
        if (!Item || !rename_->isEnabled()) return;
        const auto Before = Item->text();
        const int Row = list_->currentRow();
        bool Ok = false;
        const auto Name = hc::ui::InputDialog::getText(this, tr("이름 바꾸기"), tr("이름"), QLineEdit::Normal, Before, &Ok).trimmed();
        if (!Ok || Name.isEmpty() || Name == Before) return;
        auto Presets = ImageAdjustmentPresets();
        if (std::any_of(Presets.cbegin(), Presets.cend(), [&](const auto& Preset) { return Preset.name_ == Name; })) {
            hc::ui::MessageDialog::information(this, tr("이름 바꾸기"), tr("‘%1’이(가) 이미 있습니다.").arg(Name));
            return;
        }
        for (auto& Preset : Presets) if (!Preset.builtIn_ && Preset.name_ == Before) Preset.name_ = Name;
        SetUserImageAdjustmentPresets(Presets);
        fill(Row);
    }
    void ImageAdjustmentPresetDialog::erase()
    {
        const auto* Item = list_->currentItem();
        if (!Item || !erase_->isEnabled()) return;
        const auto Name = Item->text();
        const int Row = list_->currentRow();
        if (hc::ui::MessageDialog::question(this, tr("지우기"), tr("보정 모음 ‘%1’을(를) 지울까요?").arg(Name)) != QMessageBox::Yes) return;
        auto Presets = ImageAdjustmentPresets();
        Presets.removeIf([&](const auto& Preset) { return !Preset.builtIn_ && Preset.name_ == Name; });
        SetUserImageAdjustmentPresets(Presets);
        fill(Row);
    }
}
