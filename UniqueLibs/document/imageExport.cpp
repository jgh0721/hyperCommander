#include "stdafx.h"
#include "imageExport.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "core/AppSettings.h"
#include "imageBook.hpp"
#include "imageQuality.hpp"
#include "imageResampler.hpp"
#include "imageUpscaler.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <zlib.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageWriter>
#include <QJsonDocument>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <QThread>
#include <QtEndian>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        constexpr char SettingsKey[] = "imageView/export";
        QString Tr(const char* Text) { return QCoreApplication::translate("ImageExport", Text); }
        QString SafeName(QString Name)
        {
            Name.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]")), QStringLiteral("_"));
            Name = Name.trimmed();
            Name.remove(QRegularExpression(QStringLiteral("[. ]+$")));
            static const QRegularExpression Device(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"), QRegularExpression::CaseInsensitiveOption);
            if (Device.match(Name).hasMatch()) Name.prepend(QLatin1Char('_'));
            return Name.isEmpty() ? QStringLiteral("image") : Name;
        }
        // 책 안의 폴더 이름. 원본 압축 파일이 적어 둔 경로를 그대로 믿지 않는다.
        QString SafeFolder(const QString& Path)
        {
            QString Result;
            for (const auto& Part : Path.split(QLatin1Char('/'), Qt::SkipEmptyParts))
                if (const auto Name = Part.trimmed(); !Name.isEmpty() && Name != QLatin1String(".") && Name != QLatin1String("..")) Result += SafeName(Name) + QLatin1Char('/');
            return Result;
        }
        // 멈추라고 하면 쓰기가 실패해, 큰 그림을 압축하던 것도 바로 그만둔다.
        class StoppableBuffer final : public QBuffer
        {
        public:
            StoppableBuffer(QByteArray* Bytes, std::stop_token Stop) : QBuffer(Bytes), stop_(std::move(Stop)) {}
        protected:
            qint64 writeData(const char* Data, qint64 Size) override { return stop_.stop_requested() ? -1 : QBuffer::writeData(Data, Size); }
        private:
            std::stop_token stop_;
        };
        QString PathKey(const QString& Path) { return QDir::fromNativeSeparators(QDir::cleanPath(QFileInfo(Path).absoluteFilePath())).toLower(); }

        // 압축하지 않은 ZIP 을 앞에서부터 이어 쓴다. 이미지는 이미 압축돼 있다. 책 전체를 메모리에 두지 않고, 4 GB 를 넘으면 ZIP64 로 쓴다.
        class StoredBookWriter
        {
        public:
            explicit StoredBookWriter(QIODevice& Device) : device_(Device) {}
            bool Add(const QString& Path, const QByteArray& Data)
            {
                const auto Name = Path.toUtf8();
                const auto Crc = quint32(crc32(0, reinterpret_cast<const Bytef*>(Data.constData()), uInt(Data.size())));
                QByteArray Local;
                put32(Local, 0x04034b50); common(Local, 20, Crc, Data.size(), Name.size()); put16(Local, 0);
                Local += Name;
                const bool Wide = offset_ >= Limit32;
                put32(central_, 0x02014b50); put16(central_, 20); common(central_, Wide ? 45 : 20, Crc, Data.size(), Name.size());
                put16(central_, Wide ? 12 : 0); put16(central_, 0); put16(central_, 0); put16(central_, 0); put32(central_, 0);
                put32(central_, Wide ? 0xffffffffu : quint32(offset_));
                central_ += Name;
                if (Wide) { put16(central_, 1); put16(central_, 8); put64(central_, offset_); }
                ++count_;
                return write(Local) && write(Data);
            }
            bool Finish()
            {
                const auto Start = offset_, Size = quint64(central_.size());
                if (!write(central_)) return false;
                QByteArray End;
                const bool Wide = Start >= Limit32 || Size >= Limit32 || count_ >= 0xffff;
                if (Wide) {
                    put32(End, 0x06064b50); put64(End, 44); put16(End, 45); put16(End, 45); put32(End, 0); put32(End, 0);
                    put64(End, count_); put64(End, count_); put64(End, Size); put64(End, Start);
                    put32(End, 0x07064b50); put32(End, 0); put64(End, Start + Size); put32(End, 1);
                }
                const auto Count = quint16(Wide ? 0xffff : count_);
                put32(End, 0x06054b50); put16(End, 0); put16(End, 0); put16(End, Count); put16(End, Count);
                put32(End, Wide ? 0xffffffffu : quint32(Size)); put32(End, Wide ? 0xffffffffu : quint32(Start)); put16(End, 0);
                return write(End);
            }
        private:
            static constexpr quint64 Limit32 = 0xffffffffu;
            static void put16(QByteArray& To, quint16 Value) { Value = qToLittleEndian(Value); To.append(reinterpret_cast<const char*>(&Value), 2); }
            static void put32(QByteArray& To, quint32 Value) { Value = qToLittleEndian(Value); To.append(reinterpret_cast<const char*>(&Value), 4); }
            static void put64(QByteArray& To, quint64 Value) { Value = qToLittleEndian(Value); To.append(reinterpret_cast<const char*>(&Value), 8); }
            // 버전 · UTF-8 이름 · 압축 없음 · 1980-01-01 · CRC · 크기 · 이름 길이
            static void common(QByteArray& To, quint16 Version, quint32 Crc, qsizetype Size, qsizetype Name)
            {
                put16(To, Version); put16(To, 0x0800); put16(To, 0); put16(To, 0); put16(To, 0x0021);
                put32(To, Crc); put32(To, quint32(Size)); put32(To, quint32(Size)); put16(To, quint16(Name));
            }
            bool write(const QByteArray& Bytes) { offset_ += quint64(Bytes.size()); return device_.write(Bytes) == Bytes.size(); }
            QIODevice& device_;
            QByteArray central_;
            quint64 offset_ = 0, count_ = 0;
        };
        // 큰 그림 여러 장을 한꺼번에 펼치지 않는다. 단위는 백만 화소.
        class PixelBudget
        {
        public:
            static constexpr int Whole = 256;
            void Take(int Amount) { std::unique_lock Lock(mutex_); ready_.wait(Lock, [&] { return used_ == 0 || used_ + Amount <= Whole; }); used_ += Amount; }
            void Give(int Amount) { { std::lock_guard Lock(mutex_); used_ -= Amount; } ready_.notify_all(); }
            class Share
            {
            public:
                Share(PixelBudget& Budget, int Amount) : budget_(Budget), amount_(Amount) { budget_.Take(amount_); }
                ~Share() { budget_.Give(amount_); }
                Q_DISABLE_COPY_MOVE(Share)
            private:
                PixelBudget& budget_;
                const int amount_;
            };
        private:
            std::mutex mutex_;
            std::condition_variable ready_;
            int used_ = 0;
        };
    }
    QJsonObject ImageExportOptions::Json() const
    {
        return {{"model", model_}, {"scale", scale_}, {"size", size_}, {"width", width_}, {"height", height_}, {"percent", percent_},
            {"watermark", watermark_}, {"aiFill", aiFill_}, {"filter", filter_}, {"adjust", adjust_}, {"format", format_}, {"quality", quality_}, {"container", container_},
            {"name", name_}, {"conflict", conflict_}, {"folder", folder_}};
    }
    ImageExportOptions ImageExportOptions::FromJson(const QJsonObject& Object)
    {
        auto Values = hc::defaults::edit::ImageExport();
        for (auto It = Object.begin(); It != Object.end(); ++It) if (Values.contains(It.key()) && Values[It.key()].type() == It->type()) Values[It.key()] = *It;
        const auto One = [&](const char* Key, const QStringList& Known) {
            const auto Value = Values[QLatin1String(Key)].toString();
            return Known.contains(Value) ? Value : hc::defaults::edit::ImageExport()[QLatin1String(Key)].toString();
        };
        ImageExportOptions Result;
        Result.model_ = One("model", ImageUpscaler::Models() + QStringList{QStringLiteral("none")});
        Result.scale_ = std::clamp(Values["scale"].toInt(), 2, 4);
        Result.size_ = One("size", {"scale", "original", "width", "height", "box", "percent"});
        Result.width_ = Values["width"].toInt(); Result.height_ = Values["height"].toInt(); Result.percent_ = Values["percent"].toDouble();
        Result.filter_ = One("filter", {"auto", "lanczos3", "mitchellNetravali"});
        Result.watermark_ = Values["watermark"].toBool(); Result.aiFill_ = Values["aiFill"].toBool();
        Result.adjust_ = Values["adjust"].toBool();
        Result.format_ = One("format", {"png", "jpeg", "webp"});
        Result.quality_ = std::clamp(Values["quality"].toInt(), 1, 100);
        Result.container_ = One("container", {"files", "cbz"});
        Result.name_ = Values["name"].toString(); Result.conflict_ = One("conflict", {"number", "skip", "overwrite"});
        Result.folder_ = Values["folder"].toString();
        return Result;
    }
    ImageExportOptions ImageExportOptions::Load()
    {
        auto Stored = QJsonDocument::fromJson(AppSettings().value(SettingsKey).toString().toUtf8()).object();
        if (Stored.isEmpty()) {
            // 처음에는 화면용 설정의 모델과 배율로 시작한다.
            const auto& Shown = ImageUpscaleSettings::Instance().Options();
            Stored = {{"model", Shown.model_}, {"scale", Shown.scale_}};
        }
        // 아직 고른 적이 없으면 화면용 설정을 따른다.
        if (!Stored.contains("aiFill")) Stored["aiFill"] = ImageUpscaleSettings::Instance().AiFill();
        return FromJson(Stored);
    }
    void ImageExportOptions::Store() const
    {
        AppSettings Settings;
        Settings.setValue(SettingsKey, QString::fromUtf8(QJsonDocument(Json()).toJson(QJsonDocument::Compact)));
    }
    QSize ImageExportOptions::OutputSize(QSize Source) const
    {
        if (Source.isEmpty()) return {};
        const double Wide = double(width_) / Source.width(), High = double(height_) / Source.height();
        const double Ratio = size_ == QLatin1String("width") ? Wide : size_ == QLatin1String("height") ? High : size_ == QLatin1String("box") ? std::min(Wide, High)
            : size_ == QLatin1String("percent") ? percent_ / 100 : size_ != QLatin1String("original") && Enlarges() ? scale_ : 1;
        if (!(Ratio > 0) || Ratio * std::max(Source.width(), Source.height()) > 1e6) return {};
        return {std::max(1, qRound(Source.width() * Ratio)), std::max(1, qRound(Source.height() * Ratio))};
    }
    QString ImageExportOptions::Problem(QSize Source) const
    {
        const auto Size = OutputSize(Source);
        if (Size.isEmpty()) return QStringLiteral("image-export-number");
        if (std::max(Size.width(), Size.height()) > SideLimit()) return QStringLiteral("image-export-side");
        // 키운 그림과 저장할 그림은 각각 4바이트 화소로 메모리에 펼친다.
        constexpr qint64 PixelLimit = 512ll * 1024 * 1024;
        const qint64 Enlarged = Enlarges() ? qint64(Source.width()) * Source.height() * scale_ * scale_ : 0;
        if (std::max(Enlarged, qint64(Size.width()) * Size.height()) > PixelLimit) return QStringLiteral("image-export-pixels");
        return {};
    }
    QString ImageExportOptions::FileName(const QString& Name, int Number, int Count, QSize Source) const
    {
        if (Source.isEmpty()) Source = sample_;
        const auto Size = OutputSize(Source);
        const double Ratio = Source.isEmpty() || Size.isEmpty() ? 1 : double(Size.width()) / Source.width();
        auto Text = name_.trimmed().isEmpty() ? hc::defaults::edit::ImageExport()["name"].toString() : name_;
        Text.replace(QStringLiteral("{이름}"), Name);
        Text.replace(QStringLiteral("{번호}"), QString::number(Number).rightJustified(std::max(3, int(QString::number(Count).size())), QLatin1Char('0')));
        Text.replace(QStringLiteral("{배율}"), QString::number(std::round(Ratio * 100) / 100, 'g', 4));
        return SafeName(Text);
    }

    ImageExportSource ImageBookExportSource(const std::shared_ptr<ImageBook>& Book, int Page)
    {
        if (!Book || Page < 0 || Page >= Book->pages_.size()) return {};
        const auto& Item = Book->pages_[Page];
        ImageExportSource Result;
        Result.name_ = QFileInfo(Item.name_).completeBaseName();
        if (Item.subpage_ > 0) Result.name_ += QStringLiteral("_%1").arg(Item.subpage_ + 1);
        Result.origin_ = Item.file_.isEmpty() ? Book->path_ : Item.file_;
        Result.book_ = Book;
        Result.entry_ = Item.name_;
        Result.number_ = Page + 1;
        Result.read_ = [Book, Page](std::stop_token Stop) -> ImageExportRead {
            storage::OperationContext Context;
            Context.stopToken_ = Stop;
            const auto Read = ReadImagePage(Book, Page, Context);
            if (!Read.HasValue()) return {{}, QString::fromStdString(Read.Failure().code_)};
            if (Read.Value().image_.isNull()) return {{}, QStringLiteral("image-export-read")};
            return {Read.Value().image_, {}, Read.Value().warning_};
        };
        return Result;
    }

    namespace
    {
        struct SceneLayout { QSize size_; QList<QRect> parts_; };
        // 이어진 조각을 원본 화소에 맞춰 놓는다. 배율이 같은 조각은 화소를 그대로 옮긴다.
        SceneLayout LayoutScene(const QList<ImageScenePart>& Parts)
        {
            SceneLayout Result;
            if (Parts.isEmpty()) return Result;
            const auto Density = [](const ImageScenePart& Part) { return Part.region_.width() / std::max(1e-6, Part.shown_.width()); };
            double Factor = 0;
            for (const auto& Part : Parts) Factor = std::max(Factor, Density(Part));
            const auto& First = Parts.front().shown_;
            const bool Down = Parts.size() == 1 || std::abs(Parts[1].shown_.center().y() - First.center().y()) > std::abs(Parts[1].shown_.center().x() - First.center().x());
            QRectF Whole;
            for (const auto& Part : Parts) Whole |= Part.shown_;
            int At = 0;
            for (int Index = 0; Index < Parts.size(); ++Index) {
                const auto& Part = Parts[Index];
                const double Scale = Factor / Density(Part);
                const auto Size = std::abs(Scale - 1) < .002 ? Part.region_.size()
                    : QSize(std::max(1, qRound(Part.region_.width() * Scale)), std::max(1, qRound(Part.region_.height() * Scale)));
                if (Index) {
                    const auto& Before = Parts[Index - 1].shown_;
                    At += std::max(0, qRound((Down ? Part.shown_.top() - Before.bottom() : Part.shown_.left() - Before.right()) * Factor));
                }
                const int Across = std::max(0, qRound((Down ? Part.shown_.left() - Whole.left() : Part.shown_.top() - Whole.top()) * Factor));
                Result.parts_.append(QRect(Down ? QPoint(Across, At) : QPoint(At, Across), Size));
                At += Down ? Size.height() : Size.width();
                Result.size_ = Result.size_.expandedTo({Result.parts_.back().right() + 1, Result.parts_.back().bottom() + 1});
            }
            return Result;
        }
    }
    QSize ImageSceneSize(const QList<ImageScenePart>& Parts) { return LayoutScene(Parts).size_; }
    ImageExportSource ImageSceneExportSource(const QList<ImageScenePart>& Parts)
    {
        if (Parts.isEmpty()) return {};
        auto Result = Parts.front().source_;
        Result.name_ += Tr("_장면");
        for (const auto& Part : Parts) Result.parts_.push_back(Part.source_);
        Result.join_ = [Parts](const std::function<ImageExportRead(int)>& Page, std::stop_token Stop) -> ImageExportRead {
            const auto Layout = LayoutScene(Parts);
            QImage Canvas;
            QString Warning;
            for (int Index = 0; Index < Parts.size(); ++Index) {
                const auto& Part = Parts[Index];
                const auto Read = Page(Index);
                if (!Read.error_.isEmpty()) return Read;
                if (Warning.isEmpty()) Warning = Read.warning_;
                const auto Region = Part.region_.intersected(Read.image_.rect());
                if (Region.isEmpty()) return {{}, QStringLiteral("image-export-read")};
                auto Piece = Read.image_.copy(Region);
                if (Parts.size() == 1) return {Piece, {}, Warning};
                const auto Place = Layout.parts_[Index];
                if (Piece.size() != Place.size()) {
                    ImageRenderRequest Request;
                    Request.source_ = Piece; Request.sourceRect_ = Piece.rect(); Request.outputSize_ = Place.size(); Request.stop_ = Stop;
                    Request.sourceToOutput_ = QTransform::fromScale(double(Place.width()) / Piece.width(), double(Place.height()) / Piece.height());
                    const auto Scaled = ResampleImage(Request);
                    if (!Scaled.error_.isEmpty()) return {{}, Scaled.error_};
                    Piece = Scaled.image_;
                }
                if (Canvas.isNull()) {
                    Canvas = QImage(Layout.size_, QImage::Format_RGB32);
                    if (Canvas.isNull()) return {{}, QStringLiteral("image-export-memory")};
                    Canvas.fill(Qt::white);
                    Canvas.setColorSpace(Piece.colorSpace().isValid() && Piece.colorSpace().colorModel() == QColorSpace::ColorModel::Rgb ? Piece.colorSpace() : QColorSpace(QColorSpace::SRgb));
                }
                if (Piece.colorSpace().isValid() && Piece.colorSpace() != Canvas.colorSpace()) Piece.convertToColorSpace(Canvas.colorSpace(), QImage::Format_ARGB32_Premultiplied);
                QPainter(&Canvas).drawImage(Place.topLeft(), Piece);
            }
            return {Canvas, {}, Warning};
        };
        Result.read_ = [Parts, Join = Result.join_](std::stop_token Stop) { return Join([&](int Index) { return Parts[Index].source_.read_(Stop); }, Stop); };
        return Result;
    }

    ImageExportRepair::ImageExportRepair(ImageExportSource Source, std::shared_ptr<ImageWatermarkCleaner> Cleaner) : source_(std::move(Source)), cleaner_(std::move(Cleaner))
    {
        // 쪽 번호는 1부터 센다.
        if (source_.parts_.empty()) parts_.push_back({source_.number_ - 1});
        for (const auto& Page : source_.parts_) parts_.push_back({Page.number_ - 1});
    }
    void ImageExportRepair::Read(bool Filling, std::stop_token Stop)
    {
        cleaner_->Learn(Stop);
        for (auto& Item : parts_) {
            if (Stop.stop_requested()) { Item.read_.error_ = QStringLiteral("image-export-cancelled"); continue; }
            const auto Page = cleaner_->Read(Item.index_, Stop);
            Item.read_ = {Page.image_, Page.error_, Page.warning_};
            if (Page.error_.isEmpty()) Item.task_ = cleaner_->Gather(Item.index_, Page, Filling, Stop);
        }
    }
    void ImageExportRepair::Repair(std::stop_token Stop)
    {
        using State = watermark::MarkRepair::State;
        for (auto& Item : parts_) {
            if (!Item.task_ || Stop.stop_requested()) continue;
            const bool Fixed = Item.task_->fixed_;
            auto Task = std::exchange(Item.task_, std::nullopt); // 다 쓰면 이웃 쪽의 화소를 놓는다.
            Item.outcome_ = cleaner_->Repair(Item.index_, std::move(*Task), Stop);
            const auto& Done = Item.outcome_;
            Item.result_ = Done.display_;
            QRect Area;
            if (!Done.display_.isNull() && (Fixed || Done.automatic_)) {
                ++repaired_;
                if (Done.automatic_) Area = Done.rule_.Map(Done.rule_.area_, Item.read_.image_.size());
            }
            for (const auto& Mark : Done.items_) {
                if (Mark.state_ == State::Absent) continue;
                ++(Mark.state_ == State::Covered ? covered_ : Mark.state_ == State::Text ? kept_ : repaired_);
                if (Area.isEmpty()) Area = Mark.area_;
            }
            if (source_.parts_.empty()) area_ = Area;
        }
    }
    bool ImageExportRepair::HasHoles() const
    {
        return std::any_of(parts_.cbegin(), parts_.cend(), [](const Part& Item) { return !Item.outcome_.holes_.isEmpty(); });
    }
    void ImageExportRepair::Fill(ImageFiller& Filler, const QString& Device, std::stop_token Stop)
    {
        using State = watermark::MarkRepair::State;
        for (auto& Item : parts_) {
            const auto& Holes = Item.outcome_.holes_;
            if (Holes.isEmpty() || Stop.stop_requested()) continue;
            const auto Done = Filler.Fill(Item.result_.isNull() ? Item.read_.image_ : Item.result_, Holes, {Device, true}, Stop);
            if (!Done.error_.isEmpty()) { if (fillError_.isEmpty()) fillError_ = Done.error_; continue; }
            if (!Done.tiles_ || Done.image_.isNull()) continue;
            Item.result_ = Done.image_;
            for (const auto& Mark : Item.outcome_.items_) {
                if (std::none_of(Holes.cbegin(), Holes.cend(), [&](const auto& Hole) { return Hole.area_ == Mark.area_; })) continue;
                if (Mark.state_ == State::Covered) { --covered_; ++repaired_; ++filled_; }
                else if (Mark.state_ == State::Partial) ++filled_;
            }
        }
    }
    ImageExportRead ImageExportRepair::Original(std::stop_token Stop) const { return joined(false, Stop); }
    ImageExportRead ImageExportRepair::Result(std::stop_token Stop) const { return joined(true, Stop); }
    ImageExportRead ImageExportRepair::joined(bool Repaired, std::stop_token Stop) const
    {
        const auto Page = [&](int Index) {
            auto Read = parts_[size_t(Index)].read_;
            if (Repaired && !parts_[size_t(Index)].result_.isNull()) Read.image_ = parts_[size_t(Index)].result_;
            return Read;
        };
        return source_.join_ ? source_.join_(Page, Stop) : Page(0);
    }

    QList<int> ParseImagePages(const QString& Text, int Count)
    {
        static const QRegularExpression Range(QStringLiteral("^\\s*(\\d+)\\s*(?:[-~–]\\s*(\\d+)\\s*)?$"));
        QList<bool> Chosen(std::max(0, Count), false);
        for (const auto& Part : Text.split(QLatin1Char(','))) {
            const auto Match = Range.match(Part);
            if (!Match.hasMatch()) return {};
            bool Known = false, KnownEnd = false;
            const int First = Match.captured(1).toInt(&Known), Last = Match.captured(2).isEmpty() ? (KnownEnd = true, First) : Match.captured(2).toInt(&KnownEnd);
            if (!Known || !KnownEnd || First < 1 || Last < First || Last > Count) return {};
            for (int Page = First; Page <= Last; ++Page) Chosen[Page - 1] = true;
        }
        QList<int> Result;
        for (int Page = 0; Page < Chosen.size(); ++Page) if (Chosen[Page]) Result.append(Page);
        return Result;
    }
    QString FormatImagePages(QList<int> Pages)
    {
        std::sort(Pages.begin(), Pages.end());
        Pages.erase(std::unique(Pages.begin(), Pages.end()), Pages.end());
        QStringList Parts;
        for (int First = 0; First < Pages.size();) {
            int Last = First;
            while (Last + 1 < Pages.size() && Pages[Last + 1] == Pages[Last] + 1) ++Last;
            Parts.append(Last == First ? QString::number(Pages[First] + 1) : QStringLiteral("%1-%2").arg(Pages[First] + 1).arg(Pages[Last] + 1));
            First = Last + 1;
        }
        return Parts.join(QStringLiteral(", "));
    }

    ImageExportRead RenderImageExport(ImageUpscaler& Upscaler, const QImage& Source, const ImageExportOptions& Options, const ImageAdjustment& Adjustment,
        std::stop_token Stop, const std::function<void(double)>& Progress)
    {
        const auto Size = Options.OutputSize(Source.size());
        if (const auto Problem = Options.Problem(Source.size()); !Problem.isEmpty()) return {{}, Problem};
        QImage Image = Source;
        if (Options.Enlarges()) {
            // 화면에서 GPU 가 없으면 필터만 쓰지만, 저장할 때는 기다릴 수 있으므로 프로세서로도 계산한다.
            const ImageUpscaleOptions Upscale{Options.model_, Options.scale_, Options.device_, true};
            const auto Enlarged = Upscaler.Enlarge(Source, {}, Upscale, Stop, Progress);
            if (!Enlarged.error_.isEmpty()) return {{}, Enlarged.error_};
            Image = Enlarged.image_;
        }
        if (Image.size() != Size) {
            ImageRenderRequest Request;
            Request.source_ = Image; Request.sourceRect_ = Image.rect(); Request.filter_ = Options.filter_; Request.outputSize_ = Size; Request.stop_ = Stop;
            Request.sourceToOutput_ = QTransform::fromScale(double(Size.width()) / Image.width(), double(Size.height()) / Image.height());
            const auto Scaled = ResampleImage(Request);
            if (!Scaled.error_.isEmpty()) return {{}, Scaled.error_};
            Image = Scaled.image_;
        }
        if (Options.adjust_ && !Adjustment.IsNeutral()) Adjustment.Apply(Image, double(Size.width()) / Source.width(), false, Stop);
        if (Stop.stop_requested()) return {{}, QStringLiteral("image-export-cancelled")};
        return Image.isNull() ? ImageExportRead{{}, QStringLiteral("image-export-memory")} : ImageExportRead{Image, {}};
    }
    ImageExportRead RenderImageExportPart(ImageUpscaler& Upscaler, const QImage& Source, const QRect& Area, const ImageExportOptions& Options, const ImageAdjustment& Adjustment, std::stop_token Stop)
    {
        const auto Size = Options.OutputSize(Source.size());
        const auto Part = Area.intersected(QRect(QPoint(), Size));
        if (Size.isEmpty() || Part.isEmpty()) return {{}, QStringLiteral("image-export-number")};
        const double Scale = double(Size.width()) / Source.width();
        const bool Adjusts = Options.adjust_ && !Adjustment.IsNeutral();
        const int Halo = Adjusts ? Adjustment.Halo(Scale) : 0;
        ImageRenderRequest Request;
        Request.source_ = Source; Request.sourceRect_ = Source.rect(); Request.filter_ = Options.filter_; Request.outputSize_ = Size; Request.stop_ = Stop;
        Request.sourceToOutput_ = QTransform::fromScale(double(Size.width()) / Source.width(), double(Size.height()) / Source.height());
        Request.tile_ = Part.adjusted(-Halo, -Halo, Halo, Halo).intersected(QRect(QPoint(), Size));
        QImage Image;
        if (Options.Enlarges()) {
            const auto Result = Upscaler.Render(Request, {Options.model_, Options.scale_, Options.device_, true});
            if (!Result.error_.isEmpty()) return {{}, Result.error_};
            Image = Result.image_;
        } else {
            const auto Result = ResampleImage(Request);
            if (!Result.error_.isEmpty()) return {{}, Result.error_};
            Image = Result.image_;
        }
        if (Adjusts) Adjustment.Apply(Image, Scale);
        return {Image.copy(Part.translated(-Request.tile_.topLeft())), {}};
    }
    QByteArray EncodeImageExport(QImage Image, const ImageExportOptions& Options, std::stop_token Stop)
    {
        if (Options.format_ == QLatin1String("jpeg") && Image.hasAlphaChannel()) {
            QImage Flat(Image.size(), QImage::Format_RGB32);
            if (Flat.isNull()) throw std::bad_alloc();
            Flat.fill(Qt::white);
            QPainter(&Flat).drawImage(0, 0, Image);
            Flat.setColorSpace(Image.colorSpace());
            Image = Flat;
        } else if (Image.hasAlphaChannel()) {
            const auto Alpha = Image.convertToFormat(QImage::Format_RGBA8888);
            if (Alpha.isNull()) throw std::bad_alloc();
            bool Opaque = true;
            for (int Y = 0; Y < Alpha.height() && Opaque; ++Y) {
                const auto* Line = Alpha.constScanLine(Y);
                for (int X = 0; X < Alpha.width() && Opaque; ++X) Opaque = Line[4 * X + 3] == 255;
            }
            if (Opaque) Image.convertTo(QImage::Format_RGB888);
        }
        // 흑백 만화는 회색 한 채널로 저장해 파일을 줄인다.
        const bool Plain = !Image.colorSpace().isValid() || Image.colorSpace() == QColorSpace(QColorSpace::SRgb);
        if (!Image.hasAlphaChannel() && Plain && Options.format_ != QLatin1String("webp") && Image.allGray()) {
            Image.setColorSpace({});
            Image.convertTo(QImage::Format_Grayscale8);
        }
        if (Image.isNull()) throw std::bad_alloc();
        QByteArray Bytes;
        StoppableBuffer Buffer(&Bytes, std::move(Stop));
        if (!Buffer.open(QIODevice::WriteOnly)) return {};
        QImageWriter Writer(&Buffer, Options.format_.toLatin1());
        if (Options.format_ != QLatin1String("png")) Writer.setQuality(Options.quality_);
        return Writer.write(Image) ? Bytes : QByteArray{};
    }
    QString ImageExportErrorText(const QString& Code)
    {
        if (Code == QLatin1String("image-export-number")) return Tr("크기를 1 이상의 숫자로 적으십시오.");
        if (Code == QLatin1String("image-export-side")) return Tr("한 변이 저장 형식의 한도를 넘습니다. 크기를 줄이십시오.");
        if (Code == QLatin1String("image-export-pixels")) return Tr("그림이 너무 커서 메모리에 펼칠 수 없습니다. 배율이나 크기를 줄이십시오.");
        if (Code == QLatin1String("image-export-folder")) return Tr("저장 폴더를 만들거나 그 폴더에 쓸 수 없습니다.");
        if (Code == QLatin1String("image-export-space")) return Tr("저장 공간이 모자랍니다.");
        if (Code == QLatin1String("image-export-write")) return Tr("파일을 쓰지 못했습니다. 폴더 권한과 저장 공간을 확인하십시오.");
        if (Code == QLatin1String("image-export-encode")) return Tr("고른 형식으로 저장할 수 없는 그림입니다.");
        if (Code == QLatin1String("image-export-memory") || Code == QLatin1String("image-upscale-memory")) return Tr("메모리가 모자랍니다.");
        if (Code == QLatin1String("image-export-internal")) return Tr("그림을 변환하지 못했습니다.");
        if (Code == QLatin1String("image-export-damaged")) return Tr("손상된 파일에서 읽을 수 있는 부분만 저장했습니다.");
        if (Code == QLatin1String("image-export-fill")) return Tr("워터마크에 가려진 곳을 AI로 채우지 못하고 저장했습니다.");
        if (Code == QLatin1String("image-upscale-engine-missing")) return Tr("waifu2x 엔진을 열지 못했습니다. 설정의 이미지 뷰어에서 상태를 확인하십시오.");
        if (Code == QLatin1String("image-upscale-model-missing")) return Tr("waifu2x 모델 파일이 없습니다. HyperCommander를 다시 설치하십시오.");
        if (Code == QLatin1String("image-upscale-no-device")) return Tr("AI 업스케일을 계산할 장치가 없습니다.");
        if (Code.startsWith(QLatin1String("image-upscale-"))) return Tr("AI 계산에 실패했습니다.");
        return Tr("이미지를 읽지 못했습니다. (%1)").arg(Code);
    }

    ImageExportJob::ImageExportJob(QList<ImageExportSource> Items, ImageExportOptions Options, ImageAdjustment Adjustment, QString BookName,
        std::shared_ptr<ImageWatermarkCleaner> Cleaner, QObject* Parent)
        : QObject(Parent), items_(std::move(Items)), options_(std::move(Options)), adjustment_(Adjustment), bookName_(std::move(BookName)),
          cleaner_(options_.watermark_ ? std::move(Cleaner) : nullptr) {}
    ImageExportJob::~ImageExportJob() { thread_.reset(); }
    void ImageExportJob::Cancel() { if (thread_) thread_->request_stop(); }
    void ImageExportJob::Start(std::shared_ptr<ImageFiller> Filler)
    {
        if (thread_ || items_.isEmpty()) return;
        upscaler_ = ImageUpscaler::Shared();
        if (cleaner_ && options_.NeedsFill()) filler_ = Filler ? std::move(Filler) : ImageFiller::Shared();
        // 책의 목록은 화면 스레드가 고칠 수 있으므로 시작하기 전에 모아 둔다.
        QSet<const ImageBook*> Books;
        for (const auto& Item : items_) {
            if (!Item.origin_.isEmpty()) originals_.insert(PathKey(Item.origin_));
            if (!Item.book_ || Books.contains(Item.book_.get())) continue;
            Books.insert(Item.book_.get());
            originals_.insert(PathKey(Item.book_->path_));
            for (const auto& Page : Item.book_->pages_) if (!Page.file_.isEmpty()) originals_.insert(PathKey(Page.file_));
        }
        thread_ = std::make_unique<std::jthread>([this](std::stop_token Stop) { run(Stop); });
    }
    void ImageExportJob::run(std::stop_token Stop)
    {
        ImageExportReport Report;
        std::mutex Mutex;             // 아래의 모든 값
        std::mutex Reading;           // 이어 읽는 압축 파일을 순서대로 읽는다.
        std::condition_variable Turn; // CBZ 에 순서대로 쓴다.
        std::stop_source Halt;        // 취소하거나, 더 쓸 수 없어 전체를 멈춘다.
        // 기다리기 직전의 스레드가 신호를 놓치지 않도록 Mutex 를 거쳐 깨운다.
        const auto Wake = [&] { Halt.request_stop(); { std::lock_guard Lock(Mutex); } Turn.notify_all(); };
        const std::stop_callback Cancelled(Stop, Wake);
        const int Total = int(items_.size());
        const bool Archive = options_.container_ == QLatin1String("cbz");
        const QDir Folder(options_.folder_);
        QElapsedTimer Clock, Told;
        Clock.start(); Told.start();
        std::vector<double> Parts(size_t(Total), 0.);
        int Done = 0, Next = 0;
        QSet<QString> Taken;

        const auto Fail = [&](const QString& Code) { { std::lock_guard Lock(Mutex); if (Report.error_.isEmpty()) Report.error_ = Code; } Wake(); };
        const auto Tell = [&](bool Now) {
            // Mutex 를 쥐고 부른다.
            if (!Now && Told.elapsed() < 100) return;
            Told.restart();
            double Sum = 0;
            for (const auto Part : Parts) Sum += Part;
            const double Fraction = Sum / Total;
            const qint64 Spent = Clock.elapsed();
            const qint64 Left = Fraction > 0 && (Done > 0 || Fraction > .1) && Spent > 1000 ? qint64(Spent * (1 - Fraction) / Fraction) : -1;
            QMetaObject::invokeMethod(this, [this, Fraction, Count = Done, Left] { emit Progress(Fraction, Count, Left); }, Qt::QueuedConnection);
        };
        // 쓸 이름을 정한다. 빈 글이면 건너뛴다. 같은 작업 안에서 겹친 이름과 원본 파일은 언제나 번호로 비켜 간다.
        const auto Reserve = [&](const QString& Base, const QString& Suffix) -> QString {
            for (int Number = 1;; ++Number) {
                const auto Path = Folder.absoluteFilePath(Number == 1 ? Base + Suffix : QStringLiteral("%1 (%2)%3").arg(Base).arg(Number).arg(Suffix));
                const auto Key = PathKey(Path);
                if (Taken.contains(Key) || originals_.contains(Key)) continue;
                if (QFileInfo::exists(Path)) {
                    if (options_.conflict_ == QLatin1String("skip")) return {};
                    if (options_.conflict_ != QLatin1String("overwrite")) continue;
                }
                Taken.insert(Key);
                return Path;
            }
        };
        const auto Room = [&](qint64 Bytes) { const QStorageInfo Volume(Folder); return !Volume.isValid() || Volume.bytesAvailable() < 0 || Volume.bytesAvailable() > Bytes; };

        std::unique_ptr<QSaveFile> BookFile;
        std::unique_ptr<StoredBookWriter> Book;
        QString BookPath;
        bool Skipped = false;
        if (!Folder.mkpath(QStringLiteral("."))) Fail(QStringLiteral("image-export-folder"));
        else if (Archive) {
            BookPath = Reserve(options_.FileName(bookName_, 1, 1, {}), QStringLiteral(".cbz"));
            if (BookPath.isEmpty()) { Skipped = true; Report.skipped_ = Total; }
            else {
                BookFile = std::make_unique<QSaveFile>(BookPath);
                if (!BookFile->open(QIODevice::WriteOnly)) Fail(QStringLiteral("image-export-folder"));
                else Book = std::make_unique<StoredBookWriter>(*BookFile);
            }
        }
        PixelBudget Budget;
        int Written = 0; // CBZ 에서 다음에 쓸 차례
        struct Outcome { QString error_; bool skip_ = false; QString warning_; };
        const auto Finish = [&](int Index, const Outcome& Result) {
            std::lock_guard Lock(Mutex);
            Parts[size_t(Index)] = 1;
            ++Done;
            const auto Name = items_[Index].entry_.isEmpty() ? items_[Index].name_ : items_[Index].entry_;
            if (Result.skip_) ++Report.skipped_;
            else if (!Result.error_.isEmpty()) Report.failures_.append({Index, Name, Result.error_});
            else {
                ++Report.saved_;
                if (!Result.warning_.isEmpty()) Report.warnings_.append({Index, Name, Result.warning_});
            }
            Tell(true);
        };
        const auto Convert = [&](int Index, QImage Source, const QString& Damage, ImageExportRepair* Repair) -> Outcome {
            const auto& Item = items_[Index];
            if (const auto Problem = options_.Problem(Source.size()); !Problem.isEmpty()) return {Problem};
            QString Path;
            if (!Archive) {
                std::lock_guard Lock(Mutex);
                Path = Reserve(options_.FileName(Item.name_, Item.number_, Total, Source.size()), QLatin1Char('.') + options_.Suffix());
                if (Path.isEmpty()) return {{}, true};
            }
            const auto Size = options_.OutputSize(Source.size());
            const int Scale = options_.Enlarges() ? options_.scale_ : 1;
            const auto Pixels = std::max(qint64(Source.width()) * Source.height() * Scale * Scale, qint64(Size.width()) * Size.height());
            QByteArray Bytes;
            QString Error, Warning = Damage;
            {
                const PixelBudget::Share Share(Budget, int(Pixels / 1'000'000) + 1);
                if (Repair) {
                    // 로고가 또렷해지기 전에 원래 화소에서 고친다.
                    Repair->Repair(Halt.get_token());
                    if (filler_) Repair->Fill(*filler_, options_.device_, Halt.get_token());
                    if (Halt.stop_requested()) return {};
                    if (!Repair->FillError().isEmpty()) Warning = QStringLiteral("image-export-fill");
                    const auto Repaired = Repair->Result(Halt.get_token());
                    if (!Repaired.error_.isEmpty()) return {Repaired.error_};
                    Source = Repaired.image_;
                }
                const double Before = Repair ? .3 : .1;
                const auto Rendered = RenderImageExport(*upscaler_, Source, options_, adjustment_, Halt.get_token(),
                    [&](double Value) { std::lock_guard Lock(Mutex); Parts[size_t(Index)] = Before + (.8 - Before) * Value; Tell(false); });
                Error = Rendered.error_;
                if (Error.isEmpty()) {
                    Bytes = EncodeImageExport(Rendered.image_, options_, Halt.get_token());
                    if (Bytes.isEmpty()) Error = QStringLiteral("image-export-encode");
                }
            }
            if (!Error.isEmpty() || Halt.stop_requested()) return {Error};
            if (!Room(Bytes.size())) { Fail(QStringLiteral("image-export-space")); return {QStringLiteral("image-export-space")}; }
            if (Archive) {
                std::unique_lock Lock(Mutex);
                Turn.wait(Lock, [&] { return Written == Index || Halt.stop_requested(); });
                if (Halt.stop_requested()) return {};
                // 폴더와 순서는 원본 책을 따른다. 형식만 바꾼 이름이 겹치면 번호를 붙인다.
                const auto Entry = QDir::fromNativeSeparators(Item.entry_.isEmpty() ? Item.name_ : Item.entry_);
                const auto Slash = Entry.lastIndexOf(QLatin1Char('/'));
                const auto Parent = Slash < 0 ? QString() : SafeFolder(Entry.left(Slash));
                auto Name = Parent + SafeName(Item.name_);
                for (int Number = 2; Taken.contains(QLatin1Char('|') + Name.toLower()); ++Number) Name = Parent + SafeName(Item.name_) + QStringLiteral(" (%1)").arg(Number);
                Taken.insert(QLatin1Char('|') + Name.toLower());
                if (!Book->Add(Name + QLatin1Char('.') + options_.Suffix(), Bytes)) { Lock.unlock(); Fail(QStringLiteral("image-export-write")); return {QStringLiteral("image-export-write")}; }
                return {{}, false, Warning};
            }
            QSaveFile File(Path);
            if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size() || !File.commit()) return {QStringLiteral("image-export-write")};
            std::lock_guard Lock(Mutex);
            Report.files_.append(Path);
            return {{}, false, Warning};
        };
        const auto Work = [&] {
            QThread::currentThread()->setPriority(QThread::LowPriority);
            for (;;) {
                int Index = 0;
                ImageExportRead Read;
                std::optional<ImageExportRepair> Repair;
                {
                    std::lock_guard Lock(Reading);
                    if (Halt.stop_requested() || Next >= Total) return;
                    Index = Next++;
                    try {
                        if (cleaner_) {
                            Repair.emplace(items_[Index], cleaner_);
                            Repair->Read(filler_ != nullptr, Halt.get_token());
                            Read = Repair->Original(Halt.get_token());
                        } else Read = items_[Index].read_(Halt.get_token());
                    }
                    catch (const std::bad_alloc&) { Read = {{}, QStringLiteral("image-export-memory")}; }
                    catch (...) { Read = {{}, QStringLiteral("image-export-read")}; }
                }
                if (Halt.stop_requested()) return;
                { std::lock_guard Lock(Mutex); Parts[size_t(Index)] = .1; Tell(false); }
                Outcome Result{Read.error_};
                if (Read.error_.isEmpty()) {
                    // 그림 하나를 담지 못한 것으로 프로그램 전체를 끝내지 않는다.
                    try { Result = Convert(Index, std::move(Read.image_), Read.warning_.isEmpty() ? QString() : QStringLiteral("image-export-damaged"), Repair ? &*Repair : nullptr); }
                    catch (const std::bad_alloc&) { Result = {QStringLiteral("image-export-memory")}; }
                    catch (...) { Result = {QStringLiteral("image-export-internal")}; }
                }
                if (Archive) { std::unique_lock Lock(Mutex); Turn.wait(Lock, [&] { return Written == Index || Halt.stop_requested(); }); if (Written == Index) ++Written; Lock.unlock(); Turn.notify_all(); }
                if (Halt.stop_requested()) return;
                Finish(Index, Result);
            }
        };
        if (!Skipped && !Halt.stop_requested()) {
            const int Workers = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4);
            std::vector<std::jthread> Threads;
            for (int Index = 1; Index < std::min(Workers, Total); ++Index) Threads.emplace_back(Work);
            Work();
        }
        Report.cancelled_ = Stop.stop_requested();
        if (Book) {
            // 만들다 만 책은 남기지 않는다.
            if (Halt.stop_requested() || !Report.saved_) BookFile->cancelWriting();
            else if (!Book->Finish() || !BookFile->commit()) Report.error_ = QStringLiteral("image-export-write");
            else Report.files_.append(BookPath);
            if (Report.files_.isEmpty()) Report.saved_ = 0;
            // 끝났다고 알리기 전에 만들던 임시 파일까지 지운다.
            Book.reset();
            BookFile.reset();
        }
        for (auto* List : {&Report.failures_, &Report.warnings_})
            std::sort(List->begin(), List->end(), [](const auto& Left, const auto& Right) { return Left.item_ < Right.item_; });
        // 결과 알림이 떠 있는 동안 그래픽 메모리를 붙잡지 않는다.
        QMetaObject::invokeMethod(this, [this, Report = std::move(Report)] { report_ = Report; filler_.reset(); upscaler_.reset(); emit Finished(); }, Qt::QueuedConnection);
    }
}
