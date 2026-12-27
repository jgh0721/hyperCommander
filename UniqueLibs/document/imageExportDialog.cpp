#include "stdafx.h"
#include "imageExportDialog.hpp"
/// 모듈
#include "UniqueLibs/qtDialogFrame.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "imageAsync.hpp"
#include "imageBook.hpp"
#include "imageExportPicker.hpp"
#include "imageQuality.hpp"
#include "imageResampler.hpp"
#include "imageUpscaler.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <numeric>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        QString Size(QSize Value) { return QStringLiteral("%1 × %2").arg(Value.width()).arg(Value.height()); }
        QString Duration(double Ms)
        {
            const qint64 Seconds = qRound64(Ms / 1000);
            if (Seconds < 1) return ImageExportDialog::tr("1초 안쪽");
            if (Seconds < 60) return ImageExportDialog::tr("약 %1초").arg(Seconds);
            return Seconds < 3600 ? ImageExportDialog::tr("약 %1분 %2초").arg(Seconds / 60).arg(Seconds % 60) : ImageExportDialog::tr("약 %1시간 %2분").arg(Seconds / 3600).arg(Seconds / 60 % 60);
        }
        struct PreviewResult { QImage before_, after_; QString error_; double cost_ = 0; };
    }
    // 지금( 같은 크기로 키우기만 한 그림 )과 변환 뒤를 나란히. 끌면 다른 곳을 본다.
    class ImageExportDialog::Preview final : public QWidget
    {
    public:
        explicit Preview(QWidget* Parent) : QWidget(Parent)
        {
            setObjectName("imageExport.preview");
            setAccessibleName(tr("변환 전후 미리 보기"));
            setMinimumSize(440, 300);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            setCursor(Qt::OpenHandCursor);
        }
        // 한 칸의 화소 수
        QSize Pane() const { return (QSizeF((width() - Gap) / 2, height() - fontMetrics().height() - 8) * devicePixelRatioF()).toSize(); }
        void Show(const QImage& Before, const QImage& After, const QString& Name, const QString& Message)
        {
            before_ = Before; after_ = After; name_ = Name; message_ = Message;
            update();
        }
        QImage After() const { return after_; }
        std::function<void(QPointF)> moved_;
        std::function<void()> resized_;
    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter Painter(this);
            const int Line = fontMetrics().height(), Wide = (width() - Gap) / 2;
            for (int Index = 0; Index < 2; ++Index) {
                const QRect Area(Index * (Wide + Gap), 0, Wide, height() - Line - 8);
                Painter.fillRect(Area, palette().color(QPalette::AlternateBase));
                const auto& Image = Index ? after_ : before_;
                if (!Image.isNull()) {
                    const QSizeF Shown = QSizeF(Image.size()) / devicePixelRatioF();
                    const QPointF At((Area.width() - Shown.width()) / 2, (Area.height() - Shown.height()) / 2);
                    const auto Dpr = devicePixelRatioF();
                    Painter.drawImage(QRectF(QPointF(std::floor((Area.x() + At.x()) * Dpr) / Dpr, std::floor((Area.y() + At.y()) * Dpr) / Dpr), Shown), Image);
                } else if (Index && !message_.isEmpty()) {
                    Painter.setPen(palette().color(QPalette::Text));
                    Painter.drawText(Area.adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, message_);
                }
                Painter.setPen(palette().color(QPalette::Mid));
                Painter.drawRect(Area.adjusted(0, 0, -1, -1));
                Painter.setPen(palette().color(QPalette::WindowText));
                const auto Label = Index ? name_ : tr("지금");
                Painter.drawText(QRect(Area.x(), Area.bottom() + 6, Wide, Line), Qt::AlignHCenter | Qt::AlignVCenter, fontMetrics().elidedText(Label, Qt::ElideRight, Wide));
            }
        }
        void mousePressEvent(QMouseEvent* Event) override { if (Event->button() == Qt::LeftButton) { last_ = Event->position(); setCursor(Qt::ClosedHandCursor); } }
        void mouseMoveEvent(QMouseEvent* Event) override
        {
            if (!(Event->buttons() & Qt::LeftButton)) return;
            if (moved_) moved_((last_ - Event->position()) * devicePixelRatioF());
            last_ = Event->position();
        }
        void mouseReleaseEvent(QMouseEvent*) override { setCursor(Qt::OpenHandCursor); }
        void resizeEvent(QResizeEvent* Event) override { QWidget::resizeEvent(Event); if (resized_) resized_(); }
    private:
        static constexpr int Gap = 8;
        QImage before_, after_;
        QString name_, message_;
        QPointF last_;
    public:
        QPointF center_{.5, .5}; // 결과 그림 안의 자리( 0~1 )
    };

    ImageExportDialog::ImageExportDialog(ImageExportInput Input, QWidget* Parent) : QDialog(Parent), input_(std::move(Input)), upscaler_(ImageUpscaler::Shared())
    {
        setObjectName("imageExport");
        setWindowTitle(tr("변환해서 저장"));
        build();
        refresh_.setSingleShot(true);
        refresh_.setInterval(120);
        connect(&refresh_, &QTimer::timeout, this, &ImageExportDialog::showPart);
        load(ImageExportOptions::Load());
        if (Options().NeedsEngine()) ImageUpscaleRuntime::Instance().Ensure();
        if (Options().NeedsFill()) ImageUpscaleRuntime::EnsureAll(true);
        if (input_.pages_ == nullptr && !input_.file_.isEmpty()) listFolder();
        openPreviewSource();
        changed();
    }
    ImageExportDialog::~ImageExportDialog() { stop_->request_stop(); repairStop_->request_stop(); }
    void ImageExportDialog::build()
    {
        auto* Layout = new QVBoxLayout(this);
        auto* Columns = new QHBoxLayout;
        Columns->setSpacing(24);
        Layout->addLayout(Columns, 1);
        auto* Form = new QGridLayout;
        Form->setHorizontalSpacing(16);
        Form->setVerticalSpacing(8);
        Form->setColumnMinimumWidth(0, 96);
        Form->setColumnStretch(1, 1);
        Columns->addLayout(Form);
        int Line = 0;
        const auto Row = [&](const QString& Label, std::initializer_list<QWidget*> Fields, bool Stretch = true) {
            auto* Host = new QWidget(this);
            auto* Box = new QHBoxLayout(Host);
            Box->setContentsMargins(0, 0, 0, 0);
            Box->setSpacing(8);
            for (auto* Field : Fields) Box->addWidget(Field, qobject_cast<QLineEdit*>(Field) ? 1 : 0);
            if (Stretch) Box->addStretch();
            // 이름표가 없는 줄은 숨기면 자리도 없어진다.
            if (!Label.isEmpty()) {
                auto* Name = new QLabel(Label, this);
                if (Fields.size()) Name->setBuddy(*Fields.begin());
                Form->addWidget(Name, Line, 0, Qt::AlignVCenter);
            }
            Form->addWidget(Host, Line++, 1);
            return Host;
        };
        const auto Combo = [&](const QString& Name, const QString& Label, std::initializer_list<std::pair<QString, QString>> Items) {
            auto* Field = new QComboBox(this);
            Field->setObjectName(QStringLiteral("imageExport.") + Name);
            Field->setAccessibleName(Label);
            for (const auto& [Id, Text] : Items) Field->addItem(Text, Id);
            connect(Field, &QComboBox::currentIndexChanged, this, &ImageExportDialog::changed);
            return Field;
        };
        const auto Segments = [&](const QString& Name, const QString& Label, const QStringList& Items) {
            auto* Field = new fm::ui::SegmentedControl(Items, this);
            Field->setObjectName(QStringLiteral("imageExport.") + Name);
            Field->setAccessibleName(Label);
            Field->setSingleTabStop(true);
            return Field;
        };
        const auto Number = [&](const QString& Name, const QString& Label, int Low, int High) {
            auto* Field = new QSpinBox(this);
            Field->setObjectName(QStringLiteral("imageExport.") + Name);
            Field->setAccessibleName(Label);
            Field->setRange(Low, High);
            Field->setFixedWidth(88);
            connect(Field, &QSpinBox::valueChanged, this, &ImageExportDialog::changed);
            return Field;
        };

        target_ = Segments("range", tr("대상"), input_.book_ ? QStringList{input_.now_.size() > 1 ? tr("지금 두 쪽") : tr("지금 쪽"), tr("장면"), tr("쪽 고르기"), tr("전체 %1쪽").arg(input_.pages_ ? input_.pages_->pages_.size() : 0)}
                                                     : QStringList{tr("지금 이미지"), tr("장면"), tr("파일 고르기"), tr("폴더 전체")});
        connect(target_, &fm::ui::SegmentedControl::currentIndexChanged, this, &ImageExportDialog::rangeChanged);
        Row(tr("대상"), {target_});
        pagesText_ = new QLineEdit(this);
        pagesText_->setObjectName("imageExport.pages");
        pagesText_->setAccessibleName(tr("저장할 번호"));
        pagesText_->setPlaceholderText(tr("3-8, 12"));
        connect(pagesText_, &QLineEdit::textChanged, this, &ImageExportDialog::changed);
        pick_ = new QPushButton(tr("목록에서 고르기…"), this);
        pick_->setObjectName("imageExport.pick");
        pick_->setAutoDefault(false);
        connect(pick_, &QPushButton::clicked, this, [this] {
            if (!input_.pages_) return;
            ImagePagePicker Picker(input_.pages_, pages(), input_.current_, !input_.book_, this);
            if (Picker.exec() == QDialog::Accepted) pagesText_->setText(FormatImagePages(Picker.Pages()));
        });
        pagesCount_ = new QLabel(this);
        pagesRow_ = Row({}, {pagesText_, pick_, pagesCount_}, false);
        sceneText_ = new QLabel(this);
        sceneText_->setObjectName("imageExport.scene");
        auto* Again = new QPushButton(tr("영역 다시 고르기…"), this);
        Again->setObjectName("imageExport.sceneAgain");
        Again->setAutoDefault(false);
        connect(Again, &QPushButton::clicked, this, [this] { hide(); emit SceneRequested(); });
        sceneRow_ = Row({}, {sceneText_, Again});

        // 처리하는 차례대로 놓는다: 고친 뒤에 키운다.
        if (input_.book_) {
            const auto Check = [&](const QString& Name, const QString& Text, const QString& Label, const QString& Tip) {
                auto* Field = new QCheckBox(Text, this);
                Field->setObjectName(QStringLiteral("imageExport.") + Name);
                Field->setAccessibleName(Label);
                Field->setToolTip(Tip);
                connect(Field, &QCheckBox::toggled, this, &ImageExportDialog::changed);
                // 직접 골랐으면 지난번에 실패했어도 바로 다시 받는다.
                connect(Field, &QCheckBox::clicked, this, [this] {
                    follow_ = true;
                    if (!Options().NeedsFill()) return;
                    if (ImageFillEngineStatus().isEmpty()) return;
                    ImageUpscaleRuntime::Instance().Retry();
                    ImageUpscaleRuntime::FillModel().Retry();
                });
                return Field;
            };
            watermark_ = Check("watermark", tr("보정"), tr("워터마크 보정"), input_.cleaner_
                ? tr("반복되는 로고와 번역·스캔 표기를 찾아 원래 색을 되살립니다. 업스케일하기 전에 고칩니다.") : input_.cleanerReason_);
            watermark_->setEnabled(input_.cleaner_ != nullptr);
            aiFill_ = Check("aiFill", tr("되살릴 수 없는 곳을 AI로 채우기"), tr("되살릴 수 없는 곳을 AI로 채우기"),
                tr("만화용 LaMa 모델로 가려진 그림을 채웁니다. 이 컴퓨터에서만 처리하고 외부로 보내지 않습니다."));
            Row(tr("워터마크"), {watermark_, aiFill_});
        }

        model_ = Combo("model", tr("업스케일"), {});
        for (const auto& Model : ImageUpscaler::Models()) model_->addItem(ImageUpscaler::ModelName(Model), Model);
        model_->addItem(tr("AI 없이 필터만"), QStringLiteral("none"));
        // 직접 골랐으면 지난번에 실패했어도 바로 다시 받는다.
        connect(model_, &QComboBox::activated, this, [this] { if (Options().NeedsEngine()) ImageUpscaleRuntime::Instance().Retry(); });
        connect(&ImageUpscaleRuntime::Instance(), &ImageUpscaleRuntime::Changed, this, [this] {
            if (!Options().NeedsEngine()) return;
            // 엔진 없이 그린 미리 보기를 다시 그린다.
            if (ImageUpscaleRuntime::Instance().Current() == ImageUpscaleRuntime::State::Ready) changed(); else refresh();
        });
        for (auto* Part : {&ImageUpscaleRuntime::Instance(), &ImageUpscaleRuntime::FillModel()})
            connect(Part, &ImageUpscaleRuntime::Changed, this, [this] {
                if (!Options().NeedsFill()) return;
                if (ImageFillEngineStatus().isEmpty()) changed(); else refresh();
            });
        scaleChoice_ = Segments("scale", tr("업스케일 정도"), {tr("2배"), tr("3배"), tr("4배")});
        connect(scaleChoice_, &fm::ui::SegmentedControl::currentIndexChanged, this, &ImageExportDialog::changed);
        Row(tr("업스케일"), {model_, scaleChoice_});

        size_ = Combo("size", tr("저장 크기"), {{"scale", tr("키운 크기 그대로")}, {"original", tr("원본 크기 (키운 뒤 줄이기)")}, {"width", tr("너비 지정")}, {"height", tr("높이 지정")},
            {"box", tr("너비 × 높이 안에 맞춤")}, {"percent", tr("원본의 비율로 지정")}});
        width_ = Number("width", tr("너비"), 1, 65500);
        height_ = Number("height", tr("높이"), 1, 65500);
        for (auto* Field : {width_, height_}) Field->setSuffix(tr(" px"));
        times_ = new QLabel(QStringLiteral("×"), this);
        percent_ = new QDoubleSpinBox(this);
        percent_->setObjectName("imageExport.percent");
        percent_->setAccessibleName(tr("원본의 비율"));
        percent_->setRange(1, 1600);
        percent_->setDecimals(0);
        percent_->setSuffix(QStringLiteral(" %"));
        percent_->setFixedWidth(88);
        connect(percent_, &QDoubleSpinBox::valueChanged, this, &ImageExportDialog::changed);
        Row(tr("저장 크기"), {size_, width_, times_, height_, percent_});
        filter_ = Combo("filter", tr("크기 맞춤 필터"), {{"auto", tr("자동")}, {"lanczos3", tr("선명하게 (Lanczos3)")}, {"mitchellNetravali", tr("부드럽게 (Mitchell-Netravali)")}});
        Row(tr("크기 맞춤 필터"), {filter_});
        adjust_ = new QCheckBox(tr("지금 보고 있는 화질 보정도 넣기"), this);
        adjust_->setObjectName("imageExport.adjust");
        adjust_->setToolTip(ImageAdjustmentStatus(input_.adjustment_));
        adjust_->setEnabled(!input_.adjustment_.IsNeutral());
        connect(adjust_, &QCheckBox::toggled, this, &ImageExportDialog::changed);
        Row({}, {adjust_});

        format_ = Combo("format", tr("형식"), {{"png", QStringLiteral("PNG")}, {"jpeg", QStringLiteral("JPEG")}, {"webp", QStringLiteral("WebP")}});
        qualityLabel_ = new QLabel(tr("품질"), this);
        quality_ = Number("quality", tr("품질"), 1, 100);
        qualityLabel_->setBuddy(quality_);
        Row(tr("형식"), {format_, qualityLabel_, quality_});
        container_ = Segments("container", tr("저장 방법"), {tr("이미지 파일"), tr("만화 압축 파일 (CBZ)")});
        connect(container_, &fm::ui::SegmentedControl::currentIndexChanged, this, &ImageExportDialog::changed);
        Row(tr("저장 방법"), {container_});
        folder_ = new QLineEdit(this);
        folder_->setObjectName("imageExport.folder");
        folder_->setAccessibleName(tr("저장 폴더"));
        connect(folder_, &QLineEdit::textChanged, this, &ImageExportDialog::changed);
        auto* Browse = new QPushButton(tr("찾아보기…"), this);
        Browse->setObjectName("imageExport.browse");
        Browse->setAutoDefault(false);
        connect(Browse, &QPushButton::clicked, this, [this] {
            auto Start = QDir::fromNativeSeparators(folder_->text());
            while (!Start.isEmpty() && !QDir(Start).exists() && Start != QFileInfo(Start).path()) Start = QFileInfo(Start).path();
            if (const auto Chosen = QFileDialog::getExistingDirectory(this, tr("저장 폴더"), Start); !Chosen.isEmpty()) folder_->setText(QDir::toNativeSeparators(Chosen));
        });
        Row(tr("저장 폴더"), {folder_, Browse}, false);
        name_ = new QLineEdit(this);
        name_->setObjectName("imageExport.name");
        name_->setAccessibleName(tr("파일 이름"));
        name_->setToolTip(tr("{이름} 원본 이름 · {번호} 쪽 번호 · {배율} 원본에서 커진 배율"));
        connect(name_, &QLineEdit::textChanged, this, &ImageExportDialog::changed);
        Row(tr("파일 이름"), {name_}, false);
        example_ = new QLabel(this);
        example_->setObjectName("imageExport.example");
        example_->setForegroundRole(QPalette::PlaceholderText);
        example_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        Row({}, {example_});
        conflict_ = Combo("conflict", tr("같은 이름이 있을 때"), {{"number", tr("번호 붙이기")}, {"skip", tr("건너뛰기")}, {"overwrite", tr("덮어쓰기")}});
        Row(tr("이름이 겹치면"), {conflict_});
        Form->setRowStretch(Line, 1);

        auto* Side = new QVBoxLayout;
        Side->setSpacing(8);
        preview_ = new Preview(this);
        preview_->moved_ = [this](QPointF Pixels) {
            const auto Whole = Options().OutputSize(source_.size());
            if (Whole.isEmpty()) return;
            follow_ = false;
            preview_->center_ = {std::clamp(preview_->center_.x() + Pixels.x() / Whole.width(), 0., 1.), std::clamp(preview_->center_.y() + Pixels.y() / Whole.height(), 0., 1.)};
            if (!refresh_.isActive()) refresh_.start(30);
        };
        preview_->resized_ = [this] { refresh_.start(120); };
        Side->addWidget(preview_, 1);
        auto* Hint = new QLabel(tr("저장할 화소 그대로입니다. 그림을 끌면 다른 곳을 볼 수 있습니다."), this);
        Hint->setForegroundRole(QPalette::PlaceholderText);
        Hint->setWordWrap(true);
        Side->addWidget(Hint);
        facts_ = new QLabel(this);
        facts_->setObjectName("imageExport.facts");
        Side->addWidget(facts_);
        warning_ = new QLabel(this);
        warning_->setObjectName("imageExport.warning");
        warning_->setWordWrap(true);
        warning_->setMinimumHeight(warning_->fontMetrics().height() * 2);
        warning_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        Side->addWidget(warning_);
        Columns->addLayout(Side, 1);

        auto* Note = new QLabel(tr("원본 파일은 바꾸지 않습니다. 저장은 창을 닫은 뒤 상태 표시줄에서 이어지고, 이 탭을 닫으면 멈춥니다."), this);
        Note->setForegroundRole(QPalette::PlaceholderText);
        Layout->addWidget(Note);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        save_ = Buttons->button(QDialogButtonBox::Save);
        save_->setText(tr("저장(&S)"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소(&C)"));
        connect(Buttons, &QDialogButtonBox::accepted, this, &ImageExportDialog::accept);
        connect(Buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        Layout->addWidget(Buttons);
        hc::ui::ApplyDialogFrame(this, Buttons, {{}, input_.title_, fm::ui::glyph::Image});
        resize(1000, sizeHint().height());
    }
    void ImageExportDialog::load(const ImageExportOptions& Options)
    {
        loading_ = true;
        const auto Pick = [](QComboBox* Field, const QString& Id) { Field->setCurrentIndex(std::max(0, Field->findData(Id))); };
        Pick(model_, Options.model_); Pick(size_, Options.size_); Pick(filter_, Options.filter_); Pick(format_, Options.format_); Pick(conflict_, Options.conflict_);
        scaleChoice_->setCurrentIndex(Options.scale_ - 2);
        width_->setValue(Options.width_); height_->setValue(Options.height_); percent_->setValue(Options.percent_); quality_->setValue(Options.quality_);
        adjust_->setChecked(Options.adjust_ && adjust_->isEnabled());
        if (watermark_) {
            watermark_->setChecked(Options.watermark_ && watermark_->isEnabled());
            aiFill_->setChecked(Options.aiFill_);
        }
        container_->setCurrentIndex(Options.container_ == QLatin1String("cbz") ? 1 : 0);
        name_->setText(Options.name_);
        // 고른 폴더가 아직 있으면 이어 쓰고, 아니면 원본 옆의 '변환' 폴더로 돌아간다.
        preferredFolder_ = QDir::toNativeSeparators(input_.folder_);
        folder_->setText(!Options.folder_.isEmpty() && QDir(Options.folder_).exists() ? QDir::toNativeSeparators(Options.folder_) : preferredFolder_);
        pagesText_->setText(FormatImagePages({input_.current_}));
        target_->setCurrentIndex(Now);
        for (const int Index : {int(Pages), int(All)}) target_->button(Index)->setEnabled(input_.pages_ != nullptr);
        loading_ = false;
    }
    void ImageExportDialog::listFolder()
    {
        auto* Watcher = new QFutureWatcher<std::shared_ptr<ImageBook>>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
            const auto Folder = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            if (!Folder || Folder->pages_.isEmpty()) return;
            input_.pages_ = Folder;
            for (int Page = 0; Page < Folder->pages_.size(); ++Page) if (QFileInfo(Folder->pages_[Page].file_) == QFileInfo(input_.file_)) { input_.current_ = Page; break; }
            for (const int Index : {int(Pages), int(All)}) target_->button(Index)->setEnabled(true);
            if (auto* Button = target_->button(All)) Button->setText(tr("폴더 전체 %1개").arg(Folder->pages_.size()));
            pagesText_->setText(FormatImagePages({input_.current_}));
            changed();
        });
        Watcher->setFuture(QtConcurrent::run(ImageWorkerPool().get(), [Path = QFileInfo(input_.file_).absolutePath(), Stop = stop_]() -> std::shared_ptr<ImageBook> {
            storage::OperationContext Context;
            Context.stopToken_ = Stop->get_token();
            const auto Listed = OpenImageBook(Path, Context);
            return Listed.HasValue() ? Listed.Value() : nullptr;
        }));
    }
    void ImageExportDialog::SelectRange(Range Value) { target_->setCurrentIndex(Value); }
    void ImageExportDialog::rangeChanged(int Index)
    {
        if (loading_ || Index < 0) return;
        const int Before = std::exchange(range_, Index);
        if (Index == Scene && scene_.isEmpty()) {
            // 고르다 취소하면 이전 대상으로 돌아온다.
            range_ = Before;
            hide();
            emit SceneRequested();
            return;
        }
        openPreviewSource();
        changed();
    }
    void ImageExportDialog::SetScene(const QList<ImageScenePart>& Parts)
    {
        if (!Parts.isEmpty()) { scene_ = Parts; range_ = Scene; sourceItem_ = -1; }
        { const QSignalBlocker Block(target_); target_->setCurrentIndex(range_); }
        openPreviewSource();
        changed();
    }
    QList<int> ImageExportDialog::pages() const
    {
        const int Count = input_.pages_ ? int(input_.pages_->pages_.size()) : 0;
        if (range_ == Pages) return ParseImagePages(pagesText_->text(), Count);
        QList<int> Result(Count);
        std::iota(Result.begin(), Result.end(), 0);
        return Result;
    }
    QList<ImageExportSource> ImageExportDialog::Items() const
    {
        if (range_ == Scene) return scene_.isEmpty() ? QList<ImageExportSource>{} : QList<ImageExportSource>{ImageSceneExportSource(scene_)};
        if (range_ == Now) return input_.now_;
        QList<ImageExportSource> Result;
        for (const int Page : pages()) Result.append(ImageBookExportSource(input_.pages_, Page));
        return Result;
    }
    ImageExportOptions ImageExportDialog::Options() const
    {
        auto Values = ImageExportOptions::FromJson({});
        Values.model_ = model_->currentData().toString();
        Values.scale_ = std::clamp(scaleChoice_->currentIndex() + 2, 2, 4);
        Values.size_ = size_->currentData().toString();
        Values.width_ = width_->value(); Values.height_ = height_->value(); Values.percent_ = percent_->value();
        Values.filter_ = filter_->currentData().toString();
        Values.adjust_ = adjust_->isChecked();
        if (watermark_) { Values.watermark_ = watermark_->isChecked(); Values.aiFill_ = aiFill_->isChecked(); }
        Values.format_ = format_->currentData().toString();
        Values.quality_ = quality_->value();
        // 장면은 이미지 파일로만 저장한다.
        Values.container_ = container_->currentIndex() == 1 && range_ != Scene ? QStringLiteral("cbz") : QStringLiteral("files");
        Values.name_ = name_->text(); Values.conflict_ = conflict_->currentData().toString();
        Values.folder_ = QDir::fromNativeSeparators(folder_->text().trimmed());
        Values.device_ = ImageUpscaleSettings::Instance().Options().device_;
        Values.sample_ = source_.size();
        return Values;
    }
    QString ImageExportDialog::problem() const
    {
        if (range_ == Pages && pages().isEmpty())
            return tr("번호를 읽을 수 없습니다. 1~%1 사이에서 3-8, 12처럼 적으십시오.").arg(input_.pages_ ? input_.pages_->pages_.size() : 0);
        if (range_ == Scene && scene_.isEmpty()) return tr("저장할 장면을 고르십시오.");
        const auto Values = Options();
        if (!source_.isNull()) if (const auto Code = Values.Problem(source_.size()); !Code.isEmpty())
            return Code == QLatin1String("image-export-side") ? tr("한 변이 %1픽셀을 넘습니다. 크기를 줄이십시오.").arg(Values.SideLimit()) : ImageExportErrorText(Code);
        if (Values.folder_.isEmpty() || !QDir::isAbsolutePath(Values.folder_)) return tr("저장 폴더를 고르십시오.");
        return {};
    }
    void ImageExportDialog::changed()
    {
        if (loading_) return;
        const auto Values = Options();
        pagesRow_->setVisible(range_ == Pages);
        sceneRow_->setVisible(range_ == Scene);
        if (range_ == Scene) sceneText_->setText(tr("고른 장면: 원본 %1").arg(Size(ImageSceneSize(scene_))));
        const int Count = range_ == Now ? int(input_.now_.size()) : range_ == Scene ? 1 : int(pages().size());
        pagesCount_->setText(Count ? (input_.book_ ? tr("%1쪽") : tr("%1개")).arg(Count) : QString());
        if (aiFill_) aiFill_->setEnabled(Values.watermark_);
        scaleChoice_->setEnabled(Values.Enlarges());
        // AI 로 키우지 않으면 앞의 두 가지가 같은 뜻이다. 하나만 보여 준다.
        const bool Original = Values.size_ == QLatin1String("original");
        for (const int Index : {0, 1}) {
            const bool Shown = Values.Enlarges() || Original == (Index == 1);
            size_->setItemText(Index, !Values.Enlarges() ? tr("원본 크기 그대로") : Index ? tr("원본 크기 (키운 뒤 줄이기)") : tr("키운 크기 그대로"));
            if (auto* Model = qobject_cast<QStandardItemModel*>(size_->model())) Model->item(Index)->setEnabled(Shown);
            if (auto* View = qobject_cast<QListView*>(size_->view())) View->setRowHidden(Index, !Shown);
        }
        const bool Box = Values.size_ == QLatin1String("box");
        width_->setVisible(Box || Values.size_ == QLatin1String("width"));
        height_->setVisible(Box || Values.size_ == QLatin1String("height"));
        times_->setVisible(Box);
        percent_->setVisible(Values.size_ == QLatin1String("percent"));
        const bool Lossy = Values.format_ != QLatin1String("png");
        quality_->setVisible(Lossy);
        qualityLabel_->setVisible(Lossy);
        container_->setEnabled(range_ != Scene);
        const bool Cbz = Values.container_ == QLatin1String("cbz");
        const auto First = Items();
        example_->setText(First.isEmpty() ? QString() : tr("예: %1").arg(Cbz ? Values.FileName(input_.title_, 1, 1, {}) + QStringLiteral(".cbz")
            : Values.FileName(First.front().name_, First.front().number_, Count, source_.size()) + QLatin1Char('.') + Values.Suffix()));
        repairPreview();
        refresh();
        refresh_.start(120);
    }
    void ImageExportDialog::refresh()
    {
        const auto Values = Options();
        const auto Error = problem();
        const int Count = range_ == Now ? int(input_.now_.size()) : range_ == Scene ? 1 : int(pages().size());
        QStringList Lines;
        if (!source_.isNull()) {
            const auto Pixels = source_.size(), Output = Values.OutputSize(Pixels);
            Lines << (Values.Enlarges() ? tr("원본 %1 → AI %2").arg(Size(Pixels), Size(Pixels * Values.scale_)) : tr("원본 %1").arg(Size(Pixels)));
            Lines << (Output.isEmpty() ? QString() : tr("저장 %1").arg(Size(Output)))
                + (Count > 1 ? (input_.book_ ? tr(" · %1쪽") : tr(" · %1개")).arg(Count) : QString());
            const bool Known = Values.Enlarges() && cost_ > 0 && costKey_ == Values.model_ + QString::number(Values.scale_);
            Lines << (!Values.Enlarges() ? tr("AI 계산 없음") : Known
                ? tr("AI 계산 %1 (이 컴퓨터에서 잰 값)").arg(Duration(cost_ * Pixels.width() * Pixels.height() / 1e6 * Count)) : tr("AI 계산 시간을 재는 중…"));
        } else Lines << tr("그림을 읽는 중…") << QString() << QString();
        if (watermark_) Lines << (Values.watermark_ && !source_.isNull() ? repairText_ : QString());
        facts_->setText(Lines.join(QLatin1Char('\n')));
        const auto Output = source_.isNull() ? QSize() : Values.OutputSize(source_.size());
        const bool Short = Error.isEmpty() && Values.Enlarges() && Output.width() > source_.width() * Values.scale_;
        // 받는 동안에는 저장만 막는다. 다 받으면 저절로 풀린다.
        const auto Engine = Values.NeedsEngine() ? ImageUpscaleEngineStatus() : QString();
        const auto Fill = Values.NeedsFill() ? ImageFillEngineStatus() : QString();
        const auto Reason = ImageUpscaleRuntime::Instance().Error();
        warning_->setText(!Error.isEmpty() ? Error : !Engine.isEmpty() ? (Reason.isEmpty() ? Engine : tr("%1: %2").arg(Engine, Reason))
            : !Fill.isEmpty() ? tr("%1. AI로 채우기를 끄면 바로 저장할 수 있습니다.").arg(Fill)
            : Short ? tr("모자란 크기는 필터로 더 키웁니다.") : QString());
        warning_->setProperty("error", !Error.isEmpty() || !Reason.isEmpty() || (!Fill.isEmpty() && !ImageUpscaleRuntime::FillModel().Error().isEmpty()));
        save_->setEnabled(Error.isEmpty() && Engine.isEmpty() && Fill.isEmpty() && Count > 0);
    }
    void ImageExportDialog::openPreviewSource()
    {
        const int Item = range_ == Scene ? 1 : 0;
        if (Item == sourceItem_) return;
        sourceItem_ = Item;
        source_ = {};
        const auto Source = previewItem();
        if (!Source.read_) return;
        const auto Generation = ++generation_;
        auto* Watcher = new QFutureWatcher<ImageExportRead>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation] {
            const auto Read = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            if (Generation != generation_) return;
            source_ = Read.image_;
            preview_->center_ = {.5, .5};
            follow_ = true;
            if (source_.isNull()) { preview_->Show({}, {}, tr("변환 뒤"), ImageExportErrorText(Read.error_)); sourceItem_ = -1; return; }
            changed();
        });
        Watcher->setFuture(QtConcurrent::run(ImageWorkerPool().get(), [Source, Stop = stop_] { return Source.read_(Stop->get_token()); }));
    }
    ImageExportSource ImageExportDialog::previewItem() const { return sourceItem_ == 1 ? ImageSceneExportSource(scene_) : input_.now_.value(0); }
    void ImageExportDialog::repairPreview()
    {
        const auto Values = Options();
        if (!Values.watermark_ || source_.isNull()) return;
        const bool Filling = Values.aiFill_ && ImageFillEngineStatus().isEmpty();
        // 껐다 켜거나 다른 값을 바꿔도 이미 고친 그림을 다시 쓴다.
        const auto Key = QStringLiteral("%1 %2").arg(generation_).arg(Filling);
        if (repairKey_ == Key) return;
        repairKey_ = Key;
        repairText_ = tr("워터마크를 찾는 중…");
        repaired_ = {};
        repairStop_->request_stop();
        repairStop_ = std::make_shared<std::stop_source>();
        const auto Repair = std::make_shared<ImageExportRepair>(previewItem(), input_.cleaner_);
        auto* Watcher = new QFutureWatcher<QImage>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Repair, Key, Filling] {
            const auto Image = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            if (Key != repairKey_ || repairStop_->stop_requested()) return;
            if (Image.isNull()) { repairText_ = tr("워터마크를 보정하지 못했습니다."); refresh(); return; }
            const bool Holes = Filling && Repair->HasHoles();
            showRepair(*Repair, Image, Holes);
            if (Holes) fillPreview(Repair, Key);
        });
        Watcher->setFuture(QtConcurrent::run(ImageWorkerPool().get(), [Repair, Filling, Stop = repairStop_] {
            // 미리 보기를 그리지 못한 것으로 프로그램 전체를 끝내지 않는다.
            const auto Token = Stop->get_token();
            try { Repair->Read(Filling, Token); Repair->Repair(Token); return Repair->Result(Token).image_; }
            catch (...) { return QImage(); }
        }));
    }
    void ImageExportDialog::fillPreview(const std::shared_ptr<ImageExportRepair>& Repair, const QString& Key)
    {
        if (!filler_) filler_ = ImageFiller::Shared();
        auto* Watcher = new QFutureWatcher<QImage>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Repair, Key] {
            const auto Image = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            if (Key == repairKey_ && !repairStop_->stop_requested()) showRepair(*Repair, Image, false);
        });
        // 화면용 AI 계산과 차례로 돈다. 창이 사라져도 filler_ 가 이 풀을 기다린다.
        Watcher->setFuture(QtConcurrent::run(upscaler_->Pool(), [Repair, Filler = filler_.get(), Device = Options().device_, Stop = repairStop_] {
            try { Repair->Fill(*Filler, Device, Stop->get_token()); return Repair->Result(Stop->get_token()).image_; }
            catch (...) { return QImage(); }
        }));
    }
    void ImageExportDialog::showRepair(const ImageExportRepair& Repair, const QImage& Image, bool Filling)
    {
        // 채우다 그만두었으면 앞서 되살린 그림을 그대로 보여 준다.
        if (Image.size() == source_.size()) repaired_ = Image;
        const int Repaired = Repair.Repaired(), Filled = Repair.Filled();
        QStringList Parts;
        if (Repaired) Parts << (Filled ? tr("%1곳 보정(AI로 채움 %2곳)").arg(Repaired).arg(Filled) : tr("%1곳 보정").arg(Repaired));
        if (Filling) Parts << tr("AI로 채우는 중…");
        else if (Repair.Covered()) Parts << tr("가려진 %1곳은 그대로 둠").arg(Repair.Covered());
        if (Repair.Kept()) Parts << tr("글자가 있는 %1곳은 일부 남김").arg(Repair.Kept());
        if (!Filling && !Repair.FillError().isEmpty()) Parts << tr("AI로 채우지 못함");
        const auto Place = range_ == Scene ? tr("이 장면") : tr("이 쪽");
        repairText_ = Parts.isEmpty() ? tr("워터마크 · %1에는 보정할 것이 없음").arg(Place) : tr("워터마크 · %1").arg(Parts.join(QStringLiteral(" · ")));
        if (follow_ && !Repair.Area().isEmpty()) {
            const auto Center = QRectF(Repair.Area()).center();
            preview_->center_ = {std::clamp(Center.x() / source_.width(), 0., 1.), std::clamp(Center.y() / source_.height(), 0., 1.)};
        }
        refresh();
        refresh_.start(1);
    }
    void ImageExportDialog::showPart()
    {
        const auto Values = Options();
        const auto Output = source_.isNull() ? QSize() : Values.OutputSize(source_.size());
        if (Output.isEmpty() || !Values.Problem(source_.size()).isEmpty()) return;
        // 엔진을 다 받으면 changed() 가 다시 부른다.
        if (Values.NeedsEngine() && !ImageUpscaleEngineStatus().isEmpty()) { preview_->Show({}, {}, tr("변환 뒤"), tr("waifu2x 엔진이 준비되면 보여 줍니다.")); return; }
        // 그리는 동안 바뀐 값은 끝난 뒤에 한 번 더 그린다.
        if (preview_->property("busy").toBool()) { preview_->setProperty("again", true); return; }
        preview_->setProperty("busy", true);
        QRect Area(QPoint(), preview_->Pane().boundedTo(Output));
        Area.moveTopLeft({std::clamp(qRound(preview_->center_.x() * Output.width()) - Area.width() / 2, 0, Output.width() - Area.width()),
            std::clamp(qRound(preview_->center_.y() * Output.height()) - Area.height() / 2, 0, Output.height() - Area.height())});
        const auto CostKey = Values.model_ + QString::number(Values.scale_);
        const bool Measure = Values.Enlarges() && costKey_ != CostKey;
        auto Name = Values.Enlarges() ? tr("변환 뒤 · %1 %2배").arg(ImageUpscaler::ModelName(Values.model_)).arg(Values.scale_) : tr("변환 뒤 · 필터만");
        if (Values.Enlarges() && Values.size_ == QLatin1String("original")) Name += tr(" → 원본 크기");
        const auto Source = source_, Shown = Values.watermark_ && !repaired_.isNull() ? repaired_ : source_;
        auto* Watcher = new QFutureWatcher<PreviewResult>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Name, CostKey, Measure, Source] {
            const auto Result = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            preview_->setProperty("busy", false);
            if (Source.cacheKey() == source_.cacheKey()) preview_->Show(Result.before_, Result.after_, Name, Result.error_.isEmpty() ? QString() : ImageExportErrorText(Result.error_));
            if (Measure && Result.cost_ > 0) { cost_ = Result.cost_; costKey_ = CostKey; }
            refresh();
            if (preview_->property("again").toBool()) { preview_->setProperty("again", false); refresh_.start(1); }
        });
        // 다른 그림 작업과 같은 풀을 쓰되, 화면용 AI 계산 차례에 끼어들지 않도록 업스케일러의 풀에서 돈다.
        Watcher->setFuture(QtConcurrent::run(upscaler_->Pool(), [Source, Shown, Area, Values, Output, Measure, Adjustment = input_.adjustment_, Stop = stop_, Upscaler = upscaler_.get()] {
            PreviewResult Result;
            ImageRenderRequest Request;
            Request.source_ = Source; Request.sourceRect_ = Source.rect(); Request.outputSize_ = Output; Request.tile_ = Area; Request.stop_ = Stop->get_token();
            Request.sourceToOutput_ = QTransform::fromScale(double(Output.width()) / Source.width(), double(Output.height()) / Source.height());
            Result.before_ = ResampleImage(Request).image_;
            const auto After = RenderImageExportPart(*Upscaler, Shown, Area, Values, Adjustment, Stop->get_token());
            Result.after_ = After.image_; Result.error_ = After.error_;
            if (Measure && Result.error_.isEmpty()) {
                // 준비가 끝난 엔진으로 한 칸을 재서 전체 시간을 어림한다.
                QRect Tile(QPoint(), QSize(364, 364).boundedTo(Source.size()));
                QElapsedTimer Clock;
                Clock.start();
                const auto Timed = Upscaler->Enlarge(Source, Tile, {Values.model_, Values.scale_, Values.device_, true}, Stop->get_token());
                if (Timed.error_.isEmpty()) Result.cost_ = std::max(.01, Clock.nsecsElapsed() / 1e6 / (Tile.width() * Tile.height() / 1e6));
            }
            return Result;
        }));
    }
    void ImageExportDialog::accept()
    {
        refresh();
        if (!save_->isEnabled()) return;
        const auto Values = Options();
        if (!QDir().mkpath(Values.folder_) || !QFileInfo(Values.folder_).isDir()) {
            warning_->setText(ImageExportErrorText(QStringLiteral("image-export-folder")));
            folder_->setFocus();
            return;
        }
        auto Stored = Values;
        // 원본 옆의 '변환' 폴더를 그대로 쓰면 다음 책에서도 그 책 옆에 저장한다.
        if (QDir::cleanPath(Values.folder_).compare(QDir::cleanPath(input_.folder_), Qt::CaseInsensitive) == 0) Stored.folder_.clear();
        // 이번에 고를 수 없던 값은 지난 선택을 지킨다.
        if (!adjust_->isEnabled()) Stored.adjust_ = ImageExportOptions::Load().adjust_;
        if (!watermark_ || !watermark_->isEnabled()) {
            const auto Before = ImageExportOptions::Load();
            Stored.watermark_ = Before.watermark_;
            Stored.aiFill_ = Before.aiFill_;
        }
        if (!container_->isEnabled()) Stored.container_ = ImageExportOptions::Load().container_;
        if (!input_.private_) Stored.Store();
        emit ExportRequested();
        QDialog::accept();
    }
    void ImageExportDialog::done(int Result)
    {
        stop_->request_stop();
        repairStop_->request_stop();
        QDialog::done(Result);
    }
}
