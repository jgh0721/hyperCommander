#include "stdafx.h"
#include "imageQualityPanel.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "core/ToolbarIcons.h"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/Switch.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QStylePainter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        // 누르고 있는 동안만 원본을 보여 주고, 이보다 짧게 누르면 '원본' 이 그대로 골라진다.
        constexpr int HoldMs = 350;
        constexpr char CustomPreset[] = "*custom";

        QLabel* Heading(const QString& Text, QWidget* Parent)
        {
            auto* Label = new QLabel(Text, Parent);
            auto Font = Label->font();
            Font.setWeight(QFont::DemiBold);
            Label->setFont(Font);
            return Label;
        }
        QLabel* Hint(const QString& Text, QWidget* Parent)
        {
            auto* Label = new QLabel(Text, Parent);
            auto Font = Label->font();
            if (Font.pixelSize() > 0) Font.setPixelSize(qMax(11, Font.pixelSize() - 2));
            else Font.setPointSizeF(qMax(8., Font.pointSizeF() - 1.5));
            Label->setFont(Font);
            Label->setForegroundRole(QPalette::PlaceholderText);
            return Label;
        }
        QFrame* Separator(QWidget* Parent)
        {
            auto* Line = new QFrame(Parent);
            Line->setFrameShape(QFrame::HLine);
            Line->setFrameShadow(QFrame::Plain);
            Line->setForegroundRole(QPalette::Mid);
            Line->setFixedHeight(1);
            return Line;
        }
        QToolButton* SmallTool(const QString& Icon, const QString& Tip, QWidget* Parent)
        {
            auto* Button = new QToolButton(Parent);
            if (!Icon.isEmpty()) Button->setIcon(ToolbarIcons::iconByName(Icon));
            Button->setAutoRaise(true);
            Button->setToolTip(Tip);
            Button->setAccessibleName(Tip);
            Button->setFocusPolicy(Qt::TabFocus);
            return Button;
        }
    }

    // 이름 · 되돌리기 · 숫자 칸 아래에 막대와 양 끝의 뜻. 감마는 1.00 이 가운데에 오도록 5^( 막대 / 100 ) 으로 바꾼다.
    class ImageQualityPanel::ValueRow final : public QWidget
    {
    public:
        ValueRow(double ImageAdjustment::*Member, const QString& Name, const QString& Label, QWidget* Parent) : QWidget(Parent), member_(Member)
        {
            const ImageAdjustment Initial;
            initial_ = Initial.*Member;
            const bool Gamma = Member == &ImageAdjustment::gamma_, Radius = Member == &ImageAdjustment::radius_;
            const auto Limits = [&]() -> std::pair<double, double> {
                ImageAdjustment Low, High;
                Low.*Member = -1e6; High.*Member = 1e6;
                return {Low.Bounded().*Member, High.Bounded().*Member};
            }();
            setObjectName(QStringLiteral("imageAdjustment.") + Name);
            auto* Layout = new QVBoxLayout(this);
            Layout->setContentsMargins(0, 0, 0, 0);
            Layout->setSpacing(2);
            auto* Top = new QHBoxLayout;
            Top->setSpacing(4);
            label_ = new QLabel(Label, this);
            label_->setToolTip(tr("두 번 누르면 처음 값으로 돌아갑니다."));
            label_->installEventFilter(this);
            reset_ = SmallTool(QStringLiteral("reset"), tr("%1 처음 값으로").arg(Label), this);
            reset_->setObjectName(QStringLiteral("imageAdjustment.") + Name + QStringLiteral(".reset"));
            auto Keep = reset_->sizePolicy();
            Keep.setRetainSizeWhenHidden(true);
            reset_->setSizePolicy(Keep);
            number_ = new QDoubleSpinBox(this);
            number_->setObjectName(QStringLiteral("imageAdjustment.") + Name + QStringLiteral(".value"));
            number_->setAccessibleName(tr("%1 값").arg(Label));
            number_->setDecimals(Gamma ? 2 : Radius ? 1 : 0);
            number_->setSingleStep(Gamma ? .05 : Radius ? .1 : 1);
            number_->setRange(Limits.first, Limits.second);
            number_->setKeyboardTracking(false);
            number_->setButtonSymbols(QAbstractSpinBox::NoButtons);
            number_->setAlignment(Qt::AlignRight);
            number_->setFixedWidth(64);
            Top->addWidget(label_);
            Top->addStretch();
            Top->addWidget(reset_);
            Top->addWidget(number_);
            Layout->addLayout(Top);
            slider_ = new QSlider(Qt::Horizontal, this);
            slider_->setObjectName(QStringLiteral("imageAdjustment.") + Name + QStringLiteral(".slider"));
            slider_->setAccessibleName(Label);
            slider_->setRange(toSlider(Limits.first), toSlider(Limits.second));
            slider_->setPageStep(10);
            // 마우스로 움직인 뒤에도 쪽 넘기기 키는 그림에 남는다.
            slider_->setFocusPolicy(Qt::TabFocus);
            label_->setBuddy(slider_);
            Layout->addWidget(slider_);
            auto* Ends = new QHBoxLayout;
            const auto Texts = Member == &ImageAdjustment::sharpness_ ? QStringList{tr("0 끔"), {}, tr("100 강하게")}
                : Gamma ? QStringList{tr("0.20 어둡게"), QStringLiteral("1.00"), tr("밝게 5.00")}
                : Radius ? QStringList{tr("0.5 가는 선"), {}, tr("3.0 굵은 윤곽")}
                : Member == &ImageAdjustment::threshold_ ? QStringList{tr("0 모두"), {}, tr("20 큰 차이만")}
                : QStringList{QStringLiteral("−100"), QStringLiteral("0"), QStringLiteral("+100")};
            for (int Index = 0; Index < Texts.size(); ++Index) {
                auto* End = Hint(Texts[Index], this);
                End->setAlignment((Index == 0 ? Qt::AlignLeft : Index == 1 ? Qt::AlignHCenter : Qt::AlignRight) | Qt::AlignVCenter);
                Ends->addWidget(End, 1);
            }
            Layout->addLayout(Ends);
            QObject::connect(slider_, &QSlider::valueChanged, this, [this](int Value) { apply(fromSlider(Value)); });
            QObject::connect(number_, &QDoubleSpinBox::valueChanged, this, [this](double Value) { apply(Value); });
            QObject::connect(reset_, &QToolButton::clicked, this, [this] { apply(initial_); });
        }
        void Show(const ImageAdjustment& Value)
        {
            const double Number = Value.*member_;
            const QSignalBlocker Slider(slider_), Spin(number_);
            slider_->setValue(toSlider(Number));
            number_->setValue(Number);
            reset_->setVisible(std::abs(Number - initial_) > 1e-6);
        }
        std::function<void(double)> changed_;
    protected:
        bool eventFilter(QObject* Watched, QEvent* Event) override
        {
            if (Watched == label_ && Event->type() == QEvent::MouseButtonDblClick) { apply(initial_); return true; }
            return QWidget::eventFilter(Watched, Event);
        }
    private:
        int toSlider(double Value) const
        {
            if (member_ == &ImageAdjustment::gamma_) return qRound(100 * std::log(qMax(1e-3, Value)) / std::log(5.));
            return qRound(member_ == &ImageAdjustment::radius_ ? Value * 10 : Value);
        }
        double fromSlider(int Value) const
        {
            if (member_ == &ImageAdjustment::gamma_) return std::round(100 * std::pow(5., Value / 100.)) / 100;
            return member_ == &ImageAdjustment::radius_ ? Value / 10. : Value;
        }
        void apply(double Value) { if (changed_) changed_(Value); }
        double ImageAdjustment::*member_;
        double initial_ = 0;
        QLabel* label_;
        QToolButton* reset_;
        QDoubleSpinBox* number_;
        QSlider* slider_;
    };

    ImageQualityPanel::ImageQualityPanel(std::function<ImageQualityTarget*()> Target, ImageQualityCommand Command, QWidget* Parent)
        : QWidget(Parent), target_(std::move(Target)), command_(std::move(Command))
    {
        setObjectName("imageQualityPanel");
        setAccessibleName(tr("화질 패널"));
        setFixedWidth(PanelWidth);
        setAutoFillBackground(true);
        auto* Layout = new QVBoxLayout(this);
        Layout->setContentsMargins(0, 0, 0, 0);
        Layout->setSpacing(0);
        auto* Header = new QHBoxLayout;
        Header->setContentsMargins(16, 6, 6, 6);
        Header->addWidget(Heading(tr("화질"), this), 1);
        auto* Close = SmallTool({}, tr("화질 패널 닫기"), this);
        Close->setIcon(style()->standardIcon(QStyle::SP_TitleBarCloseButton));
        Close->setObjectName("imageQuality.close");
        connect(Close, &QToolButton::clicked, this, &ImageQualityPanel::CloseRequested);
        Header->addWidget(Close);
        Layout->addLayout(Header);
        Layout->addWidget(Separator(this));

        auto* Scroll = new QScrollArea(this);
        Scroll->setObjectName("imageQuality.scroll");
        Scroll->setFrameShape(QFrame::NoFrame);
        Scroll->setWidgetResizable(true);
        Scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* Body = new QWidget(Scroll);
        auto* Column = new QVBoxLayout(Body);
        Column->setContentsMargins(0, 0, 0, 0);
        Column->setSpacing(0);
        const auto Section = [&] {
            auto* Box = new QVBoxLayout;
            Box->setContentsMargins(16, 12, 16, 12);
            Box->setSpacing(8);
            Column->addLayout(Box);
            return Box;
        };

        // ── 보기 품질 ──
        auto* Quality = Section();
        auto* QualityHead = new QHBoxLayout;
        QualityHead->addWidget(Heading(tr("보기 품질"), Body), 1);
        auto* Side = new QPushButton(tr("나란히 비교…"), Body);
        Side->setObjectName("imageQuality.sideBySide");
        fm::style::setButtonRole(Side, fm::style::ButtonRole::Subtle);
        fm::style::setSmall(Side);
        connect(Side, &QPushButton::clicked, this, [this] { command_(QStringLiteral("image.qualityCompare")); });
        QualityHead->addWidget(Side);
        Quality->addLayout(QualityHead);
        filter_ = new QComboBox(Body);
        filter_->setObjectName("imageQuality.filter");
        filter_->setAccessibleName(tr("보기 품질"));
        for (const auto& Id : CommonImageFilters()) {
            filter_->addItem(Id == QLatin1String("auto") ? tr("자동 (권장)") : ImageFilterName(Id), Id);
            filter_->setItemData(filter_->count() - 1, ImageFilterDescription(Id), Qt::ToolTipRole);
        }
        filter_->insertSeparator(filter_->count());
        for (const auto& Filter : ImageFilterRegistry::Filters())
            if (!CommonImageFilters().contains(Filter.id_)) filter_->addItem(Filter.label_, Filter.id_);
        connect(filter_, &QComboBox::activated, this, [this] { if (auto* View = target_()) View->SetQualityFilter(filter_->currentData().toString()); });
        Quality->addWidget(filter_);
        applied_ = Hint({}, Body);
        applied_->setObjectName("imageQuality.applied");
        applied_->setWordWrap(true);
        Quality->addWidget(applied_);
        Column->addWidget(Separator(Body));

        // ── AI 업스케일 ──
        auto* Upscale = Section();
        auto* UpscaleHead = new QHBoxLayout;
        UpscaleHead->addWidget(Heading(tr("AI 업스케일"), Body), 1);
        upscale_ = new fm::ui::Switch(Body);
        upscale_->setObjectName("imageQuality.upscale");
        upscale_->setAccessibleName(tr("AI 업스케일 사용"));
        connect(upscale_, &QCheckBox::toggled, this, [this](bool On) {
            if (refreshing_) return;
            if (auto* View = target_()) ImageUpscaleSettings::Instance().SetEnabled(View->IsBook(), On);
        });
        UpscaleHead->addWidget(upscale_);
        Upscale->addLayout(UpscaleHead);
        upscaleOptions_ = new QWidget(Body);
        auto* Options = new QVBoxLayout(upscaleOptions_);
        Options->setContentsMargins(0, 0, 0, 0);
        Options->setSpacing(6);
        auto* Choice = new QHBoxLayout;
        Choice->setSpacing(8);
        model_ = new QComboBox(upscaleOptions_);
        model_->setObjectName("imageQuality.upscaleModel");
        model_->setAccessibleName(tr("AI 모델"));
        for (const auto& Model : ImageUpscaler::Models()) model_->addItem(ImageUpscaler::ModelName(Model), Model);
        connect(model_, &QComboBox::activated, this, [this] { ImageUpscaleSettings::Instance().SetModel(model_->currentData().toString()); });
        Choice->addWidget(model_, 1);
        scale_ = new fm::ui::SegmentedControl({tr("2배"), tr("3배"), tr("4배")}, upscaleOptions_);
        scale_->setObjectName("imageQuality.upscaleScale");
        scale_->setAccessibleName(tr("업스케일 정도"));
        scale_->setSingleTabStop(true);
        connect(scale_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) { if (!refreshing_ && Index >= 0) ImageUpscaleSettings::Instance().SetScale(Index + 2); });
        Choice->addWidget(scale_);
        Options->addLayout(Choice);
        upscaleState_ = Hint({}, upscaleOptions_);
        upscaleState_->setObjectName("imageQuality.upscaleState");
        upscaleState_->setWordWrap(true);
        Options->addWidget(upscaleState_);
        Upscale->addWidget(upscaleOptions_);
        Column->addWidget(Separator(Body));

        // ── 화질 보정 ──
        auto* Adjust = Section();
        Adjust->setSpacing(12);
        auto* AdjustHead = new QHBoxLayout;
        AdjustHead->addWidget(Heading(tr("화질 보정"), Body), 1);
        reset_ = new QPushButton(tr("모두 처음 값"), Body);
        reset_->setObjectName("imageAdjustment.resetAll");
        fm::style::setButtonRole(reset_, fm::style::ButtonRole::Subtle);
        fm::style::setSmall(reset_);
        connect(reset_, &QPushButton::clicked, this, [this] { change([](ImageAdjustment& Value) { Value = {}; }); });
        AdjustHead->addWidget(reset_);
        Adjust->addLayout(AdjustHead);
        presets_ = new QComboBox(Body);
        presets_->setObjectName("imageAdjustment.presets");
        presets_->setAccessibleName(tr("보정 모음"));
        connect(presets_, &QComboBox::activated, this, [this] {
            const auto Data = presets_->currentData();
            if (Data.typeId() == QMetaType::QString) {
                const auto Id = Data.toString();
                if (Id != QLatin1String(CustomPreset)) command_(Id);
                Refresh();
            } else change([&](ImageAdjustment& Value) { Value = ImageAdjustment::FromJson(Data.toJsonObject()); });
        });
        Adjust->addWidget(presets_);
        Adjust->addWidget(addRow(Body, &ImageAdjustment::brightness_, QStringLiteral("brightness"), tr("밝기")));
        Adjust->addWidget(addRow(Body, &ImageAdjustment::contrast_, QStringLiteral("contrast"), tr("대비")));
        Adjust->addWidget(addRow(Body, &ImageAdjustment::gamma_, QStringLiteral("gamma"), tr("감마")));
        Adjust->addWidget(addRow(Body, &ImageAdjustment::sharpness_, QStringLiteral("sharpness"), tr("선명화")));
        detailToggle_ = new QToolButton(Body);
        detailToggle_->setObjectName("imageAdjustment.detail");
        detailToggle_->setText(tr("선명화 자세히"));
        detailToggle_->setCheckable(true);
        detailToggle_->setAutoRaise(true);
        detailToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        detailToggle_->setArrowType(Qt::RightArrow);
        Adjust->addWidget(detailToggle_, 0, Qt::AlignLeft);
        detail_ = new QWidget(Body);
        auto* Detail = new QVBoxLayout(detail_);
        Detail->setContentsMargins(16, 0, 0, 0);
        Detail->setSpacing(12);
        Detail->addWidget(addRow(detail_, &ImageAdjustment::radius_, QStringLiteral("radius"), tr("반경 (화면 픽셀)")));
        Detail->addWidget(addRow(detail_, &ImageAdjustment::threshold_, QStringLiteral("threshold"), tr("경계값")));
        detail_->hide();
        connect(detailToggle_, &QToolButton::toggled, this, [this](bool Open) { detailToggle_->setArrowType(Open ? Qt::DownArrow : Qt::RightArrow); detail_->setVisible(Open); });
        Adjust->addWidget(detail_);
        auto* Checks = new QHBoxLayout;
        Checks->setSpacing(24);
        grayscale_ = new QCheckBox(tr("회색조"), Body);
        grayscale_->setObjectName("imageAdjustment.grayscale");
        connect(grayscale_, &QCheckBox::toggled, this, [this](bool On) { change([On](ImageAdjustment& Value) { Value.grayscale_ = On; }); });
        invert_ = new QCheckBox(tr("색 반전"), Body);
        invert_->setObjectName("imageAdjustment.invert");
        connect(invert_, &QCheckBox::toggled, this, [this](bool On) { change([On](ImageAdjustment& Value) { Value.invert_ = On; }); });
        Checks->addWidget(grayscale_);
        Checks->addWidget(invert_);
        Checks->addStretch();
        Adjust->addLayout(Checks);
        Column->addStretch();
        Scroll->setWidget(Body);
        Layout->addWidget(Scroll, 1);

        // ── 비교 ──
        Layout->addWidget(Separator(this));
        auto* Footer = new QVBoxLayout;
        Footer->setContentsMargins(16, 12, 16, 12);
        Footer->setSpacing(6);
        compare_ = new fm::ui::SegmentedControl({tr("보정"), tr("원본"), tr("반반")}, this);
        compare_->setObjectName("imageQuality.compare");
        compare_->setAccessibleName(tr("보정 전후 비교"));
        compare_->setItemToolTips({tr("보정한 그림"), tr("보정하지 않은 그림. 누르고 있으면 그동안만 보여 줍니다."), tr("왼쪽은 보정 전, 오른쪽은 보정 후")});
        compare_->setExpanding(true);
        compare_->setSingleTabStop(true);
        compare_->button(1)->installEventFilter(this);
        connect(compare_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) { if (!refreshing_) setCompare(Index); });
        Footer->addWidget(compare_);
        scope_ = Hint({}, this);
        scope_->setObjectName("imageQuality.scope");
        scope_->setWordWrap(true);
        Footer->addWidget(scope_);
        Layout->addLayout(Footer);
    }
    ImageQualityPanel::ValueRow* ImageQualityPanel::addRow(QWidget* Parent, double ImageAdjustment::*Member, const QString& Name, const QString& Label)
    {
        auto* Row = new ValueRow(Member, Name, Label, Parent);
        Row->changed_ = [this, Member](double Value) { change([&](ImageAdjustment& Next) { Next.*Member = Value; }); };
        rows_.append(Row);
        return Row;
    }
    void ImageQualityPanel::change(const std::function<void(ImageAdjustment&)>& Edit)
    {
        if (refreshing_) return;
        auto* View = target_();
        if (!View) return;
        auto Value = View->Adjustment();
        Edit(Value);
        View->SetAdjustment(Value);
        Refresh();
    }
    void ImageQualityPanel::setCompare(int Index)
    {
        if (auto* View = target_(); View && Index >= 0) View->SetCompare(static_cast<ImageCompare>(Index));
    }
    void ImageQualityPanel::fillPresets()
    {
        const auto Known = ImageAdjustmentPresets();
        QStringList Names;
        for (const auto& Preset : Known) Names.append(Preset.name_ + QLatin1Char('\n') + Preset.value_.Key());
        if (presets_->property("names").toStringList() == Names && presets_->count()) return;
        presets_->setProperty("names", Names);
        presets_->clear();
        const auto Add = [this](const QString& Name, const QVariant& Data) { presets_->addItem(tr("보정 모음: %1").arg(Name), Data); };
        Add(tr("없음"), QVariant(ImageAdjustment{}.Json()));
        Add(tr("직접 조절"), QString::fromLatin1(CustomPreset));
        if (auto* Model = qobject_cast<QStandardItemModel*>(presets_->model())) Model->item(1)->setEnabled(false);
        for (const auto& Preset : Known) Add(Preset.name_, QVariant(Preset.value_.Json()));
        presets_->insertSeparator(presets_->count());
        presets_->addItem(tr("지금 값을 저장…"), QStringLiteral("image.adjustmentSave"));
        presets_->addItem(tr("관리…"), QStringLiteral("image.adjustmentManage"));
    }
    void ImageQualityPanel::Refresh()
    {
        if (!isVisible() || refreshing_) return;
        auto* View = target_();
        if (!View) return;
        const QScopedValueRollback Guard(refreshing_, true);
        const auto Filter = View->QualityFilter().isEmpty() ? QStringLiteral("auto") : View->QualityFilter();
        filter_->setCurrentIndex(qMax(0, filter_->findData(Filter)));
        const auto Status = View->QualityStatus();
        const auto Size = [](QSize Value) { return QStringLiteral("%1 × %2").arg(Value.width()).arg(Value.height()); };
        QString Text;
        if (!Status.source_.isEmpty() && !Status.output_.isEmpty()) {
            const int Percent = qRound(100. * Status.output_.width() / Status.source_.width());
            const auto Middle = Status.scale_ > 1 ? tr("AI %1 → ").arg(Size(Status.source_ * Status.scale_)) : QString();
            Text = tr("원본 %1 → %2화면 %3").arg(Size(Status.source_), Middle, Size(Status.output_)) + QLatin1Char('\n')
                + (Percent == 100 && Status.scale_ <= 1 ? tr("원래 크기 · 필터 없음") : tr("%1 % %2 · %3 적용 중").arg(Percent).arg(Percent < 100 ? tr("축소") : tr("확대"), Status.applied_));
        }
        applied_->setText(Text);
        applied_->setVisible(!Text.isEmpty());

        const auto& Settings = ImageUpscaleSettings::Instance();
        const bool On = Settings.Enabled(View->IsBook());
        upscale_->setChecked(On);
        upscaleOptions_->setVisible(On);
        model_->setCurrentIndex(model_->findData(Settings.Options().model_));
        scale_->setCurrentIndex(Settings.Options().scale_ - 2);
        upscaleState_->setText(ImageUpscaleStatus(Status));

        const auto Value = View->Adjustment();
        for (auto* Row : rows_) Row->Show(Value);
        grayscale_->setChecked(Value.grayscale_);
        invert_->setChecked(Value.invert_);
        reset_->setEnabled(!(Value == ImageAdjustment{}));
        fillPresets();
        const auto Name = ImageAdjustmentName(Value);
        const int Preset = Name.isEmpty() ? 0 : presets_->findText(tr("보정 모음: %1").arg(Name));
        presets_->setCurrentIndex(Preset < 0 ? 1 : Preset);
        compare_->setCurrentIndex(int(View->Compare()));
        scope_->setText(View->IsBook() ? tr("이 책에 저장됩니다.") : tr("이 창에서만 유지됩니다. 파일은 바뀌지 않습니다."));
    }
    void ImageQualityPanel::showEvent(QShowEvent* Event)
    {
        QWidget::showEvent(Event);
        Refresh();
    }
    bool ImageQualityPanel::eventFilter(QObject* Watched, QEvent* Event)
    {
        if (Watched == compare_->button(1)) {
            if (Event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(Event)->button() == Qt::LeftButton) {
                compareBefore_ = compare_->currentIndex();
                originalHeld_.start();
                setCompare(int(ImageCompare::Original));
            } else if (Event->type() == QEvent::MouseButtonRelease && originalHeld_.isValid()) {
                // 단추가 자기 일을 마친 뒤에 되돌린다.
                const bool Held = originalHeld_.elapsed() >= HoldMs && compareBefore_ != int(ImageCompare::Original);
                originalHeld_.invalidate();
                if (Held) QTimer::singleShot(0, this, [this] { setCompare(compareBefore_); Refresh(); });
            }
        }
        return QWidget::eventFilter(Watched, Event);
    }
}
