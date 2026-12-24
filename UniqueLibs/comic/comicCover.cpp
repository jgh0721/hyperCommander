#include "stdafx.h"
#include "comicCover.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPages.hpp"
#include "comicTable.hpp"
#include "comicTabs.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QImageReader>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QScrollBar>
#include <QTableWidget>
#include <QtConcurrent/QtConcurrentRun>
#include <fmstyle/Glyphs.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogFooter.h>
#include <fmwidgets/Label.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicCover, "hc.comic.cover")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        constexpr qint64 MaxCoverBytes = 32ll << 20;
        constexpr int PreviewWidth = 176, PreviewHeight = 253;
        constexpr QSize ThumbSize{96, 138};
        QString SizeText(int Width, int Height) { return QStringLiteral("%1×%2").arg(Width).arg(Height); }
        QHBoxLayout* AddFooter(QDialog* Owner, QVBoxLayout* Root, const QString& Hint)
        {
            auto* Foot = new DialogFooter(Owner); auto* Line = new QHBoxLayout(Foot); Line->setContentsMargins(16, 16, 16, 16); Line->setSpacing(8);
            Line->addWidget(new Label(Hint, Label::Description), 1);
            auto* No = new Button(QObject::tr("취소")); No->setMinimumHeight(32); QObject::connect(No, &Button::clicked, Owner, &QDialog::reject);
            Line->addWidget(No); Root->addWidget(Foot);
            return Line;
        }
    }

    std::optional<BookCover> MakeCover(const QByteArray& Bytes)
    {
        if (Bytes.isEmpty() || Bytes.size() > MaxCoverBytes) return std::nullopt;
        QBuffer Source; Source.setData(Bytes); Source.open(QIODevice::ReadOnly);
        QImageReader Reader(&Source); Reader.setDecideFormatFromContent(true); Reader.setAutoTransform(true);
        const auto Format = Reader.format().toLower(); const auto Picture = Reader.read();
        if (Picture.isNull()) return std::nullopt;
        BookCover Out; Out.width_ = Picture.width(); Out.height_ = Picture.height();
        if (Format == "jpeg" || Format == "jpg") Out.suffix_ = "jpg"; else if (Format == "png" || Format == "webp") Out.suffix_ = QString::fromLatin1(Format);
        if (!Out.suffix_.isEmpty()) { Out.bytes_ = Bytes; return Out; }
        QBuffer Target(&Out.bytes_); Target.open(QIODevice::WriteOnly); Out.suffix_ = "png";
        if (!Picture.save(&Target, "PNG")) return std::nullopt;
        return Out;
    }

    CoverDialog::CoverDialog(const BookItem& Book, QList<CoverOffer> Offers, QWidget* Parent) : QDialog(Parent), book_(Book)
    {
        setObjectName("comicCoverDialog"); setWindowTitle(tr("표지 넣기 · %1").arg(Book.FileName())); resize(880, 536);
        for (auto& Offer : Offers) entries_ << Entry{std::move(Offer)};
        if (const auto Known = book_.pageSizes_.value(0); Known.isValid()) first_ = Known;
        else if (const auto Pages = book_.base_.Pages(); !Pages.isEmpty() && Pages.front().width_ > 0) first_ = {Pages.front().width_, Pages.front().height_};
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        auto* Body = new QHBoxLayout; Body->setContentsMargins(16, 16, 16, 16); Body->setSpacing(24);
        auto* Left = new QVBoxLayout; Left->setSpacing(8);
        picture_ = new QLabel; picture_->setObjectName("comicCoverPicture"); picture_->setFixedSize(PreviewWidth, PreviewHeight); picture_->setAlignment(Qt::AlignCenter); picture_->setAccessibleName(tr("넣을 표지"));
        facts_ = new Label({}, Label::Meta); facts_->setObjectName("comicCoverFacts"); smaller_ = new Label({}, Label::Help); smaller_->setObjectName("comicCoverSmaller"); smaller_->setFixedWidth(PreviewWidth); smaller_->setWordWrap(true);
        Left->addWidget(new Label(tr("넣을 표지"), Label::Heading)); Left->addWidget(picture_); Left->addWidget(facts_); Left->addWidget(smaller_); Left->addStretch();
        Body->addLayout(Left);

        auto* Right = new QVBoxLayout; Right->setSpacing(8);
        auto* Top = new QHBoxLayout; auto* Own = new Button(tr("내 그림 파일…")); Own->setObjectName("comicCoverFile"); Own->setCompact(true);
        Top->addWidget(new Label(tr("그림 고르기"), Label::Heading), 1); Top->addWidget(Own);
        list_ = new QListWidget; list_->setObjectName("comicCoverList"); list_->setAccessibleName(tr("그림 고르기")); list_->setIconSize({32, 46}); list_->setUniformItemSizes(true); list_->setFixedHeight(2 * 56 + 2 * list_->frameWidth());
        none_ = new Label(tr("찾은 표지가 없습니다. ‘내 그림 파일…’을 눌러 JPEG, PNG, WebP 그림을 고르세요."), Label::Description); none_->setObjectName("comicCoverNone");
        Right->addLayout(Top); Right->addWidget(list_); Right->addWidget(none_); Right->addSpacing(8);
        Right->addWidget(new Label(tr("넣은 뒤의 쪽 순서"), Label::Heading));
        pages_ = new QTableWidget(0, 4); pages_->setObjectName("comicCoverPages"); pages_->setHorizontalHeaderLabels({tr("쪽"), tr("그림 파일"), tr("종류"), tr("바뀌는 점")});
        DressTable(pages_); pages_->setSelectionMode(QAbstractItemView::NoSelection); pages_->setEditTriggers(QAbstractItemView::NoEditTriggers); pages_->setFocusPolicy(Qt::NoFocus);
        pages_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed); pages_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        pages_->setColumnWidth(0, 56); pages_->setColumnWidth(2, 104); pages_->setColumnWidth(3, 112); pages_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        order_ = new Label({}, Label::Help); order_->setWordWrap(true);
        auto* Rights = new QHBoxLayout; Rights->setSpacing(8); auto* Icon = new QLabel; Icon->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Info, fm::style::themeColorsFor(this)[Token::Fg2], 16).pixmap(16, 16));
        auto* Note = new Label(tr("서비스의 표지는 저작물입니다. 파일을 남에게 줄 때는 표지를 빼세요."), Label::Description); Note->setWordWrap(true);
        Rights->addWidget(Icon, 0, Qt::AlignTop); Rights->addWidget(Note, 1);
        Right->addWidget(pages_); Right->addWidget(order_); Right->addSpacing(8); Right->addLayout(Rights); Right->addStretch();
        Body->addLayout(Right, 1); Root->addLayout(Body, 1);
        const auto Target = book_.book_.kind_ == BookKind::Folder ? tr("폴더에 저장") : book_.book_.HasInfo() ? tr("저장") : tr("%1에 넣기").arg(FormatName(book_.book_));
        auto* Actions = AddFooter(this, Root, tr("“%1” 단추를 누를 때 함께 저장합니다").arg(Target));
        add_ = new Button(tr("표지 추가")); add_->setObjectName("comicCoverAdd"); add_->setRole(Button::Primary); add_->setDefault(true); add_->setMinimumHeight(32); Actions->addWidget(add_);
        connect(add_, &Button::clicked, this, &QDialog::accept);
        connect(list_, &QListWidget::currentRowChanged, this, &CoverDialog::choose);
        connect(Own, &Button::clicked, this, [this] {
            const auto Path = QFileDialog::getOpenFileName(this, tr("표지로 쓸 그림 고르기"), QFileInfo(book_.path_).absolutePath(), tr("그림 (*.jpg *.jpeg *.png *.webp *.bmp *.gif *.tif *.tiff *.avif *.jxl);;모든 파일 (*)"));
            if (!Path.isEmpty()) AddFile(Path);
        });
        if (book_.cover_) { Entry Now; Now.offer_ = {tr("넣기로 한 표지"), {}, {}}; Now.cover_ = book_.cover_; Now.own_ = true; entries_.prepend(Now); }
        refresh();
        if (!entries_.isEmpty()) list_->setCurrentRow(0); else present(-1);
        if (first_.isValid() || book_.book_.images_.isEmpty()) return;
        // Only the head of the first page, to compare the new picture with it.
        auto* Watch = new QFutureWatcher<QSize>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch] { Watch->deleteLater(); first_ = Watch->result(); if (first_.isValid()) present(list_->currentRow()); });
        Watch->setFuture(QtConcurrent::run([Path = book_.path_, Entry = book_.book_.images_.front().name_] {
            const auto Read = ReadBookEntry(Path, Entry, MaxPageBytes);
            return Read.HasValue() ? PageSizeOf(Read.Value()) : QSize{};
        }));
    }
    void CoverDialog::refresh()
    {
        const QSignalBlocker Block(list_); const int Row = list_->currentRow();
        list_->clear();
        for (const auto& One : std::as_const(entries_)) {
            const auto Size = One.cover_ ? SizeText(One.cover_->width_, One.cover_->height_) : One.loading_ ? tr("받는 중…") : One.failed_ ? tr("받지 못함") : QString{};
            auto* Item = new QListWidgetItem(One.offer_.service_ + (Size.isEmpty() ? QString{} : QStringLiteral(" · ") + Size) + (One.offer_.title_.isEmpty() ? QString{} : '\n' + One.offer_.title_), list_);
            Item->setSizeHint({0, 56});
            if (One.cover_) Item->setIcon(QPixmap::fromImage(DecodePage(One.cover_->bytes_, QSize(32, 46) * devicePixelRatioF())));
        }
        list_->setCurrentRow(qMin(Row, list_->count() - 1)); list_->setVisible(!entries_.isEmpty()); none_->setVisible(entries_.isEmpty());
    }
    void CoverDialog::AddFile(const QString& Path)
    {
        QFile File(Path); std::optional<BookCover> Found;
        if (File.size() <= MaxCoverBytes && File.open(QIODevice::ReadOnly)) Found = MakeCover(File.readAll());
        if (!Found) { hc::ui::MessageDialog::warning(this, tr("표지 넣기"), tr("이 파일을 그림으로 읽을 수 없습니다. 32 MB보다 작은 JPEG, PNG, WebP 그림을 고르세요.")); return; }
        Entry New; New.offer_ = {tr("내 그림 파일"), QFileInfo(Path).fileName(), {}}; New.cover_ = std::move(Found); New.own_ = true;
        entries_.prepend(New); refresh(); list_->setCurrentRow(0); present(0);
    }
    void CoverDialog::choose(int Row)
    {
        if (Row >= 0 && Row < entries_.size() && !entries_[Row].cover_ && !entries_[Row].loading_ && entries_[Row].offer_.load_) {
            entries_[Row].loading_ = true; entries_[Row].failed_ = false; refresh();
            entries_[Row].offer_.load_(this, [this, Service = entries_[Row].offer_.service_, Title = entries_[Row].offer_.title_](const QByteArray& Bytes) {
                for (qsizetype At = 0; At < entries_.size(); ++At) {
                    auto& One = entries_[At];
                    if (One.offer_.service_ != Service || One.offer_.title_ != Title) continue;
                    One.loading_ = false; One.cover_ = MakeCover(Bytes); One.failed_ = !One.cover_; refresh();
                    if (list_->currentRow() == At) present(int(At));
                    return;
                }
            });
        }
        present(Row);
    }
    void CoverDialog::present(int Row)
    {
        cover_ = Row >= 0 && Row < entries_.size() ? entries_[Row].cover_ : std::nullopt; add_->setEnabled(cover_.has_value());
        const auto Ratio = devicePixelRatioF();
        if (cover_) { auto Image = DecodePage(cover_->bytes_, QSize(PreviewWidth, PreviewHeight) * Ratio); Image.setDevicePixelRatio(Ratio); picture_->setPixmap(QPixmap::fromImage(Image)); }
        else picture_->setPixmap(fm::style::glyphIcon(fm::style::Glyph::Image, fm::style::themeColorsFor(this)[Token::Fg3]).pixmap(48, 48));
        facts_->setText(cover_ ? SizeText(cover_->width_, cover_->height_) + QStringLiteral(" · ") + (cover_->suffix_ == "jpg" ? QStringLiteral("JPEG") : cover_->suffix_.toUpper()) : QString{});
        smaller_->setText(cover_ && first_.isValid() && cover_->width_ * cover_->height_ < first_.width() * first_.height() ? tr("지금 첫 쪽(%1)보다 작은 그림입니다.").arg(SizeText(first_.width(), first_.height())) : QString{});
        const auto& Images = book_.book_.images_; const int Rows = int(qMin<qsizetype>(2, Images.size()));
        QList<QStringList> Lines;
        if (cover_) Lines << QStringList{"1", CoverEntryName(Images, cover_->suffix_), PageTypeText("FrontCover"), tr("새로 넣음")};
        for (int I = 0; I < Rows; ++I) Lines << QStringList{QString::number(I + 1 + (cover_ ? 1 : 0)), Images[I].name_.section('/', -1), PageTypeText(I == 0 ? (cover_ ? "InnerCover" : "FrontCover") : "Story"), cover_ ? tr("한 쪽 밀림") : QString{}};
        pages_->setRowCount(int(Lines.size())); pages_->setFixedHeight(TableHeight(pages_, 3));
        for (int I = 0; I < Lines.size(); ++I) for (int C = 0; C < 4; ++C) {
            auto* Cell = new QTableWidgetItem(Lines[I][C]); Cell->setToolTip(Lines[I][C]); if (!C) Cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (cover_ && !I) Cell->setBackground(fm::style::themeColorsFor(this)[Token::AccentSoft]);
            pages_->setItem(I, C, Cell);
        }
        const auto Count = Images.size();
        order_->setText(tr("맨 앞에 새 쪽으로 넣습니다(%1쪽 → %2쪽). 원래 그림은 바꾸거나 지우지 않고, 되돌리면 넣은 표지만 뺍니다.").arg(QLocale().toString(Count), QLocale().toString(Count + 1)));
    }

    PagePicker::PagePicker(const BookItem& Book, int Current, QWidget* Parent) : QDialog(Parent), book_(Book)
    {
        setObjectName("comicPagePicker"); setWindowTitle(tr("표지로 쓸 쪽 고르기 · %1").arg(Book.FileName())); resize(720, 560);
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        auto* Body = new QVBoxLayout; Body->setContentsMargins(16, 16, 16, 16); Body->setSpacing(8);
        auto* About = new Label(tr("고른 쪽을 쪽 정보에 앞표지로 적습니다. 그림의 순서는 바꾸지 않습니다."), Label::Description); About->setWordWrap(true); Body->addWidget(About);
        list_ = new QListWidget; list_->setObjectName("comicPickList"); list_->setAccessibleName(tr("쪽")); list_->setViewMode(QListView::IconMode); list_->setResizeMode(QListView::Adjust); list_->setMovement(QListView::Static);
        list_->setUniformItemSizes(true); list_->setIconSize(ThumbSize); list_->setSpacing(8); list_->setWordWrap(false); list_->setTextElideMode(Qt::ElideMiddle); list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        QPixmap Blank(ThumbSize); Blank.fill(fm::style::themeColorsFor(this)[Token::Head]);
        for (qsizetype I = 0; I < book_.book_.images_.size(); ++I) {
            auto* Item = new QListWidgetItem(QIcon(Blank), tr("%1쪽").arg(I + 1), list_); Item->setToolTip(book_.book_.images_[I].name_); Item->setSizeHint(ThumbSize + QSize(16, 32));
        }
        Body->addWidget(list_, 1); Root->addLayout(Body, 1);
        auto* Actions = AddFooter(this, Root, {}); auto* Yes = new Button(tr("표지로 쓰기")); Yes->setObjectName("comicPickUse"); Yes->setRole(Button::Primary); Yes->setDefault(true); Yes->setMinimumHeight(32); Actions->addWidget(Yes);
        connect(Yes, &Button::clicked, this, &QDialog::accept); connect(list_, &QListWidget::itemActivated, this, &QDialog::accept);
        list_->setCurrentRow(qBound(0, Current, list_->count() - 1)); list_->setFocus();
        wait_.setSingleShot(true); wait_.setInterval(60); connect(&wait_, &QTimer::timeout, this, &PagePicker::load);
        connect(list_->verticalScrollBar(), &QScrollBar::valueChanged, &wait_, qOverload<>(&QTimer::start)); wait_.start();
    }
    PagePicker::~PagePicker() { stop_.request_stop(); }
    int PagePicker::Chosen() const { return list_->currentRow(); }
    void PagePicker::load()
    {
        if (busy_) return;
        // What is visible first; one pass of the archive for all of them.
        QList<int> Wanted; const auto View = list_->viewport()->rect();
        for (int I = 0; I < list_->count() && Wanted.size() < 24; ++I) if (!asked_.contains(I) && list_->visualItemRect(list_->item(I)).intersects(View)) Wanted << I;
        if (Wanted.isEmpty()) return;
        QStringList Names; for (const int I : std::as_const(Wanted)) { asked_.insert(I); Names << book_.book_.images_[I].name_; }
        busy_ = true;
        const auto Bound = ThumbSize * devicePixelRatioF(); const auto Ratio = devicePixelRatioF();
        auto* Watch = new QFutureWatcher<QList<QImage>>(this);
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch, Wanted, Ratio] {
            Watch->deleteLater(); busy_ = false; const auto Images = Watch->result();
            for (qsizetype I = 0; I < Images.size() && I < Wanted.size(); ++I) if (!Images[I].isNull()) {
                QPixmap Tile(ThumbSize * Ratio); Tile.setDevicePixelRatio(Ratio); Tile.fill(Qt::transparent);
                { QPainter Paint(&Tile); auto Image = Images[I]; Image.setDevicePixelRatio(Ratio); const auto Size = Image.deviceIndependentSize(); Paint.drawImage(QPointF((ThumbSize.width() - Size.width()) / 2, (ThumbSize.height() - Size.height()) / 2), Image); }
                list_->item(Wanted[I])->setIcon(QIcon(Tile));
            }
            wait_.start();
        });
        storage::OperationContext Context; Context.stopToken_ = stop_.get_token();
        Watch->setFuture(QtConcurrent::run([Path = book_.path_, Names, Bound, Context] {
            QList<QImage> Out(Names.size());
            (void)VisitBookEntries(Path, Names, MaxPageBytes, [&](qsizetype At, const QByteArray& Bytes) { Out[At] = DecodePage(Bytes, Bound); }, Context);
            return Out;
        }));
    }
}
