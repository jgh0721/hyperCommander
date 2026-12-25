#include "stdafx.h"
#include "runtime/compareStorage.hpp"
#include "imageCompareView.hpp"
#include "comparePalette.hpp"
#include "core/compare.hpp"
#include "runtime/extensionEngine.hpp"
#include <QDir>
#include <QColorSpace>
#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <fmstyle/ThemeManager.h>
#include <QPaintEvent>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QSpinBox>
#include <QVBoxLayout>

namespace hc::compare
{
    namespace
    {
        class ImageCanvas final : public QWidget
        {
        public:
            ImageCanvas(QImage Image, QSize Original, QRect Bounds, QWidget* Parent)
                : QWidget(Parent), image_(std::move(Image)), original_(Original), bounds_(Bounds) {}
            QSize sizeHint() const override { return zoom_ > 0 ? original_ * zoom_ : QSize(512, 384); }
            QSize minimumSizeHint() const override { return {1, 1}; }
            void SetPreview(const QImage& Image) { image_ = Image; update(); }
            void SetZoom(double Zoom) { zoom_ = Zoom; if (zoom_ > 0) resize(sizeHint()); updateGeometry(); update(); }
        protected:
            void paintEvent(QPaintEvent* Event) override
            {
                QPainter painter(this); painter.fillRect(rect(), palette().window());
                const double scale = zoom_ > 0 ? zoom_ : std::min(double(width()) / original_.width(), double(height()) / original_.height());
                const QSizeF size(original_.width() * scale, original_.height() * scale);
                const QRectF target(QPointF(zoom_ > 0 ? 0 : (width() - size.width()) / 2, zoom_ > 0 ? 0 : (height() - size.height()) / 2), size);
                painter.save(); painter.setClipRect(target);
                const auto visible = Event->rect().intersected(target.toAlignedRect());
                const int originX = int(target.left()), originY = int(target.top());
                const int beginX = originX + ((visible.left() - originX) / 16) * 16, beginY = originY + ((visible.top() - originY) / 16) * 16;
                // Transparency checkerboard and difference bounds from the theme, so dark mode stays dark.
                const auto& tokens = fm::style::themeColorsFor(this);
                for (int y = beginY; y <= visible.bottom(); y += 16)
                    for (int x = beginX; x <= visible.right(); x += 16)
                        painter.fillRect(x, y, 16, 16, ((x - int(target.left())) / 16 + (y - int(target.top())) / 16) % 2 ? tokens[fm::style::Token::Line] : tokens[fm::style::Token::Alt]);
                painter.drawImage(target, image_);
                if (!bounds_.isEmpty())
                {
                    painter.setPen(QPen(CompareColor("imageBorder", CompareIsDark()), 2)); painter.setBrush(Qt::NoBrush);
                    painter.drawRect(QRectF(target.topLeft() + QPointF(bounds_.x() * scale, bounds_.y() * scale), QSizeF(bounds_.width() * scale, bounds_.height() * scale)));
                }
                painter.restore();
            }
        private:
            QImage image_; QSize original_; QRect bounds_; double zoom_ = 0;
        };
    }
    ImageCompareView::ImageCompareView(const QJsonObject& Comparison, const QStringList& Paths, QWidget* Parent) : ExtensionView(Parent)
    {
        setObjectName("imageCompareView"); const auto documents = Comparison["documents"].toArray(), pairs = Comparison["pairs"].toArray();
        if (documents.size() != 2 || pairs.size() != 1) throw Failure("ImageViewPayload");
        const auto pair = pairs[0].toObject(), box = pair["bounds"].toObject();
        const QRect bounds(box["x"].toInt(), box["y"].toInt(), box["width"].toInt(), box["height"].toInt());
        auto* layout = new QVBoxLayout(this); layout->setContentsMargins(4, 4, 4, 4);
        auto* toolbar = new QHBoxLayout; auto* zoom = new QComboBox(this); zoom->setObjectName("imageZoom"); zoom->setAccessibleName(tr("이미지 확대"));
        for (const auto& item : {std::pair{tr("화면 맞춤"), 0.0}, std::pair{QString("25%"), 0.25}, std::pair{QString("50%"), 0.5}, std::pair{QString("100%"), 1.0}, std::pair{QString("200%"), 2.0}}) zoom->addItem(item.first, item.second);
        const auto summary = pair["pixelEqual"].toBool() ? (pair["rawEqual"].toBool() ? tr("파일·픽셀 동일") : tr("픽셀 동일 · 파일 바이트 다름")) : tr("다른 픽셀 %1개 · 빨간 테두리: 변경 영역").arg(pair["differentPixels"].toInteger());
        auto* status = new QLabel(summary + tr(" · 읽기 전용"), this); status->setObjectName("imageCompareStatus"); status->setWordWrap(true);
        toolbar->addWidget(zoom); toolbar->addWidget(status, 1); layout->addLayout(toolbar);
        auto* split = new QSplitter(Qt::Horizontal, this); layout->addWidget(split, 1); split->setChildrenCollapsible(false);
        std::array<ImageCanvas*, 2> canvases{}; std::array<QScrollArea*, 2> areas{};
        bool reduced = false, representative = false;
        for (int side = 0; side < 2; ++side)
        {
            const auto document = documents[side].toObject(); const int width = document["width"].toInt(), height = document["height"].toInt();
            const int rasterWidth = document["rasterWidth"].toInt(width), rasterHeight = document["rasterHeight"].toInt(height);
            auto decoded = QByteArray::fromBase64Encoding(document["rgba"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded || width <= 0 || height <= 0 || width > imageDimensionLimit || height > imageDimensionLimit ||
                rasterWidth <= 0 || rasterHeight <= 0 || rasterWidth > width || rasterHeight > height ||
                qint64(rasterWidth) * rasterHeight > imageRasterLimit || decoded.decoded.size() != qint64(rasterWidth) * rasterHeight * 4)
                throw Failure("ImageViewPayload");
            reduced |= rasterWidth != width || rasterHeight != height;
            representative |= document["frameScope"] == "first-or-primary";
            images_[side] = QImage(reinterpret_cast<const uchar*>(decoded.decoded.constData()), rasterWidth, rasterHeight,
                rasterWidth * 4, QImage::Format_RGBA8888).copy();
            if (images_[side].isNull()) throw Failure("ImageViewPayload"); images_[side].setColorSpace(QColorSpace::SRgb);
            auto* pane = new QWidget(split); auto* column = new QVBoxLayout(pane); column->setContentsMargins(0, 0, 0, 0);
            auto* title = new QLabel(tr("%1 · %2 × %3").arg(CompareDisplay(Paths.value(side))).arg(width).arg(height), pane); title->setWordWrap(true); column->addWidget(title);
            areas[side] = new QScrollArea(pane); areas[side]->setObjectName(QString("imageArea%1").arg(side)); areas[side]->setWidgetResizable(true);
            canvases[side] = new ImageCanvas(images_[side], {width, height}, bounds.intersected(QRect(0, 0, width, height)), areas[side]); areas[side]->setWidget(canvases[side]); column->addWidget(areas[side], 1);
        }
        connect(zoom, &QComboBox::currentIndexChanged, this, [zoom, canvases, areas] {
            const auto scale = zoom->currentData().toDouble();
            for (int side = 0; side < 2; ++side) { areas[side]->setWidgetResizable(scale == 0); canvases[side]->SetZoom(scale); }
        });
        auto* Mode = new QComboBox(this); Mode->setObjectName("imageMode");
        Mode->addItems({tr("좌우"), tr("겹치기"), tr("깜박임"), tr("차이 강조")});
        auto* Tolerance = new QSpinBox(this); Tolerance->setObjectName("imageTolerance");
        Tolerance->setRange(0, 255); Tolerance->setPrefix(tr("표시 허용치 ")); Tolerance->setEnabled(false);
        toolbar->insertWidget(1, Mode); toolbar->insertWidget(2, Tolerance);
        Mode->setEnabled(images_[0].size() == images_[1].size() && documents[0].toObject()["width"] == documents[1].toObject()["width"]
            && documents[0].toObject()["height"] == documents[1].toObject()["height"]);
        Mode->setToolTip(tr("같은 크기에서 사용합니다. 허용치는 표시용 RGBA 채널 차이에만 적용합니다."));
        auto* Blink = new QTimer(this); Blink->setInterval(600);
        connect(Blink, &QTimer::timeout, this, [this, Canvas = canvases[0], Frame = 0]() mutable {
            Frame ^= 1; Canvas->SetPreview(images_[Frame]);
        });
        auto Refresh = [this, Mode, Tolerance, Blink, Canvas = canvases[0], split] {
            const int At = Mode->currentIndex();
            Blink->stop(); split->widget(1)->setVisible(!At);
            Tolerance->setEnabled(At == 3);
            auto Preview = images_[0];
            if (At == 1) {
                QPainter Painter(&Preview); Painter.setOpacity(0.5); Painter.drawImage(0, 0, images_[1]);
            } else if (At == 2) Blink->start();
            else if (At == 3) {
                for (int Y = 0; Y < Preview.height(); ++Y) {
                    auto* Pixel = Preview.scanLine(Y);
                    const auto* Other = images_[1].constScanLine(Y);
                    for (int X = 0; X < Preview.width(); ++X, Pixel += 4, Other += 4) {
                        int Delta = 0;
                        for (int C = 0; C < 4; ++C) Delta = std::max(Delta, std::abs(Pixel[C] - Other[C]));
                        if (Delta > Tolerance->value()) { Pixel[0] = 255; Pixel[1] = 47; Pixel[2] = 111; Pixel[3] = 255; }
                        else Pixel[3] /= 3;
                    }
                }
            }
            Canvas->SetPreview(Preview);
        };
        connect(Mode, &QComboBox::currentIndexChanged, this, Refresh);
        connect(Tolerance, &QSpinBox::valueChanged, this, Refresh);
        auto policyText = tr("원본 해상도에서 RGBA8 값을 비교합니다. 표시에는 sRGB 변환을 적용하며, 파일 바이트 차이는 메타데이터·압축 차이도 포함합니다.");
        if (representative) policyText += tr(" 여러 프레임이나 페이지가 있는 파일은 첫 프레임 또는 대표 이미지를 비교합니다.");
        if (reduced) policyText += tr(" 큰 이미지는 축소본으로 표시합니다.");
        auto* policy = new QLabel(policyText, this);
        policy->setWordWrap(true); layout->addWidget(policy);
    }
}
