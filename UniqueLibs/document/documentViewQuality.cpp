#include "stdafx.h"
#include "documentViewPane.hpp"
/// 모듈
#include "UniqueLibs/qtMessageDialog.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "documentStatusPopup.hpp"
#include "imageBook.hpp"
#include "imageExportDialog.hpp"
#include "imageExportPicker.hpp"
#include "imageQualityDialogs.hpp"
#include "imageQualityMenus.hpp"
#include "imageQualityPanel.hpp"
#include "imageReadingView.hpp"
#include "image/QImageView.h"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDesktopServices>
#include <QDir>
#include <QHBoxLayout>
#include <QPointer>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        // 화질 패널은 창마다 열고 닫는다. 다음 이미지나 다른 탭으로 옮겨도 그대로 있다.
        constexpr char PanelProperty[] = "hc.imageQualityPanel";
    }
    ImageQualityTarget* DocumentViewPane::qualityTarget() const
    {
        if (!image_) return nullptr;
        if (reading_ && !reading_->isHidden()) return reading_;
        return image_;
    }
    void DocumentViewPane::buildQualityPanel()
    {
        auto* Column = static_cast<QVBoxLayout*>(layout());
        delete imageRow_;
        imageRow_ = new QHBoxLayout;
        imageRow_->setContentsMargins(0, 0, 0, 0);
        imageRow_->setSpacing(0);
        for (QWidget* View : {static_cast<QWidget*>(image_), static_cast<QWidget*>(reading_)}) {
            Column->removeWidget(View);
            imageRow_->addWidget(View, 1);
        }
        delete qualityPanel_;
        qualityPanel_ = new ImageQualityPanel([this] { return qualityTarget(); }, [this](const QString& Id) { runQualityCommand(Id); }, this);
        qualityPanel_->hide();
        imageRow_->addWidget(qualityPanel_);
        Column->addLayout(imageRow_, 1);
        connect(qualityPanel_, &ImageQualityPanel::CloseRequested, this, [this] { showQualityPanel(false); });
        connect(reading_, &ImageReadingView::Changed, qualityPanel_, &ImageQualityPanel::Refresh);
        connect(image_, &QImageView::viewStateChanged, qualityPanel_, &ImageQualityPanel::Refresh);
        connect(&ImageUpscaleSettings::Instance(), &ImageUpscaleSettings::Changed, qualityPanel_, &ImageQualityPanel::Refresh);
        connect(&ImageUpscaleSettings::Instance(), &ImageUpscaleSettings::EngineChanged, qualityPanel_, &ImageQualityPanel::Refresh);
        if (!upscalerKeeper_) upscalerKeeper_ = new ImageUpscalerKeeper(this);
    }
    bool DocumentViewPane::qualityPanelShown() const { return qualityPanel_ && !qualityPanel_->isHidden(); }
    void DocumentViewPane::showQualityPanel(bool Show)
    {
        if (!qualityPanel_ || qualityPanelShown() == Show) return;
        // 빠른 보기는 좁다. 패널이 그림을 다 가리지 않게 하고, 다음 파일에서는 다시 닫혀 있다.
        const bool Compact = property("hc.compactPreview").toBool();
        qualityPanel_->setFixedWidth(Compact ? qBound(200, width() * 3 / 5, ImageQualityPanel::PanelWidth) : ImageQualityPanel::PanelWidth);
        if (!Compact) window()->setProperty(PanelProperty, Show);
        qualityPanel_->setVisible(Show);
        syncImageChrome();
        emit ViewStateChanged();
    }
    void DocumentViewPane::restoreQualityPanel()
    {
        if (!qualityPanel_ || property("hc.compactPreview").toBool()) return;
        if (const bool Show = window()->property(PanelProperty).toBool(); Show != qualityPanelShown()) {
            qualityPanel_->setVisible(Show);
            syncImageChrome();
        }
    }
    bool DocumentViewPane::runQualityCommand(const QString& Id)
    {
        auto* Target = qualityTarget();
        if (!Target) return false;
        if (Id == QLatin1String("image.upscaleToggle")) {
            auto& Settings = ImageUpscaleSettings::Instance();
            Settings.SetEnabled(Target->IsBook(), !Settings.Enabled(Target->IsBook()));
            return true;
        }
        if (Id == QLatin1String("image.qualityPanel")) { showQualityPanel(!qualityPanelShown()); return true; }
        if (Id == QLatin1String("image.qualityPanelOpen")) { showQualityPanel(true); return true; }
        if (Id == QLatin1String("image.upscaleSettings")) { emit WorkspaceCommandRequested(QStringLiteral("app.settings.image")); return true; }
        if (Id == QLatin1String("image.adjustmentSave")) {
            if (SaveImageAdjustmentAs(this, Target->Adjustment()) && qualityPanel_) qualityPanel_->Refresh();
            return true;
        }
        if (Id == QLatin1String("image.adjustmentManage")) {
            const QPointer<ImageQualityPanel> Panel = qualityPanel_;
            ImageAdjustmentPresetDialog(this).exec();
            if (Panel) Panel->Refresh();
            return true;
        }
        if (Id == QLatin1String("image.export")) { if (!property("hc.compactPreview").toBool()) openExport(); return true; }
        if (Id == QLatin1String("image.qualityCompare")) {
            const auto Status = Target->QualityStatus();
            // 창에 다 들어오는 만큼만 원본 화소를 가져온다. 필터가 둘레 화소를 읽으므로 조금 넉넉하게.
            if (Status.source_.isEmpty() || Status.output_.isEmpty()) return true;
            const QSizeF Scale(double(Status.output_.width()) / Status.source_.width(), double(Status.output_.height()) / Status.source_.height());
            const double Dpr = devicePixelRatioF();
            const auto Source = Target->QualitySample(QSize(int(420 * Dpr / 2 / Scale.width()) + 32, int(260 * Dpr / 2 / Scale.height()) + 32));
            if (Source.isNull()) return true;
            const QPointer<DocumentViewPane> Self = this;
            auto* Dialog = new ImageQualityCompareDialog(Source, Scale, Target->QualityFilter(), this);
            Dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(Dialog, &QDialog::accepted, this, [this, Dialog] { if (auto* View = qualityTarget()) View->SetQualityFilter(Dialog->Filter()); });
            Dialog->open();
            return true;
        }
        return false;
    }
    void DocumentViewPane::openExport()
    {
        auto* Target = qualityTarget();
        if (!Target || Target->QualityStatus().source_.isEmpty()) return;
        if (exportDialog_) { exportDialog_->raise(); exportDialog_->activateWindow(); return; }
        if (exportJob_ && !exportDone_) {
            hc::ui::MessageDialog::information(this, tr("변환해서 저장"), tr("이 탭에서 저장하고 있습니다. 끝나거나 취소한 뒤에 다시 여십시오."));
            return;
        }
        ImageExportInput Input;
        Input.book_ = Target->IsBook();
        Input.adjustment_ = Target->Adjustment();
        QString Folder;
        if (Input.book_) {
            Input.pages_ = reading_->Book();
            Input.current_ = reading_->CurrentPage();
            Input.private_ = reading_->State()["private"].toBool();
            for (const int Page : reading_->ShownPages()) Input.now_.append(ImageBookExportSource(Input.pages_, Page));
            const QFileInfo Info(Input.pages_->path_);
            Input.title_ = Info.isDir() ? Info.fileName() : Info.completeBaseName();
            Folder = Info.isDir() ? Info.absoluteFilePath() : Info.absolutePath();
            Input.cleaner_ = reading_->WatermarkCleaner(&Input.cleanerReason_);
        } else {
            const auto Path = readingPath_.isEmpty() ? originalImagePath_ : readingPath_;
            ImageExportSource Now;
            Now.name_ = QFileInfo(readingEntry_.isEmpty() ? Path : readingEntry_).completeBaseName();
            Now.origin_ = Path; // 화면은 임시 사본을 읽을 수 있다. 지킬 것은 진짜 원본이다.
            Now.number_ = 1;
            Now.read_ = [Read = image_->ContentReader()](std::stop_token) -> ImageExportRead {
                const auto Image = Read();
                return {Image, Image.isNull() ? QStringLiteral("image-export-read") : QString()};
            };
            Input.now_ = {Now};
            Input.title_ = Now.name_;
            // 압축 파일 안이나 편집한 이미지는 옆의 파일을 따라가지 않는다.
            if (!archiveFolderNavigation_ && readingEntry_.isEmpty() && QFileInfo(Path).isFile()) Input.file_ = Path;
            Folder = QFileInfo(Path).absolutePath();
        }
        // 압축을 풀어 둔 임시 폴더는 곧 지워진다.
        if (Folder.isEmpty() || !QFileInfo(Folder).isDir() || (Folder + QLatin1Char('/')).startsWith(QDir::tempPath() + QLatin1Char('/'), Qt::CaseInsensitive))
            Folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        Input.folder_ = QDir(Folder).filePath(tr("변환"));
        const auto Adjustment = Input.adjustment_;
        const auto Title = Input.title_;
        auto* Dialog = new ImageExportDialog(std::move(Input), this);
        exportDialog_ = Dialog;
        connect(Dialog, &QDialog::finished, Dialog, &QObject::deleteLater);
        connect(Dialog, &ImageExportDialog::SceneRequested, this, &DocumentViewPane::pickScene);
        connect(Dialog, &ImageExportDialog::ExportRequested, this, [this, Dialog, Adjustment, Title] { startExport(Dialog->Items(), Dialog->Options(), Adjustment, Title, Dialog->Cleaner()); });
        Dialog->open();
    }
    bool DocumentViewPane::PickingScene() const { return findChild<ImageSceneSelector*>("imageSceneSelector") != nullptr; }
    void DocumentViewPane::pickScene()
    {
        auto* Target = qualityTarget();
        if (!Target || !exportDialog_) return;
        const auto Options = exportDialog_->Options();
        auto* Selector = new ImageSceneSelector(Target, Options.Enlarges() && Options.size_ != QLatin1String("original") ? Options.scale_ : 1, {});
        const auto Finish = [this, Selector, Target](bool Accepted) {
            QList<ImageScenePart> Parts;
            if (Accepted) {
                const auto Now = !Target->IsBook() && exportDialog_ ? exportDialog_->NowSource() : ImageExportSource{};
                for (const auto& Slice : Selector->Slices())
                    Parts.append({Target->IsBook() ? ImageBookExportSource(reading_->Book(), Slice.page_) : Now, Slice.source_, Slice.shown_});
            }
            Selector->hide();
            Selector->setObjectName({});
            Selector->deleteLater();
            if (!exportDialog_) return;
            exportDialog_->SetScene(Parts);
            exportDialog_->open();
        };
        connect(Selector, &ImageSceneSelector::Accepted, this, [Finish] { Finish(true); });
        connect(Selector, &ImageSceneSelector::Cancelled, this, [Finish] { Finish(false); });
    }
    void DocumentViewPane::startExport(const QList<ImageExportSource>& Items, const ImageExportOptions& Options, const ImageAdjustment& Adjustment, const QString& Title,
        const std::shared_ptr<ImageWatermarkCleaner>& Cleaner)
    {
        if (Items.isEmpty()) return;
        delete exportJob_;
        auto* Job = new ImageExportJob(Items, Options, Adjustment, Title, Cleaner, this);
        exportJob_ = Job;
        exportDone_ = false;
        exportToken_ = QStringLiteral("export:") + QUuid::createUuid().toString(QUuid::Id128);
        const bool Book = Items.front().number_ > 0 && !Items.front().entry_.isEmpty();
        const auto Tell = [this, Token = exportToken_, Count = Items.size(), Book](double Fraction, int Done, qint64 Remaining) {
            DocumentProgress Progress;
            Progress.kind_ = DocumentProgress::Kind::Export;
            Progress.token_ = Token;
            Progress.label_ = Count == 1 ? tr("변환해서 저장") : (Book ? tr("변환해서 저장 · %1 / %2쪽") : tr("변환해서 저장 · %1 / %2개")).arg(Done).arg(Count);
            if (Remaining >= 60'000) Progress.label_ += tr(" · 약 %1분").arg((Remaining + 30'000) / 60'000);
            else if (Remaining >= 5'000) Progress.label_ += tr(" · 약 %1초").arg((Remaining + 2'500) / 5'000 * 5);
            Progress.fraction_ = Fraction;
            emit ImageExportProgressed(Progress);
        };
        connect(Job, &ImageExportJob::Progress, this, Tell);
        connect(Job, &ImageExportJob::Finished, this, [this, Job, Token = exportToken_] {
            exportDone_ = true;
            const auto& Report = Job->Report();
            DocumentProgressResult Result;
            Result.success_ = Report.error_.isEmpty();
            Result.doneLabel_ = tr("저장 완료");
            if (!Result.success_) {
                Result.failureSummary_ = tr("저장 실패 · %1").arg(ImageExportErrorText(Report.error_));
                Result.failureDetail_ = ImageExportErrorText(Report.error_) + QLatin1Char('\n') + QDir::toNativeSeparators(Job->Options().folder_);
            }
            emit ImageExportFinished(Token, Result);
            emit ViewStateChanged();
        });
        Tell(0, 0, -1);
        Job->Start();
        emit ViewStateChanged();
    }
    void DocumentViewPane::CancelImageExport() { if (exportJob_) exportJob_->Cancel(); }
    QString DocumentViewPane::exportStatus() const
    {
        if (!exportJob_ || !exportDone_) return {};
        const auto& Report = exportJob_->Report();
        const bool Book = !exportJob_->Items().front().entry_.isEmpty();
        const auto Count = [Book](qsizetype Value) { return (Book ? tr("%1쪽") : tr("%1개")).arg(Value); };
        if (!Report.error_.isEmpty()) return tr("⚠ 저장 실패");
        if (!Report.failures_.isEmpty()) return tr("⚠ %1 저장, %2 실패").arg(Count(Report.saved_), Count(Report.failures_.size()));
        if (Report.cancelled_) return tr("저장 취소 · %1 저장함").arg(Count(Report.saved_));
        if (!Report.warnings_.isEmpty()) {
            const bool Damaged = std::all_of(Report.warnings_.cbegin(), Report.warnings_.cend(), [](const auto& Item) { return Item.error_ == QLatin1String("image-export-damaged"); });
            return (Damaged ? tr("⚠ %1 저장, %2 손상") : tr("⚠ %1 저장, %2 확인 필요")).arg(Count(Report.saved_), Count(Report.warnings_.size()));
        }
        if (Report.skipped_) return tr("%1 저장, %2 건너뜀").arg(Count(Report.saved_), Count(Report.skipped_));
        return tr("%1 저장함").arg(Count(Report.saved_));
    }
    bool DocumentViewPane::openQualityPicker(const QString& Id, QWidget* Anchor)
    {
        if (Id == QLatin1String("exportResult") && exportJob_ && exportDone_) {
            const auto& Report = exportJob_->Report();
            const auto Folder = exportJob_->Options().folder_;
            const bool Archive = exportJob_->Options().container_ == QLatin1String("cbz");
            auto* Popup = DocumentStatusPopup::Open(Anchor, tr("변환해서 저장"));
            auto* Note = Popup->AddNote(Popup->Root(), exportStatus() + QLatin1Char('\n')
                + (Report.error_.isEmpty() ? QDir::toNativeSeparators(Report.files_.size() == 1 ? Report.files_.front() : Folder) : ImageExportErrorText(Report.error_)));
            Note->setObjectName("exportResultNote");
            QList<QPair<QString, QString>> Rows;
            for (const auto* List : {&Report.failures_, &Report.warnings_})
                for (const auto& Item : *List) Rows.append({Item.name_, ImageExportErrorText(Item.error_)});
            if (!Rows.isEmpty()) Popup->AddList(Popup->Root(), Rows, -1, [](int) {});
            const QPointer<DocumentViewPane> Pane = this;
            if (!Report.files_.isEmpty()) Popup->AddAction(Popup->Root(), tr("폴더 열기"), {}, [Folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(Folder)); });
            if (!Report.failures_.isEmpty() || !Report.error_.isEmpty())
                Popup->AddAction(Popup->Root(), Archive || !Report.error_.isEmpty() ? tr("처음부터 다시") : tr("실패한 것만 다시"), {}, [Pane, Whole = Archive || !Report.error_.isEmpty()] {
                    if (!Pane || !Pane->exportJob_) return;
                    const auto Before = Pane->exportJob_->Items();
                    QList<ImageExportSource> Items;
                    if (Whole) Items = Before;
                    else for (const auto& Failure : Pane->exportJob_->Report().failures_) Items.append(Before[Failure.item_]);
                    const auto Options = Pane->exportJob_->Options();
                    const auto Adjustment = Pane->exportJob_->Adjustment();
                    const auto Title = Pane->exportJob_->BookName();
                    const auto Cleaner = Pane->exportJob_->Cleaner();
                    Pane->startExport(Items, Options, Adjustment, Title, Cleaner);
                });
            Popup->AddAction(Popup->Root(), tr("알림 지우기"), {}, [Pane] { if (Pane && Pane->exportDone_) { delete Pane->exportJob_; emit Pane->ViewStateChanged(); } });
            Popup->ShowAbove();
            return true;
        }
        auto* Target = qualityTarget();
        if (!Target) return false;
        const QPointer<DocumentViewPane> Self = this;
        const QPointer<QWidget> Place = Anchor;
        const auto Run = [Self](const QString& Command) { return [Self, Command] { if (Self) Self->runQualityCommand(Command); }; };
        if (Id == QLatin1String("resample") || Id == QLatin1String("resample.advanced")) {
            const bool Advanced = Id == QLatin1String("resample.advanced");
            auto* Popup = DocumentStatusPopup::Open(Anchor, Advanced ? tr("고급 필터") : tr("보기 품질"));
            const auto Status = Target->QualityStatus();
            const auto Text = [](const ImageQualityStatus& Now) {
                if (Now.source_.isEmpty()) return QString();
                return DocumentViewPane::tr("원본 %1 × %2 → 화면 %3 × %4 · %5 적용 중").arg(Now.source_.width()).arg(Now.source_.height())
                    .arg(Now.output_.width()).arg(Now.output_.height()).arg(Now.applied_);
            };
            auto* Note = Popup->AddNote(Popup->Root(), Text(Status));
            Note->setObjectName("resampleApplied");
            QStringList Ids;
            QList<QPair<QString, QString>> Items;
            if (Advanced) for (const auto& Filter : ImageFilterRegistry::Filters()) { if (Filter.id_ != QLatin1String("pixels")) { Ids << Filter.id_; Items.append({Filter.label_, {}}); } }
            else for (const auto& Filter : CommonImageFilters()) { Ids << Filter; Items.append({Filter == QLatin1String("auto") ? tr("자동 (권장)") : ImageFilterName(Filter), ImageFilterDescription(Filter)}); }
            const auto Current = Target->QualityFilter().isEmpty() ? QStringLiteral("auto") : Target->QualityFilter();
            // 골라도 닫지 않는다: 그림을 보면서 바로 견준다.
            Popup->AddList(Popup->Root(), Items, int(Ids.indexOf(Current)), [Self, Ids, Text, Note = QPointer<QLabel>(Note)](int Index) {
                auto* View = Self ? Self->qualityTarget() : nullptr;
                if (!View) return;
                View->SetQualityFilter(Ids.value(Index));
                if (Note) Note->setText(Text(View->QualityStatus()));
                emit Self->ViewStateChanged();
            });
            const auto Other = Advanced ? QStringLiteral("resample") : QStringLiteral("resample.advanced");
            Popup->AddAction(Popup->Root(), Advanced ? tr("기본 목록으로") : tr("고급 필터 %1개…").arg(ImageFilterRegistry::Filters().size() - 1), {}, [Self, Place, Other] {
                if (Self && Place) Self->OpenStatusPicker(Other, Place);
            });
            Popup->AddAction(Popup->Root(), tr("나란히 비교…"), {}, Run(QStringLiteral("image.qualityCompare")));
            Popup->ShowAbove();
            return true;
        }
        if (Id == QLatin1String("upscale")) {
            auto& Settings = ImageUpscaleSettings::Instance();
            const bool Books = Target->IsBook();
            auto* Popup = DocumentStatusPopup::Open(Anchor, tr("AI 업스케일"));
            Popup->AddNote(Popup->Root(), ImageUpscaleStatus(Target->QualityStatus()));
            Popup->AddCheck(Popup->Root(), Books ? tr("만화 · 웹툰에서 사용") : tr("일반 이미지에서 사용"), Settings.Enabled(Books),
                [Books](bool On) { ImageUpscaleSettings::Instance().SetEnabled(Books, On); });
            const auto Models = ImageUpscaler::Models();
            QList<QPair<QString, QString>> Rows;
            for (const auto& Model : Models)
                Rows.append({ImageUpscaler::ModelName(Model), Model == QLatin1String("waifu2x") ? tr("흑백 만화에 강함 · 느림") : tr("빠름 · 기본값")});
            Popup->AddList(Popup->Root(), Rows, int(Models.indexOf(Settings.Options().model_)), [Models](int Index) { ImageUpscaleSettings::Instance().SetModel(Models.value(Index)); });
            Popup->AddChips(Popup->Root(), {tr("2배"), tr("3배"), tr("4배")}, Settings.Options().scale_ - 2, [](int Index) { ImageUpscaleSettings::Instance().SetScale(Index + 2); });
            if (!property("hc.compactPreview").toBool()) Popup->AddAction(Popup->Root(), tr("변환해서 저장…"), {}, Run(QStringLiteral("image.export")));
            Popup->AddAction(Popup->Root(), tr("AI 업스케일 설정…"), {}, Run(QStringLiteral("image.upscaleSettings")));
            Popup->ShowAbove();
            return true;
        }
        if (Id == QLatin1String("adjustment")) {
            const auto Value = Target->Adjustment();
            auto* Popup = DocumentStatusPopup::Open(Anchor, tr("화질 보정"));
            const auto Presets = ImageAdjustmentPresets();
            QList<QPair<QString, QString>> Rows{{tr("없음"), {}}};
            int Current = Value.IsNeutral() ? 0 : -1;
            for (const auto& Preset : Presets) {
                if (Current < 0 && Preset.value_.Key() == Value.Key()) Current = int(Rows.size());
                Rows.append({Preset.name_, {}});
            }
            Popup->AddList(Popup->Root(), Rows, Current, [Self, Presets](int Index) {
                auto* View = Self ? Self->qualityTarget() : nullptr;
                if (View) View->SetAdjustment(Index <= 0 ? ImageAdjustment{} : Presets.value(Index - 1).value_);
            });
            Popup->AddAction(Popup->Root(), tr("화질 패널 열기"), {}, Run(QStringLiteral("image.qualityPanelOpen")));
            Popup->AddNote(Popup->Root(), Target->IsBook() ? tr("이 책에 저장됩니다.") : tr("이 창에서만 유지됩니다. 파일은 바뀌지 않습니다."));
            Popup->ShowAbove();
            return true;
        }
        return false;
    }
}
